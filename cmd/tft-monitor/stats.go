package main

// The daemon's view of the PC, read through internal/sysstat (shared with tft-esp). The types here are the ones the
// panel, alerts and frames were written against; these adapters only copy fields across.

import (
	"time"

	"github.com/cristiansteib/tft-smarter/internal/sysstat"
)

func readFile(p string) string                        { return sysstat.ReadFile(p) }
func cpuTimes() (idle, total uint64)                  { return sysstat.CPUTimes() }
func loadAvg() [3]int                                 { return sysstat.LoadAvg() }
func netBytes() (rx, tx uint64)                       { return sysstat.NetBytes() }
func cpuTempFile() string                             { return sysstat.CPUTempFile() }
func memTotalBytes() float64                          { return sysstat.MemTotalBytes() }
func kbps(cur, prev uint64, dt float64) int           { return sysstat.Kbps(cur, prev, dt) }
func psi() (some [3]float64, fullMem, fullIO float64) { return sysstat.PSI() }
func nvmeTemp() int                                   { return sysstat.NVMeTemp() }

type memInfo struct {
	ram, swap                    int     // percent in use
	ramUsed, swapUsed, swapTotal float64 // bytes
}

func readMem() memInfo {
	m := sysstat.ReadMem()
	return memInfo{m.RAM, m.Swap, m.RAMUsed, m.SwapUsed, m.SwapTotal}
}

type disk struct {
	name string
	pct  int
}

func disks() []disk {
	var out []disk
	for _, d := range sysstat.Disks() {
		out = append(out, disk{d.Name, d.Pct})
	}
	return out
}

type gpuInfo struct{ util, temp, vram, watts, limit int }

func toGPU(g sysstat.GPU) gpuInfo { return gpuInfo{g.Util, g.Temp, g.VRAM, g.Watts, g.Limit} }

type gpuReader struct{ r *sysstat.GPUReader }

func startGPU() *gpuReader        { return &gpuReader{sysstat.StartGPU()} }
func (g *gpuReader) get() gpuInfo { return toGPU(g.r.Get()) }

type nameVal struct {
	name string
	v    float64
}

func toNameVals(v []sysstat.NameVal) []nameVal {
	out := make([]nameVal, len(v))
	for i, x := range v {
		out[i] = nameVal{x.Name, x.V}
	}
	return out
}

type dockerInfo struct {
	ok                                    bool
	total, up, unhealthy, restarting, bad int
	badNames                              []string
	top                                   []nameVal // by memory, bytes
}

type topInfo struct {
	cpu []nameVal // percent of one core
	mem []nameVal // bytes
}

// bg holds data that is slow to collect; goroutines refresh it and the main loop only reads it.
type bg struct{ c *sysstat.Collectors }

func startCollectors() *bg { return &bg{sysstat.StartCollectors()} }

func (b *bg) get() (dockerInfo, topInfo, int, int) {
	d, t, lat, fails := b.c.Get()
	return dockerInfo{d.OK, d.Total, d.Up, d.Unhealthy, d.Restarting, d.Bad, d.BadNames, toNameVals(d.Top)},
		topInfo{toNameVals(t.CPU), toNameVals(t.Mem)}, lat, fails
}

type claudeInfo struct {
	ctx, s5h, s5hResetMin, wk, busy int
	sessions                        int // live Claude Code sessions
	// from the usage file: exact reset times, and when the numbers were fetched
	sessionResetAt, weeklyResetAt, fetchedAt time.Time
}

func claudeStats() claudeInfo {
	c := sysstat.ClaudeStats()
	return claudeInfo{c.Ctx, c.S5h, c.S5hResetMin, c.Wk, c.Busy, c.Sessions, c.SessionResetAt, c.WeeklyResetAt, c.FetchedAt}
}
