package sysstat

import (
	"bytes"
	"context"
	"encoding/json"
	"os"
	"os/exec"
	"os/user"
	"path/filepath"
	"sort"
	"strconv"
	"strings"
	"sync"
	"time"
)

// A user's coding agents, from every source this account can read: Claude Code's session files (busy, shell,
// waiting, idle) and herdr (herdr-core: any agent it recognises, Claude Code, Codex..., with its workspace and title).
// The same Claude Code session seen by both is one agent: herdr's terminal runs it in the foreground (the same pid).

// AgentInfo is one coding agent of one user.
type AgentInfo struct {
	Key   string    `json:"key"`             // stable while it runs: claude:<session id>, herdr:<terminal>
	Kind  string    `json:"kind"`            // claude-code, codex...
	Name  string    `json:"name"`            // herdr's workspace, else the project (its working directory's name)
	Title string    `json:"title,omitempty"` // what it is doing, as its terminal's title says
	State string    `json:"state"`           // busy, shell (a background command after its turn), waiting (for the user), idle
	Since time.Time `json:"since"`           // when it entered that state
	User  string    `json:"user,omitempty"`  // filled in by the daemon: whose it is
	Pid   int       `json:"pid,omitempty"`   // its process, when known: what joins the same agent from two sources
	// the context its last turn filled and the model's window, in tokens (0: unknown)
	CtxTok int `json:"ctxTok,omitempty"`
	CtxWin int `json:"ctxWin,omitempty"`
	Subs   int `json:"subs,omitempty"` // subagents running
}

// UserContext is what one account knows: its agents and its Claude usage.
type UserContext struct {
	User   string      `json:"user"`
	Agents []AgentInfo `json:"agents"`
	Claude *Claude     `json:"claude,omitempty"`
}

// LocalContext gathers this account's context.
func LocalContext() UserContext {
	u := UserContext{User: userName(os.Getuid())}
	c := ClaudeStats()
	if c.Ctx > 0 || c.S5h >= 0 {
		u.Claude = &c
	}
	u.Agents = mergeAgents(ClaudeAgents(), herdrAgents())
	return u
}

func userName(uid int) string {
	if u, err := user.LookupId(strconv.Itoa(uid)); err == nil {
		return u.Username
	}
	return strconv.Itoa(uid)
}

// UserName is the login name of a uid (the uid itself when unknown).
func UserName(uid int) string { return userName(uid) }

// herdrTerm is a terminal as herdr-core lists it (ls) and shows it (get).
type herdrTerm struct {
	Address  string `json:"address"`
	Agent    string `json:"agent"`
	Cwd      string `json:"cwd"`
	State    string `json:"state"`
	Status   json.RawMessage
	Turn     int               `json:"turn"`
	Where    string            `json:"where"`
	Title    string            `json:"title"`
	StatusMs int64             `json:"status_ms"`
	Labels   map[string]string `json:"labels"`
	Fg       *struct {
		Pid int `json:"pid"`
	} `json:"foreground"`
}

// state reads the status, a string in ls and an object ({"app", "state"}) in get.
func (t herdrTerm) state() string {
	var s string
	if json.Unmarshal(t.Status, &s) == nil {
		return s
	}
	var o struct {
		State string `json:"state"`
	}
	if json.Unmarshal(t.Status, &o) == nil {
		return o.State
	}
	return ""
}

type herdrAgent struct {
	AgentInfo
	pid int
}

var herdrBin = sync.OnceValue(func() string {
	if p, err := exec.LookPath("herdr-core"); err == nil {
		return p
	}
	home, _ := os.UserHomeDir()
	if p := home + "/.local/bin/herdr-core"; isExec(p) {
		return p
	}
	return ""
})

func isExec(p string) bool {
	st, err := os.Stat(p)
	return err == nil && st.Mode()&0o111 != 0
}

func herdrRun(args ...string) []byte {
	bin := herdrBin()
	if bin == "" {
		return nil
	}
	ctx, cancel := context.WithTimeout(context.Background(), 2*time.Second)
	defer cancel()
	out, err := exec.CommandContext(ctx, bin, args...).Output()
	if err != nil {
		return nil
	}
	return out
}

// herdrAgents lists the agents in this user's herdr terminals (not its plain shells). Nothing when herdr is not
// installed or its server does not run.
func herdrAgents() []herdrAgent {
	var ls struct {
		Terminals []herdrTerm `json:"terminals"`
	}
	if json.Unmarshal(herdrRun("ls", "--json"), &ls) != nil {
		return nil
	}
	var out []herdrAgent
	for _, t := range ls.Terminals {
		if t.State != "live" || t.state() == "" { // a shell: no agent status
			continue
		}
		if b := herdrRun("get", t.Address); b != nil { // the details: title, since when, its foreground pid
			var g herdrTerm
			if json.Unmarshal(b, &g) == nil {
				g.Where, g.Agent = t.Where, t.Agent
				t = g
			}
		}
		a := herdrAgent{AgentInfo: AgentInfo{Key: "herdr:" + t.Address, Kind: t.Agent, Title: herdrTitle(t.Title)}}
		if w, _, ok := strings.Cut(t.Where, " / "); ok && w != "" {
			a.Name = w
		} else {
			a.Name = filepath.Base(t.Cwd)
		}
		switch t.state() {
		case "working":
			a.State = "busy"
		case "blocked":
			a.State = "waiting"
		default:
			a.State = "idle"
		}
		a.Since = time.Now()
		if t.StatusMs > 0 {
			a.Since = time.UnixMilli(t.StatusMs)
		}
		if t.Fg != nil {
			a.pid = t.Fg.Pid
		}
		if m, _, ok := strings.Cut(t.Address, "/"); ok && t.Agent == "claude-code" && a.pid > 0 {
			a.CtxTok, a.CtxWin, a.Subs = remoteContext(m, a.pid) // an agent on another machine herdr reaches
		}
		out = append(out, a)
	}
	return out
}

