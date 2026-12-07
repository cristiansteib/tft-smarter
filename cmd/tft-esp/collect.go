package main

// What tft-esp gathers for the board besides the live metrics: the slower data (Docker, Claude, processes, disks,
// time zones, Claude Code sessions), read every two seconds.

import (
	"strings"
	"time"

	"github.com/cristiansteib/tft-smarter/internal/sysstat"
)

func memPct(m sysstat.Mem) float64 {
	if t := sysstat.MemTotalBytes(); t > 1 {
		return 100 * m.RAMUsed / t
	}
	return float64(m.RAM)
}

func slowData() slowMsg {
	d, top, lat, _ := slowC.Get()
	s := slowMsg{T: "s", Lat: lat, Top: [][2]any{}, Mem: [][2]any{}, Disks: [][2]any{}, Date: time.Now().Format("Mon 2 Jan 2006")}
	if d.OK {
		s.Docker = &dockerMsg{Up: d.Up, Total: d.Total, Bad: d.Bad, Top: [][2]any{}, BadList: d.BadNames[:min(len(d.BadNames), 5)]}
		for _, c := range d.Top[:min(len(d.Top), 8)] {
			s.Docker.Top = append(s.Docker.Top, [2]any{c.Name, int(c.V / 1e6)})
		}
	}
	m := latestCtx()
	if c := m.claude(); c != nil && (c.Ctx >= 0 || c.S5h >= 0) {
		s.Claude = claudeOf(c, time.Now())
	}
	s.User = m.active
	for _, p := range top.CPU[:min(len(top.CPU), 10)] { // the Processes screen lists ten of each
		s.Top = append(s.Top, [2]any{p.Name, f1(p.V)})
	}
	for _, p := range top.Mem[:min(len(top.Mem), 10)] {
		s.Mem = append(s.Mem, [2]any{p.Name, int(p.V / 1e6)})
	}
	for _, x := range sysstat.Disks() {
		s.Disks = append(s.Disks, [2]any{x.Name, x.Pct})
	}
	s.Zones = zonesAt(zoneList, time.Now())
	now := time.Now()
	s.Agents = m.agentList(now)
	s.AI = aiData(aiR.Get(), gpuR.Get(), now)
	if ioR != nil {
		s.IO = ioData(top, sysstat.ReadMem(), cpuNow())
	}
	return s
}

func aiData(ai sysstat.LocalAI, g sysstat.GPU, now time.Time) *aiMsg {
	if len(ai.Servers) == 0 {
		return nil
	}
	gb := func(b int64) f1 { return f1(float64(b) / 1e9) }
	m := &aiMsg{Srv: []aiSrvMsg{}, Run: []aiRunMsg{}, Ph: map[string]int{sysstat.AIPrompt: aiPrompt, sysstat.AIGen: aiGen, sysstat.AILoad: aiLoad}[ai.Phase],
		TPS: f1(ai.TPS), PPS: f1(ai.PPS), Prog: ai.Prog, Gen: ai.Gen, Last: f1(ai.Last), LastN: ai.LastToks, Req: ai.Reqs,
		CPU: int(ai.CPU + 0.5), VU: g.UsedMB, VT: g.TotalMB}
	for _, s := range ai.Servers[:min(len(ai.Servers), 3)] {
		at := s.Container
		if at == "" {
			at = "host"
			if _, port, ok := strings.Cut(s.Addr, ":"); ok {
				at += " :" + port
			}
		}
		m.Srv = append(m.Srv, aiSrvMsg{clip(s.Version, 11), clip(ascii(at), 23), s.Models, gb(s.Disk)})
	}
	for _, r := range ai.Loaded[:min(len(ai.Loaded), 3)] {
		exp := -1
		if !r.Expires.IsZero() && r.Expires.Year() < 2200 { // "forever" is a date far away
			exp = max(0, int(r.Expires.Sub(now).Seconds()))
		}
		m.Run = append(m.Run, aiRunMsg{clip(ascii(r.Name), 31), clip(r.Params, 7), clip(r.Quant, 9), gb(r.Size), gb(r.VRAM), r.Ctx, exp, r.Server})
	}
	return m
}

func atoi(s string) int {
	n := 0
	for _, c := range strings.TrimSpace(s) {
		if c < '0' || c > '9' {
			break
		}
		n = n*10 + int(c-'0')
	}
	return n
}

// claudeOf is what the board shows of Claude's usage: the three rings and the strip under them.
func claudeOf(c *sysstat.Claude, now time.Time) *claudeMsg {
	m := &claudeMsg{Ctx: c.Ctx, S5h: c.S5h, Wk: c.Wk, Reset: c.S5hResetMin, Busy: c.Busy,
		Tok: (c.CtxTok + 500) / 1000, Win: c.CtxWin / 1000, Model: strings.TrimPrefix(c.Model, "claude-"),
		Proj: c.WkProj, Age: c.UsageAge, RS: -1, WS: -1}
	if !c.SessionResetAt.IsZero() {
		m.RS = max(-1, int(c.SessionResetAt.Sub(now).Seconds()))
		m.End = c.SessionResetAt.Local().Format("15:04")
	}
	if !c.WeeklyResetAt.IsZero() {
		m.WkAt = c.WeeklyResetAt.Local().Format("Mon 15:04")
		m.WS = max(-1, int(c.WeeklyResetAt.Sub(now).Seconds()))
		if c.Wk >= 0 { // the week is the 7 days up to its reset: an even spread would have used this much by now
			gone := 100 * (1 - float64(c.WeeklyResetAt.Sub(now))/float64(7*24*time.Hour))
			m.Plan = int(float64(c.Wk) - min(100, max(0, gone)) + 0.5*sign(float64(c.Wk)-gone))
		}
	}
	return m
}

func sign(x float64) float64 {
	if x < 0 {
		return -1
	}
	return 1
}
