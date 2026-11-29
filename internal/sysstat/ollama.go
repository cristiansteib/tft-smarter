package sysstat

// The local AI: every Ollama server on the machine (the one OLLAMA_HOST or the default port points at, and any in a
// Docker container), what each has installed, which models are loaded (and how much of each sits in VRAM), and what
// they are doing right now. Ollama's API says what is loaded but not what runs, so that comes from the runners'
// CPU and from the servers' logs (llama.cpp prints its speed while it reads a prompt and while it writes), which
// Docker and journald keep.

import (
	"bufio"
	"bytes"
	"encoding/binary"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"os"
	"os/exec"
	"regexp"
	"sort"
	"strconv"
	"strings"
	"sync"
	"time"
)

type AIServer struct {
	Addr      string // host:port
	Version   string
	Container string // the Docker container it runs in ("" on the host)
	Models    int    // installed
	Disk      int64  // bytes, all installed models
}

type AIModel struct {
	Name, Params, Quant string
	Size, VRAM          int64 // bytes: all of it, and the part on the GPU
	Ctx                 int
	Expires             time.Time // when it unloads (zero: never)
	Server              int       // index in LocalAI.Servers
}

// AIPhase is what the runners are doing.
const (
	AIIdle   = ""       // nothing, or nothing it says
	AIPrompt = "prompt" // reading a prompt
	AIGen    = "gen"    // writing
	AILoad   = "load"   // a runner is up, its model not loaded yet
)

type LocalAI struct {
	Servers  []AIServer
	Loaded   []AIModel
	Phase    string
	TPS      float64 // writing: tokens per second
	PPS      float64 // reading a prompt: tokens per second
	Prog     int     // how far into the prompt, %
	Gen      int     // tokens written so far in this answer
	Last     float64 // the last answer's speed, tokens per second (0: none seen)
	LastToks int     // and its length
	Reqs     int     // requests in the last ten minutes
	CPU      float64 // the runners' CPU, % of one core
}

// AIWatcher keeps LocalAI fresh; Get never waits on the network.
type AIWatcher struct {
	mu  sync.Mutex
	cur LocalAI

	servers  []AIServer
	found    time.Time // servers last looked for
	tagsAt   time.Time
	logSince map[string]time.Time // per server: the newest log line read
	reqs     []time.Time
	phaseAt  time.Time // when the newest speed line was printed
	psAt     time.Time
	prevTick uint64
	prevAt   time.Time
}

func StartAI() *AIWatcher {
	w := &AIWatcher{logSince: map[string]time.Time{}}
	go func() {
		for {
			w.step(time.Now())
			time.Sleep(2 * time.Second)
		}
	}()
	return w
}

func (w *AIWatcher) Get() LocalAI {
	w.mu.Lock()
	defer w.mu.Unlock()
	return w.cur
}

var aiHTTP = &http.Client{Timeout: 800 * time.Millisecond}

func aiGet(addr, path string, v any) error {
	resp, err := aiHTTP.Get("http://" + addr + path)
	if err != nil {
		return err
	}
	defer resp.Body.Close()
	if resp.StatusCode != 200 {
		return fmt.Errorf("%s: %s", path, resp.Status)
	}
	return json.NewDecoder(resp.Body).Decode(v)
}

