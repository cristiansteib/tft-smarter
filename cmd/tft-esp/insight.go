package main

// The Insight screen's data: disk traffic (live for the Overview, by device and by who for the screen), how long
// tasks wait for CPU, memory and disk (the kernel's pressure numbers), and a verdict that reads them together.

import (
	"fmt"
	"math"
	"strings"
	"sync/atomic"
	"time"

	"github.com/cristiansteib/tft-smarter/internal/sysstat"
)

var ioR *sysstat.IOWatcher

// diskLive is the disks' traffic over the last second, for the metrics line: bytes/s read and written, and how busy
// the busiest device is.
type diskLive struct {
	r, w  rateWindow
	ticks map[string]*rateWindow
}

func newDiskLive() *diskLive {
	return &diskLive{r: rateWindow{span: time.Second}, w: rateWindow{span: time.Second}, ticks: map[string]*rateWindow{}}
}

func (d *diskLive) read(now time.Time) (rd, wr int64, busy int) {
	var rb, wb uint64
	hot := 0.0
	for _, v := range sysstat.ReadDevs() {
		rb += v.RBytes
		wb += v.WBytes
		w := d.ticks[v.Name]
		if w == nil {
			w = &rateWindow{span: time.Second}
			d.ticks[v.Name] = w
		}
		hot = max(hot, w.add(now, v.Ticks)/10) // ms of work per s: /10 = %
	}
	return int64(d.r.add(now, rb)), int64(d.w.add(now, wb)), int(min(100, hot) + 0.5)
}

type whoMsg [4]any // [name, read B/s, write B/s, kind: proc / docker / service / kernel / users]

type ioMsg struct {
	Who   []whoMsg `json:"who"`
	Dev   [][3]any `json:"dev"`  // [name, busy %, await ms]
	PSI   [3]f1    `json:"psi"`  // % of the time some task waited: cpu, memory, io
	Full  [2]f1    `json:"full"` // % of the time every task waited: memory, io
	Lvl   int      `json:"lvl"`  // the verdict: 0 calm, 1 something waits, 2 it hurts
	Title string   `json:"vt"`
	Why   string   `json:"vd"`
}

func clip2(s string, n int) string {
	if len(s) > n {
		return s[:n]
	}
	return s
}

func ioData(top sysstat.Top, mem sysstat.Mem, cpu float64) *ioMsg {
	st := ioR.Get()
	some, fullMem, fullIO := sysstat.PSI()
	m := &ioMsg{Who: []whoMsg{}, Dev: [][3]any{}, PSI: [3]f1{f1(some[0]), f1(some[1]), f1(some[2])}, Full: [2]f1{f1(fullMem), f1(fullIO)}}
	for _, x := range st.Who[:min(len(st.Who), 6)] {
		m.Who = append(m.Who, whoMsg{clip2(ascii(x.Name), 15), int64(x.Read), int64(x.Write), x.Kind})
	}
	for _, d := range st.Dev[:min(len(st.Dev), 2)] {
		m.Dev = append(m.Dev, [3]any{d.Name, int(d.Busy + 0.5), f1(d.AwaitMs)})
	}
	m.Lvl, m.Title, m.Why = diagnose(some, fullMem, fullIO, st, top, mem, cpu)
	return m
}

func bps(v float64) string {
	switch {
	case v >= 1e9:
		return fmt.Sprintf("%.1f GB/s", v/1e9)
	case v >= 1e6:
		return fmt.Sprintf("%.0f MB/s", v/1e6)
	default:
		return fmt.Sprintf("%.0f KB/s", v/1e3)
	}
}

