package sysstat

import (
	"bytes"
	"encoding/json"
	"io"
	"os"
	"path/filepath"
	"regexp"
	"sort"
	"strconv"
	"sync"
	"syscall"
	"time"
)

type Claude struct {
	Ctx, S5h, S5hResetMin, Wk, Busy int
	Sessions                        int // live Claude Code sessions
	// the context's tokens and window, and the model they were counted for (the newest session's last turn)
	CtxTok, CtxWin int
	Model          string
	// WkProj is the week's use projected to its end (-1: unknown); UsageAge is how long ago the usage numbers were
	// fetched, in minutes (-1: unknown)
	WkProj, UsageAge int
	// from the usage file: exact reset times, and when the numbers were fetched
	SessionResetAt, WeeklyResetAt, FetchedAt time.Time
}

var (
	slugRe   = regexp.MustCompile(`[^A-Za-z0-9]`)
	oldModel = regexp.MustCompile(`claude-3|haiku-4-5|(opus|sonnet)-4-[015]\b|-20\d{6}$`)
)

// ctxWindow is the window a session runs in. The transcript does not say whether it runs the 1M variant of a model, so
// a session counts as 1M once it has held more than 200k tokens (peak): below that, the 200k everyone has by default.
func ctxWindow(model string, peak int) int {
	if !oldModel.MatchString(model) && peak > 200_000 {
		return 1_000_000
	}
	return 200_000
}

type session struct {
	Pid       int    `json:"pid"`
	SessionID string `json:"sessionId"`
	Cwd       string `json:"cwd"`
	Status    string `json:"status"` // busy, shell (a background command runs after the turn), waiting (for the user), idle
	UpdatedAt int64  `json:"updatedAt"`
	StatusAt  int64  `json:"statusUpdatedAt"`
}

// newestSession picks the most recently active live Claude Code session.
func newestSession(home string) (best *session, live int) {
	files, _ := filepath.Glob(home + "/.claude/sessions/*.json")
	for _, f := range files {
		b, err := os.ReadFile(f)
		if err != nil {
			continue
		}
		var s session
		if json.Unmarshal(b, &s) != nil || s.Pid == 0 {
			continue
		}
		if err := syscall.Kill(s.Pid, 0); err != nil && err != syscall.EPERM {
			continue
		}
		live++
		if best == nil || s.UpdatedAt > best.UpdatedAt {
			c := s
			best = &c
		}
	}
	return
}

// usageCache remembers the transcripts read: an idle session's file does not change, so it is not read again.
var usageCache = struct {
	sync.Mutex
	m map[string]usageEntry
}{m: map[string]usageEntry{}}

type usageEntry struct {
	size  int64
	mod   time.Time
	model string
	used  int
	peak  int // the most tokens seen in this session
}

// lastUsage reads the tail of a transcript and returns the model, tokens and window of the last assistant turn.
func lastUsage(path string) (string, int, int) {
	f, err := os.Open(path)
	if err != nil {
		return "", 0, 0
	}
	defer f.Close()
	st, err := f.Stat()
	usageCache.Lock()
	defer usageCache.Unlock()
	old, known := usageCache.m[path]
	if known && err == nil && old.size == st.Size() && old.mod.Equal(st.ModTime()) {
		return old.model, old.used, ctxWindow(old.model, old.peak)
	}
	model, used := scanUsage(f, st, err)
	peak := max(used, old.peak)
	if err == nil {
		if len(usageCache.m) > 64 { // sessions come and go: start over rather than grow
			usageCache.m = map[string]usageEntry{}
		}
		usageCache.m[path] = usageEntry{st.Size(), st.ModTime(), model, used, peak}
	}
	return model, used, ctxWindow(model, peak)
}

func scanUsage(f *os.File, st os.FileInfo, statErr error) (string, int) {
	const tail = 256 * 1024
	if statErr == nil && st.Size() > tail {
		f.Seek(st.Size()-tail, io.SeekStart)
	}
	data, _ := io.ReadAll(f)
	return parseUsage(data)
}

// parseUsage finds the last assistant turn's model and tokens in transcript lines.
func parseUsage(data []byte) (string, int) {
	lines := bytes.Split(data, []byte("\n"))
	for i := len(lines) - 1; i >= 0; i-- {
		if !bytes.Contains(lines[i], []byte(`"usage"`)) {
			continue
		}
		var d struct {
			Type        string `json:"type"`
			IsSidechain bool   `json:"isSidechain"`
			Message     struct {
				Model string `json:"model"`
				Usage struct {
					In     int `json:"input_tokens"`
					Create int `json:"cache_creation_input_tokens"`
					Read   int `json:"cache_read_input_tokens"`
					Out    int `json:"output_tokens"`
				} `json:"usage"`
			} `json:"message"`
		}
		if json.Unmarshal(lines[i], &d) != nil || d.Type != "assistant" || d.IsSidechain || d.Message.Model == "<synthetic>" {
			continue
		}
		u := d.Message.Usage
		return d.Message.Model, u.In + u.Create + u.Read + u.Out
	}
	return "", 0
}