func (w *AIWatcher) step(now time.Time) {
	// every poll of the API is a line in the server's log: the servers are looked for every 30 s, their models every
	// minute, and what is loaded every 4 s only while a runner is alive
	if now.Sub(w.found) > 30*time.Second {
		w.servers, w.found, w.tagsAt = findOllama(), now, time.Time{}
	}
	if now.Sub(w.tagsAt) > time.Minute {
		for i := range w.servers {
			var t struct {
				Models []struct{ Size int64 } `json:"models"`
			}
			if aiGet(w.servers[i].Addr, "/api/tags", &t) == nil {
				w.servers[i].Models, w.servers[i].Disk = len(t.Models), 0
				for _, m := range t.Models {
					w.servers[i].Disk += m.Size
				}
			}
		}
		w.tagsAt = now
	}
	ticks, runners := runnerTicks()
	cpu := 0.0
	if !w.prevAt.IsZero() && ticks >= w.prevTick {
		cpu = float64(ticks-w.prevTick) / now.Sub(w.prevAt).Seconds()
	}
	w.prevTick, w.prevAt = ticks, now

	w.mu.Lock()
	prev := w.cur
	w.mu.Unlock()
	ai := LocalAI{Servers: append([]AIServer(nil), w.servers...), CPU: cpu, Last: prev.Last, LastToks: prev.LastToks}
	if runners > 0 && now.Sub(w.psAt) >= 4*time.Second {
		w.psAt = now
		for i, s := range w.servers {
			var ps struct {
				Models []struct {
					Name    string    `json:"name"`
					Size    int64     `json:"size"`
					VRAM    int64     `json:"size_vram"`
					Ctx     int       `json:"context_length"`
					Expires time.Time `json:"expires_at"`
					Details struct {
						ParameterSize     string `json:"parameter_size"`
						QuantizationLevel string `json:"quantization_level"`
					} `json:"details"`
				} `json:"models"`
			}
			if aiGet(s.Addr, "/api/ps", &ps) != nil {
				continue
			}
			for _, m := range ps.Models {
				ai.Loaded = append(ai.Loaded, AIModel{m.Name, m.Details.ParameterSize, m.Details.QuantizationLevel, m.Size, m.VRAM, m.Ctx, m.Expires, i})
			}
		}
		if ai.Loaded == nil {
			ai.Loaded = []AIModel{}
		}
	} else if runners > 0 {
		ai.Loaded = prev.Loaded
	}
	if ai.Loaded != nil && runners > 0 { // the logs: what runs, and how fast
		for _, s := range w.servers {
			w.readLogs(s, now, &ai)
		}
	}
	if ai.Phase == "" && now.Sub(w.phaseAt) < 6*time.Second { // between two speed lines
		ai.Phase, ai.TPS, ai.PPS, ai.Prog, ai.Gen = prev.Phase, prev.TPS, prev.PPS, prev.Prog, prev.Gen
	}
	if runners > 0 && len(ai.Loaded) == 0 && ai.Phase == AIIdle {
		ai.Phase = AILoad
	}
	keep := w.reqs[:0]
	for _, t := range w.reqs {
		if now.Sub(t) < 10*time.Minute {
			keep = append(keep, t)
		}
	}
	w.reqs = keep
	ai.Reqs = len(w.reqs)
	sort.SliceStable(ai.Loaded, func(i, j int) bool { return ai.Loaded[i].VRAM > ai.Loaded[j].VRAM })
	w.mu.Lock()
	w.cur = ai
	w.mu.Unlock()
}

// findOllama is every Ollama server that answers: OLLAMA_HOST's (or the default port), and Docker's ollama images.
func findOllama() []AIServer {
	addrs := map[string]string{} // addr -> container
	h := os.Getenv("OLLAMA_HOST")
	h = strings.TrimPrefix(strings.TrimPrefix(h, "http://"), "https://")
	switch {
	case h == "":
		h = "127.0.0.1:11434"
	case !strings.Contains(h, ":"):
		h += ":11434"
	}
	h = strings.Replace(h, "0.0.0.0:", "127.0.0.1:", 1)
	addrs[h] = ""
	if resp, err := dockerClient.Get("http://docker/containers/json"); err == nil {
		var cs []struct {
			Names []string
			Image string
			Ports []struct {
				IP          string
				PrivatePort int
				PublicPort  int
			}
		}
		json.NewDecoder(resp.Body).Decode(&cs)
		resp.Body.Close()
		for _, c := range cs {
			if !strings.Contains(c.Image, "ollama") || len(c.Names) == 0 {
				continue
			}
			for _, p := range c.Ports {
				if p.PrivatePort != 11434 || p.PublicPort == 0 {
					continue
				}
				ip := p.IP
				if ip == "" || ip == "0.0.0.0" || ip == "::" {
					ip = "127.0.0.1"
				}
				addrs[ip+":"+strconv.Itoa(p.PublicPort)] = strings.TrimPrefix(c.Names[0], "/")
				break
			}
		}
	}
	var out []AIServer
	for a, c := range addrs {
		var v struct{ Version string }
		if aiGet(a, "/api/version", &v) == nil {
			out = append(out, AIServer{Addr: a, Version: v.Version, Container: c})
		}
	}
	sort.Slice(out, func(i, j int) bool { // the host's first
		if (out[i].Container == "") != (out[j].Container == "") {
			return out[i].Container == ""
		}
		return out[i].Addr < out[j].Addr
	})
	return out
}

// runnerTicks sums the CPU ticks of the model runners (llama-server, or the older "ollama runner"), and counts them.
func runnerTicks() (ticks uint64, n int) {
	d, err := os.Open("/proc")
	if err != nil {
		return 0, 0
	}
	pids, _ := d.Readdirnames(-1)
	d.Close()
	buf := make([]byte, 2048)
	for _, pid := range pids {
		if pid[0] < '0' || pid[0] > '9' {
			continue
		}
		name, t, _, ok := parseStat(readSmall("/proc/"+pid+"/stat", buf))
		if !ok {
			continue
		}
		switch string(name) {
		case "llama-server":
		case "ollama":
			if !bytes.Contains(readSmall("/proc/"+pid+"/cmdline", make([]byte, 64)), []byte("runner")) {
				continue
			}
		default:
			continue
		}
		ticks += t
		n++
	}
	return ticks, n
}

