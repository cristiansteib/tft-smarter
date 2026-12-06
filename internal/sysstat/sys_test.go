package sysstat

import (
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

func statLine(comm string, utime, stime, rss int) string {
	f := make([]string, 50)
	for i := range f {
		f[i] = "0"
	}
	f[0] = "S"
	f[11], f[12], f[21] = fmt.Sprint(utime), fmt.Sprint(stime), fmt.Sprint(rss)
	return "1234 (" + comm + ") " + strings.Join(f, " ") + "\n"
}

func TestParseStat(t *testing.T) {
	for _, comm := range []string{"bash", "Web Content", "(sd-pam)", "a) b (c", "kworker/0:1H-kblockd", ""} {
		name, ticks, rss, ok := parseStat([]byte(statLine(comm, 120, 30, 5000)))
		if !ok || string(name) != comm || ticks != 150 || rss != 5000 {
			t.Errorf("%q: name %q ticks %d rss %d ok %v", comm, name, ticks, rss, ok)
		}
	}
	short := "1 (x) S 0 0 0 0 0 0 0 0 0 0 5 6 0 0 0 0 0 0 0 0\n" // 21 fields after the name: one short
	for _, bad := range []string{"", "no parens", "1 )x( S", short} {
		if _, _, _, ok := parseStat([]byte(bad)); ok {
			t.Errorf("parseStat(%q) accepted a broken line", bad)
		}
	}
	if _, ticks, _, ok := parseStat([]byte(statLine("x", -1, 7, 1))); !ok || ticks != 7 {
		t.Errorf("a field that is not a number counts as 0: ticks %d", ticks)
	}
}

func TestScanProcsFindsItself(t *testing.T) {
	procs := scanProcs()
	if len(procs) == 0 {
		t.Skip("no /proc")
	}
	found := false
	self := filepath.Base(os.Args[0])
	for name, a := range procs {
		if strings.HasPrefix(self, name) && a.rss > 0 { // comm is cut to 15 characters
			found = true
		}
	}
	if !found {
		t.Error("the test binary itself is not in the process list")
	}
}

func TestParseGPU(t *testing.T) {
	if g := ParseGPU("17, 50, 2601, 12288, 25.04, 170.00\n"); g != (GPU{17, 50, 21, 25, 170, 2601, 12288}) {
		t.Errorf("parsed %+v", g)
	}
	if g := ParseGPU("3, 41, 100, 8192, [N/A], [N/A]"); g != (GPU{3, 41, 1, 0, 0, 100, 8192}) {
		t.Errorf("missing power: %+v", g)
	}
	for _, bad := range []string{"", "No devices were found", "1, 2, 3", "1, 2, 3, 0, 5, 6"} {
		if g := ParseGPU(bad); g != (GPU{}) {
			t.Errorf("ParseGPU(%q) = %+v, want nothing", bad, g)
		}
	}
	var r GPUReader // no sample yet, or a stale one: nothing, as when there is no GPU
	if r.Get() != (GPU{}) {
		t.Error("an empty reader returned data")
	}
	r.last, r.at = GPU{1, 2, 3, 4, 5, 6, 7}, time.Now()
	if r.Get() != r.last {
		t.Error("a fresh sample was not returned")
	}
	r.at = time.Now().Add(-10 * time.Second)
	if r.Get() != (GPU{}) {
		t.Error("a stale sample was returned")
	}
}

func TestKbps(t *testing.T) {
	if got := Kbps(1_000_000+125_000, 1_000_000, 1); got != 1000 { // 125 kB in a second = 1 Mbit/s
		t.Errorf("kbps = %d, want 1000", got)
	}
	if got := Kbps(1_000_000+31_250, 1_000_000, 0.25); got != 1000 {
		t.Errorf("kbps over 250 ms = %d, want 1000", got)
	}
	if got := Kbps(5, 1_000_000, 0.25); got != 0 { // a counter that went backwards (a NIC went away) is not 59 Pbit/s
		t.Errorf("backwards counter: kbps = %d, want 0", got)
	}
}

func TestReadMem(t *testing.T) {
	m := ReadMem()
	if m.RAMUsed <= 0 || m.RAM <= 0 || m.RAM > 100 || m.Swap < 0 || m.Swap > 100 || m.SwapUsed > m.SwapTotal {
		t.Fatalf("readMem: %+v", m)
	}
}

func TestCoreTimes(t *testing.T) {
	i0, t0 := CoreTimes()
	if len(i0) == 0 || len(i0) != len(t0) {
		t.Fatalf("cores: %d idle, %d total", len(i0), len(t0))
	}
	if b := Busy(100, 1000, 150, 1100); b != 50 {
		t.Errorf("Busy = %v, want 50", b)
	}
	if b := Busy(100, 1000, 100, 1000); b != 0 {
		t.Errorf("no change = %v, want 0", b)
	}
}

func TestClaudeAgents(t *testing.T) {
	home := t.TempDir()
	t.Setenv("HOME", home)
	os.MkdirAll(home+"/.claude/sessions", 0o755)
	write := func(name, body string) { os.WriteFile(home+"/.claude/sessions/"+name, []byte(body), 0o644) }
	pid := os.Getpid() // a process that certainly runs
	write("b.json", fmt.Sprintf(`{"pid":%d,"sessionId":"bbb","cwd":"/home/x/tft-smarter","status":"busy","updatedAt":1764100000000}`, pid))
	write("a.json", fmt.Sprintf(`{"pid":%d,"sessionId":"aaa","cwd":"/home/x/fichero","status":"idle"}`, pid))
	write("dead.json", `{"pid":999999999,"sessionId":"ccc","cwd":"/x","status":"busy"}`) // its process is gone
	write("junk.json", `not json`)
	got := ClaudeAgents()
	if len(got) != 2 || got[0].ID != "aaa" || got[1].Project != "tft-smarter" || !got[1].Busy || got[0].Busy {
		t.Fatalf("agents: %+v", got)
	}
}