func ClaudeStats() Claude {
	c := Claude{Ctx: 0, S5h: -1, S5hResetMin: -1, Wk: -1, WkProj: -1, UsageAge: -1}
	home, _ := os.UserHomeDir()
	s, live := newestSession(home)
	c.Sessions = live
	if s != nil {
		path := home + "/.claude/projects/" + slugRe.ReplaceAllString(s.Cwd, "-") + "/" + s.SessionID + ".jsonl"
		if model, used, win := lastUsage(path); model != "" {
			c.CtxTok, c.CtxWin, c.Model = used, win, model
			c.Ctx = min(100, int(100*float64(used)/float64(c.CtxWin)+0.5))
			if s.Status == "busy" {
				c.Busy = 1
			}
		}
	}
	run := os.Getenv("XDG_RUNTIME_DIR")
	if run == "" {
		run = "/run/user/" + strconv.Itoa(os.Getuid())
	}
	// written by the user's claude-usage-indicator daemon (polls the OAuth usage API every 10 min)
	if b, err := os.ReadFile(run + "/claude-usage.json"); err == nil {
		var u struct {
			HasUsage     bool    `json:"has_usage"`
			SessionPct   float64 `json:"session_pct"`
			WeeklyPct    float64 `json:"weekly_pct"`
			SessionReset string  `json:"session_reset"`
			WeeklyReset  string  `json:"weekly_reset"`
			FetchedAt    int64   `json:"fetched_at"`
			Forecast     struct {
				Ready      bool    `json:"ready"`
				ProjWeekly float64 `json:"proj_weekly"`
			} `json:"forecast"`
		}
		if json.Unmarshal(b, &u) == nil && u.HasUsage {
			c.S5h, c.Wk = int(u.SessionPct+0.5), int(u.WeeklyPct+0.5)
			// a zero time (year 1) says no 5-hour window is open (nothing was asked since the last one ended); a
			// time already past says the numbers are from before it ended: the window is empty now
			if t, err := time.Parse(time.RFC3339, u.SessionReset); err == nil && t.Year() > 2000 {
				if time.Until(t) > 0 {
					c.S5hResetMin = int(time.Until(t).Minutes())
					c.SessionResetAt = t
				} else {
					c.S5h = 0
				}
			}
			if u.Forecast.Ready {
				c.WkProj = int(u.Forecast.ProjWeekly + 0.5)
			}
			if t, err := time.Parse(time.RFC3339, u.WeeklyReset); err == nil {
				c.WeeklyResetAt = t
			}
			if u.FetchedAt > 0 {
				c.FetchedAt = time.Unix(u.FetchedAt, 0)
				c.UsageAge = max(0, int(time.Since(c.FetchedAt).Minutes()))
			}
		}
	}
	return c
}

// Agent is one live Claude Code session on this machine.
type Agent struct {
	ID      string    // the session id: stable while it runs (the screen gives each one its own colour from it)
	Project string    // the base name of its working directory
	Busy    bool      // working: a turn runs (busy), or a background command it started (shell)
	State   string    // what Claude Code says: busy, shell, waiting (a permission prompt or a question for the user), idle
	Since   time.Time // when it entered that state
	Updated time.Time
	Pid     int
	// the context its last turn filled (tokens) and the model's window, 0 when unknown
	CtxTok, CtxWin int
	Subs           int // subagents it has running (their transcripts written to in the last 45 s)
}

// subagentsRunning counts a session's subagents that are working: each writes its own transcript under
// projects/<cwd>/<session>/subagents while it runs.
func subagentsRunning(dir string) int {
	files, _ := filepath.Glob(dir + "/subagents/agent-*.jsonl")
	n := 0
	for _, f := range files {
		if st, err := os.Stat(f); err == nil && time.Since(st.ModTime()) < 45*time.Second {
			n++
		}
	}
	return n
}

// ClaudeAgents lists the live Claude Code sessions (their process still runs), in the order of their ids, so each
// keeps its place on the screen while others come and go.
func ClaudeAgents() []Agent {
	home, _ := os.UserHomeDir()
	files, _ := filepath.Glob(home + "/.claude/sessions/*.json")
	var out []Agent
	for _, f := range files {
		b, err := os.ReadFile(f)
		if err != nil {
			continue
		}
		var s session
		if json.Unmarshal(b, &s) != nil || s.Pid == 0 {
			continue
		}
		if err := syscall.Kill(s.Pid, 0); err != nil && err != syscall.EPERM {
			continue
		}
		a := Agent{ID: s.SessionID, Project: filepath.Base(s.Cwd), State: s.Status, Updated: time.UnixMilli(s.UpdatedAt), Pid: s.Pid}
		if model, used, win := lastUsage(home + "/.claude/projects/" + slugRe.ReplaceAllString(s.Cwd, "-") + "/" + s.SessionID + ".jsonl"); model != "" {
			a.CtxTok, a.CtxWin = used, win
		}
		a.Subs = subagentsRunning(home + "/.claude/projects/" + slugRe.ReplaceAllString(s.Cwd, "-") + "/" + s.SessionID)
		switch a.State {
		case "busy", "shell", "waiting", "idle":
		default: // an older Claude Code, or a state it learnt since
			a.State = "idle"
		}
		a.Busy = a.State == "busy" || a.State == "shell"
		a.Since = a.Updated
		if s.StatusAt > 0 {
			a.Since = time.UnixMilli(s.StatusAt)
		}
		out = append(out, a)
	}
	sort.Slice(out, func(i, j int) bool { return out[i].ID < out[j].ID })
	return out
}