// readLogs reads what a server printed since the last look.
func (w *AIWatcher) readLogs(s AIServer, now time.Time, ai *LocalAI) {
	since := w.logSince[s.Addr]
	if since.IsZero() || now.Sub(since) > time.Minute {
		since = now.Add(-10 * time.Second)
	}
	var lines []logLine
	if s.Container != "" {
		lines = dockerLogs(s.Container, since)
	} else {
		lines = journalLogs("ollama.service", since)
	}
	for _, l := range lines {
		if !l.at.After(since) {
			continue
		}
		w.logSince[s.Addr] = l.at
		if aiLine(l.text, ai) {
			w.phaseAt = l.at
		}
		if isRequest(l.text) {
			w.reqs = append(w.reqs, l.at)
		}
	}
}

type logLine struct {
	at   time.Time
	text string
}

var (
	reGen    = regexp.MustCompile(`n_gen = +(\d+), tg = +([\d.]+) t/s(?:, tg_3s = +([\d.]+))?`)
	rePrompt = regexp.MustCompile(`prompt processing, n_tokens = +\d+, progress = +([\d.]+), .* / +([\d.]+) tokens per second`)
	reEval   = regexp.MustCompile(`\beval time = +[\d.]+ ms / +(\d+) tokens \(.*, +([\d.]+) tokens per second\)`)
	reAPI    = regexp.MustCompile(`\| POST +"/(api/(chat|generate|embed|embeddings)|v1/[a-z/]+)"`)
)

// aiLine reads one log line into ai; true when it says what runs now.
func aiLine(t string, ai *LocalAI) bool {
	if m := reGen.FindStringSubmatch(t); m != nil {
		ai.Phase, ai.Gen = AIGen, atoiS(m[1])
		ai.TPS, _ = strconv.ParseFloat(m[2], 64)
		if m[3] != "" {
			ai.TPS, _ = strconv.ParseFloat(m[3], 64)
		}
		return true
	}
	if m := rePrompt.FindStringSubmatch(t); m != nil {
		p, _ := strconv.ParseFloat(m[1], 64)
		ai.Phase, ai.Prog = AIPrompt, int(p*100+0.5)
		ai.PPS, _ = strconv.ParseFloat(m[2], 64)
		return true
	}
	if m := reEval.FindStringSubmatch(t); m != nil && !strings.Contains(t, "prompt eval") {
		ai.LastToks = atoiS(m[1])
		ai.Last, _ = strconv.ParseFloat(m[2], 64)
		ai.Phase = AIIdle
		return false
	}
	return false
}

func isRequest(t string) bool { return strings.Contains(t, "[GIN]") && reAPI.MatchString(t) }

func atoiS(s string) int { n, _ := strconv.Atoi(s); return n }

// dockerLogs is a container's log since a time, each line with its time. Without a TTY the engine sends its stdout
// and stderr in frames, 8 bytes of header each.
func dockerLogs(container string, since time.Time) []logLine {
	u := fmt.Sprintf("http://docker/containers/%s/logs?stdout=1&stderr=1&timestamps=1&since=%d", container, since.Unix())
	resp, err := dockerClient.Get(u)
	if err != nil {
		return nil
	}
	defer resp.Body.Close()
	var raw bytes.Buffer
	raw.ReadFrom(io.LimitReader(resp.Body, 4<<20))
	b := raw.Bytes()
	var text bytes.Buffer
	if len(b) >= 8 && b[0] <= 2 && b[1] == 0 && b[2] == 0 && b[3] == 0 {
		for len(b) >= 8 {
			n := int(binary.BigEndian.Uint32(b[4:8]))
			if 8+n > len(b) {
				break
			}
			text.Write(b[8 : 8+n])
			b = b[8+n:]
		}
	} else {
		text.Write(b)
	}
	var out []logLine
	sc := bufio.NewScanner(&text)
	sc.Buffer(make([]byte, 64<<10), 1<<20)
	for sc.Scan() {
		ts, rest, ok := strings.Cut(sc.Text(), " ")
		if t, err := time.Parse(time.RFC3339Nano, ts); ok && err == nil {
			out = append(out, logLine{t, rest})
		}
	}
	return out
}

// journalLogs is a systemd unit's log since a time (readable by the adm and systemd-journal groups).
func journalLogs(unit string, since time.Time) []logLine {
	cmd := exec.Command("journalctl", "-u", unit, "-o", "short-unix", "--no-pager", "-q", "--since", fmt.Sprintf("@%d", since.Unix()))
	b, err := cmd.Output()
	if err != nil {
		return nil
	}
	var out []logLine
	for _, l := range strings.Split(string(b), "\n") {
		ts, rest, ok := strings.Cut(l, " ")
		f, err := strconv.ParseFloat(ts, 64)
		if !ok || err != nil {
			continue
		}
		if _, msg, ok := strings.Cut(rest, ": "); ok { // host ollama[pid]: message
			rest = msg
		}
		out = append(out, logLine{time.Unix(0, int64(f*1e9)), rest})
	}
	return out
}
