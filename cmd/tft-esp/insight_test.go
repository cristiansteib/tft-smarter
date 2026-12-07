package main

import (
	"strings"
	"testing"

	"github.com/cristiansteib/tft-smarter/internal/sysstat"
)

func TestDiagnose(t *testing.T) {
	st := sysstat.IOStat{
		Dev: []sysstat.DevRate{{Name: "nvme0n1", Busy: 94, AwaitMs: 12}},
		Who: []sysstat.WhoIO{{Name: "ollama", Write: 210e6}},
	}
	top := sysstat.Top{CPU: []sysstat.NameVal{{Name: "zstdmt", V: 380}}, Mem: []sysstat.NameVal{{Name: "chrome", V: 3e9}}}
	for _, c := range []struct {
		name       string
		some       [3]float64
		fullIO     float64
		lvl        int
		title, why string
	}{
		{"calm", [3]float64{1, 0, 1}, 0, 0, "Nothing is waiting", ""},
		{"disk stalls", [3]float64{3, 2, 22}, 15, 2, "Disk", "ollama writes 210 MB/s"},
		{"cpu waits", [3]float64{12, 0, 1}, 0, 1, "CPU", "zstdmt takes 380% of a core"},
		{"memory waits", [3]float64{0, 8, 0}, 0, 1, "Memory", "chrome holds 3.0 GB"},
	} {
		lvl, title, why := diagnose(c.some, 0, c.fullIO, st, top, sysstat.Mem{}, 40)
		if lvl != c.lvl || !strings.HasPrefix(title, c.title) || !strings.Contains(why, c.why) {
			t.Errorf("%s: got %d %q %q", c.name, lvl, title, why)
		}
	}
}

func TestDiagnoseCalmNamesWho(t *testing.T) {
	st := sysstat.IOStat{Dev: []sysstat.DevRate{{Name: "nvme0n1", Busy: 10}}, Who: []sysstat.WhoIO{{Name: "spotify", Write: 3e6}}}
	top := sysstat.Top{CPU: []sysstat.NameVal{{Name: "python", V: 100}}}
	lvl, _, why := diagnose([3]float64{1, 0, 0}, 0, 0, st, top, sysstat.Mem{}, 20)
	if lvl != 0 || why != "python 100% CPU, spotify writes 3 MB/s" {
		t.Errorf("got %d %q", lvl, why)
	}
	_, _, why = diagnose([3]float64{}, 0, 0, sysstat.IOStat{}, sysstat.Top{}, sysstat.Mem{}, 3)
	if !strings.HasPrefix(why, "idle: CPU 3%") {
		t.Errorf("quiet: got %q", why)
	}
}

func TestCulpritSkipsKernelWriteback(t *testing.T) {
	w, _ := culprit([]sysstat.WhoIO{{Name: "kernel", Write: 80e6}, {Name: "other users", Write: 20e6}, {Name: "dd", Write: 11e6}})
	if w.Name != "dd" {
		t.Errorf("got %q", w.Name)
	}
	w, _ = culprit([]sysstat.WhoIO{{Name: "kernel", Write: 80e6}, {Name: "zsh", Write: 1e6}})
	if w.Name != "kernel" {
		t.Errorf("a small unit is no culprit: got %q", w.Name)
	}
}
