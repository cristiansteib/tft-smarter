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
	if c := sysstat.ClaudeStats(); c.Ctx >= 0 || c.S5h >= 0 {
		s.Claude = &claudeMsg{c.Ctx, c.S5h, c.Wk, c.S5hResetMin, c.Busy}
	}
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
	s.Agents = []agentMsg{}
	for _, a := range sysstat.ClaudeAgents() {
		if len(s.Agents) == 8 {
			break
		}
		st := map[string]int{"busy": agentBusy, "shell": agentShell, "waiting": agentWaiting}[a.State]
		secs := min(max(0, int(time.Since(a.Since).Seconds())), 65535)
		s.Agents = append(s.Agents, agentMsg{ID: a.ID[:min(len(a.ID), 8)], Name: clip(a.Project, 18), Busy: a.Busy, St: st, For: secs})
	}
	return s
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
