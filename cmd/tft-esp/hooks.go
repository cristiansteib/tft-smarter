package main

// What coding agents' hooks report (tft-notify hook, set up by tft-notify agents-install): any agent, from any
// account, says when it starts working, waits for the user, goes idle or ends. It joins what the other sources know
// (Claude Code's session files, herdr) by key or by process; an agent nothing else sees shows from its hooks alone.

import (
	"fmt"
	"os"
	"path/filepath"
	"strconv"
	"sync"
	"time"

	"github.com/cristiansteib/tft-smarter/internal/notify"
	"github.com/cristiansteib/tft-smarter/internal/sysstat"
)

const hookForget = 12 * time.Hour // an agent not heard from for this long (and whose process is unknown) is gone

type hooked struct {
	a  sysstat.AgentInfo
	at time.Time
}

var hookAgents = struct {
	sync.Mutex
	by map[int]map[string]hooked // uid -> key -> agent
}{by: map[int]map[string]hooked{}}

// takeAgent keeps one hook report from uid.
func takeAgent(uid int, r *notify.AgentReport, now time.Time) error {
	if uid < 0 {
		return fmt.Errorf("agent: who is calling is unknown")
	}
	if r == nil || r.Session == "" || r.Tool == "" {
		return fmt.Errorf("agent: give a tool and a session")
	}
	key := r.Tool + ":" + r.Session
	if r.Tool == "claude-code" {
		key = "claude:" + r.Session // as its session file names it
	}
	hookAgents.Lock()
	defer hookAgents.Unlock()
	m := hookAgents.by[uid]
	if m == nil {
		m = map[string]hooked{}
		hookAgents.by[uid] = m
	}
	if r.State == "end" {
		delete(m, key)
		return nil
	}
	if len(m) >= 32 {
		if _, ok := m[key]; !ok {
			return fmt.Errorf("agent: too many")
		}
	}
	a := sysstat.AgentInfo{Key: key, Kind: r.Tool, Name: filepath.Base(r.Cwd), State: r.State, Since: now, Pid: r.Pid}
	if old, ok := m[key]; ok && old.a.State == a.State {
		a.Since = old.a.Since // the same state goes on
	}
	m[key] = hooked{a, now}
	return nil
}

func alive(pid int) bool {
	if pid <= 0 {
		return true // unknown: the age decides
	}
	_, err := os.Stat("/proc/" + strconv.Itoa(pid))
	return err == nil
}

// hookedFor is uid's agents as their hooks last said, the ones gone dropped.
func hookedFor(uid int, now time.Time) []sysstat.AgentInfo {
	hookAgents.Lock()
	defer hookAgents.Unlock()
	var out []sysstat.AgentInfo
	for k, h := range hookAgents.by[uid] {
		if !alive(h.a.Pid) || (h.a.Pid <= 0 && now.Sub(h.at) > hookForget) {
			delete(hookAgents.by[uid], k)
			continue
		}
		out = append(out, h.a)
	}
	return out
}

func hookUIDs() []int {
	hookAgents.Lock()
	defer hookAgents.Unlock()
	var out []int
	for uid, m := range hookAgents.by {
		if len(m) > 0 {
			out = append(out, uid)
		}
	}
	return out
}

// joinHooked adds hook-reported agents to a user's: one another source already sees (same key, or same process)
// takes the hook's state when the hook spoke last, except Claude Code's own session file, which knows more states
// (a background command, waiting) and is as fresh.
func joinHooked(u *sysstat.UserContext, hs []sysstat.AgentInfo) {
	for _, h := range hs {
		found := false
		for i := range u.Agents {
			a := &u.Agents[i]
			if a.Key != h.Key && (h.Pid <= 0 || a.Pid != h.Pid) {
				continue
			}
			found = true
			fromFile := a.Kind == "claude-code" && a.Key == h.Key
			if !fromFile && h.Since.After(a.Since) {
				a.State, a.Since = h.State, h.Since
			}
			break
		}
		if !found {
			u.Agents = append(u.Agents, h)
		}
	}
}

// hookedNow is what the hooks last said, by user, for tft-esp status.
func hookedNow() map[string][]string {
	out := map[string][]string{}
	hookAgents.Lock()
	defer hookAgents.Unlock()
	for uid, m := range hookAgents.by {
		for k, h := range m {
			out[sysstat.UserName(uid)] = append(out[sysstat.UserName(uid)], k+" "+h.a.State+" since "+h.a.Since.Format("15:04:05"))
		}
	}
	return out
}