// diagnose reads the three pressures (the share of time tasks waited) next to what is busy, and says which resource
// holds the machine back and who is behind it. Pressure, not utilisation, is the measure: a CPU at 100% with nobody
// waiting is fine, a disk at 40% with every task stuck on it is not.
func diagnose(some [3]float64, fullMem, fullIO float64, st sysstat.IOStat, top sysstat.Top, mem sysstat.Mem, cpu float64) (lvl int, title, why string) {
	worst, p := 0, some[0]
	for i := 1; i < 3; i++ {
		if some[i] > p {
			worst, p = i, some[i]
		}
	}
	// a stalled disk or memory (every task waits) weighs more than some task waiting
	if fullIO > 1 && fullIO*2 > p {
		worst, p = 2, fullIO*2
	}
	if fullMem > 1 && fullMem*2 > p {
		worst, p = 1, fullMem*2
	}
	switch {
	case p < 5:
		lvl = 0
	case p < 20:
		lvl = 1
	default:
		lvl = 2
	}
	if lvl == 0 {
		busiest := ""
		if len(st.Dev) > 0 && st.Dev[0].Busy > 60 {
			busiest = fmt.Sprintf("%s is %.0f%% busy but nothing waits for it", st.Dev[0].Name, st.Dev[0].Busy)
		} else if cpu > 85 {
			busiest = fmt.Sprintf("the CPU is at %.0f%% but nothing waits for it", cpu)
		} else {
			// the tiles already show the numbers: say who is behind them
			var parts []string
			if len(top.CPU) > 0 && top.CPU[0].V >= 20 {
				parts = append(parts, fmt.Sprintf("%s %.0f%% CPU", top.CPU[0].Name, top.CPU[0].V))
			}
			if w, ok := culprit(st.Who); ok && w.Read+w.Write >= 1e6 {
				parts = append(parts, ioDoes(w))
			}
			if len(parts) == 0 {
				parts = append(parts, fmt.Sprintf("idle: CPU %.0f%%, memory %.0f%%", cpu, 100*mem.RAMUsed/max(1, sysstat.MemTotalBytes())))
			}
			busiest = strings.Join(parts, ", ")
		}
		return 0, "Nothing is waiting", clip2(ascii(busiest), 71)
	}
	var who string
	switch worst {
	case 0:
		if len(top.CPU) > 0 {
			who = fmt.Sprintf("%s takes %.0f%% of a core", top.CPU[0].Name, top.CPU[0].V)
		}
		title = fmt.Sprintf("CPU: tasks wait %.0f%% of the time", some[0])
	case 1:
		if len(top.Mem) > 0 {
			who = fmt.Sprintf("%s holds %.1f GB", top.Mem[0].Name, top.Mem[0].V/1e9)
		}
		if mem.Swap > 5 {
			who += fmt.Sprintf(" - swap %d%%", mem.Swap)
		}
		title = fmt.Sprintf("Memory: tasks wait %.0f%% of the time", some[1])
	default:
		var parts []string // who first: the board cuts the end of a long line
		if w, ok := culprit(st.Who); ok {
			parts = append(parts, ioDoes(w))
		}
		if len(st.Dev) > 0 {
			d := st.Dev[0]
			parts = append(parts, fmt.Sprintf("%s %.0f%% busy, %.1f ms a request", d.Name, d.Busy, d.AwaitMs))
		}
		who = strings.Join(parts, " - ")
		title = fmt.Sprintf("Disk: tasks wait %.0f%% of the time", some[2])
	}
	return lvl, clip2(title, 47), clip2(ascii(who), 71) // the board keeps 71 characters
}

// culprit is the unit behind the disk traffic: the heaviest, but not the kernel's own writeback when a unit moves a
// tenth as much (the kernel writes back what someone else wrote).
func culprit(who []sysstat.WhoIO) (sysstat.WhoIO, bool) {
	if len(who) == 0 {
		return sysstat.WhoIO{}, false
	}
	if who[0].Name == "kernel" {
		for _, w := range who[1:] {
			if w.Name != "other users" && (w.Read+w.Write)*10 >= who[0].Read+who[0].Write {
				return w, true
			}
		}
	}
	return who[0], true
}

// ioDoes says what a unit does to the disks: "dd writes 76 MB/s"
func ioDoes(w sysstat.WhoIO) string {
	verb, v := "writes", w.Write
	if w.Read > w.Write {
		verb, v = "reads", w.Read
	}
	return fmt.Sprintf("%s %s %s", w.Name, verb, bps(v))
}

var cpuLast atomic.Uint64 // the smoothed CPU %, as the metrics line sent it

func cpuNow() float64 { return math.Float64frombits(cpuLast.Load()) }