// herdrTitle drops what the terminal title adds after the task ("Task | dir").
func herdrTitle(t string) string {
	t, _, _ = strings.Cut(t, " | ")
	return strings.TrimSpace(t)
}

// mergeAgents joins the two sources: a Claude Code session herdr also runs keeps its finer state (shell, waiting)
// from its session file and takes herdr's workspace and title.
func mergeAgents(claude []Agent, herdr []herdrAgent) []AgentInfo {
	byPid := map[int]*herdrAgent{}
	for i := range herdr {
		if herdr[i].pid > 0 {
			byPid[herdr[i].pid] = &herdr[i]
		}
	}
	used := map[*herdrAgent]bool{}
	var out []AgentInfo
	for _, c := range claude {
		a := AgentInfo{Key: "claude:" + c.ID, Kind: "claude-code", Name: c.Project, State: c.State, Since: c.Since, Pid: c.Pid, CtxTok: c.CtxTok, CtxWin: c.CtxWin, Subs: c.Subs}
		if h := byPid[c.Pid]; h != nil {
			used[h] = true
			a.Name, a.Title = h.Name, h.Title
		}
		out = append(out, a)
	}
	for i := range herdr {
		if !used[&herdr[i]] {
			herdr[i].Pid = herdr[i].pid
			out = append(out, herdr[i].AgentInfo)
		}
	}
	sort.SliceStable(out, func(i, j int) bool { return out[i].Key < out[j].Key })
	return out
}

// ActiveUser is who is at the machine: the user of seat0's active session (with several accounts logged in, the one
// on screen). Empty without logind.
func ActiveUser() string {
	ctx, cancel := context.WithTimeout(context.Background(), time.Second)
	defer cancel()
	id, err := exec.CommandContext(ctx, "loginctl", "show-seat", "seat0", "-p", "ActiveSession", "--value").Output()
	if err != nil || len(strings.TrimSpace(string(id))) == 0 {
		return ""
	}
	name, err := exec.CommandContext(ctx, "loginctl", "show-session", strings.TrimSpace(string(id)), "-p", "Name", "--value").Output()
	if err != nil {
		return ""
	}
	return strings.TrimSpace(string(name))
}

// remoteContext is the context of a Claude Code session on another machine herdr reaches (machine/tN): its transcript is
// read there through herdr's exec. The ssh round trip is slow, so the answer comes from a cache refreshed in the
// background (a first call returns 0, unknown).
var remoteCtx = struct {
	sync.Mutex
	m map[string]remoteEntry
}{m: map[string]remoteEntry{}}

type remoteEntry struct {
	tok, win, peak, subs int
	at                   time.Time
	busy, ok             bool
}

// remoteContext: win is -1 while the first read is still on its way (the board shows it loading), 0 when it failed.
func remoteContext(machine string, pid int) (tok, win, subs int) {
	key := machine + "/" + strconv.Itoa(pid)
	remoteCtx.Lock()
	defer remoteCtx.Unlock()
	e := remoteCtx.m[key]
	if !e.busy && time.Since(e.at) > 30*time.Second {
		e.busy = true
		remoteCtx.m[key] = e
		go func() {
			model, used, subs := fetchRemoteUsage(machine, pid)
			remoteCtx.Lock()
			defer remoteCtx.Unlock()
			n := remoteCtx.m[key]
			n.busy, n.at, n.subs = false, time.Now(), subs
			if model != "" {
				n.ok, n.tok, n.peak = true, used, max(n.peak, used)
				n.win = ctxWindow(model, n.peak)
			}
			remoteCtx.m[key] = n
		}()
	}
	if !e.ok {
		if e.busy || e.at.IsZero() {
			return 0, -1, 0
		}
		return 0, 0, 0
	}
	return e.tok, e.win, e.subs
}

// fetchRemoteUsage reads the tail of the session's transcript over there: the session file named by the pid gives the
// session id, the transcript lives under projects/*/<id>.jsonl.
func fetchRemoteUsage(machine string, pid int) (string, int, int) {
	bin := herdrBin()
	if bin == "" {
		return "", 0, 0
	}
	script := `f="$HOME/.claude/sessions/` + strconv.Itoa(pid) + `.json"; id=$(sed -n 's/.*"sessionId":"\([^"]*\)".*/\1/p' "$f" | head -1); [ -n "$id" ] && { for t in "$HOME"/.claude/projects/*/"$id".jsonl; do tail -c 262144 "$t" | grep '"usage"' | tail -n 40; done; echo "SUBS $(find "$HOME"/.claude/projects/*/"$id"/subagents -name 'agent-*.jsonl' -mmin -1 2>/dev/null | wc -l)"; }`
	ctx, cancel := context.WithTimeout(context.Background(), 15*time.Second)
	defer cancel()
	out, err := exec.CommandContext(ctx, bin, "exec", "--on", machine, script).Output()
	if err != nil {
		return "", 0, 0
	}
	subs := 0
	if i := bytes.LastIndex(out, []byte("SUBS ")); i >= 0 {
		subs, _ = strconv.Atoi(strings.TrimSpace(string(out[i+5:])))
	}
	model, used := parseUsage(out)
	return model, used, subs
}
