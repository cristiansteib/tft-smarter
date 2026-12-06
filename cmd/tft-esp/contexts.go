package main

// The whole machine's context, not just this account's: every user who runs `tft-esp feed` (a user service) sends
// what their account knows (its coding agents, its Claude usage) to this daemon over the shared socket, which tells
// who is calling from the socket itself (SO_PEERCRED), not from what they say. The daemon adds its own account's, and
// knows who sits at the machine (logind's active session), whose Claude usage the screen shows.

import (
	"fmt"
	"log"
	"net"
	"os"
	"sort"
	"strings"
	"sync"
	"syscall"
	"time"

	"github.com/cristiansteib/tft-smarter/internal/notify"
	"github.com/cristiansteib/tft-smarter/internal/sysstat"
)

const (
	feedEvery = 2 * time.Second
	feedStale = 10 * time.Second // a feed not heard from for this long is gone (its user logged out, or stopped it)
)

type feedEntry struct {
	ctx sysstat.UserContext
	at  time.Time
}

var feeds = struct {
	sync.Mutex
	by map[int]feedEntry // by uid
}{by: map[int]feedEntry{}}

// takeFeed keeps what uid's feeder sent, under that uid's own name whatever the feed says.
func takeFeed(uid int, c *sysstat.UserContext) error {
	if uid < 0 {
		return fmt.Errorf("feed: who is calling is unknown")
	}
	if uid == os.Getuid() { // this account's context is the daemon's own
		return nil
	}
	if c == nil {
		return fmt.Errorf("feed: nothing in it")
	}
	c.User = sysstat.UserName(uid)
	if len(c.Agents) > 16 {
		c.Agents = c.Agents[:16]
	}
	feeds.Lock()
	feeds.by[uid] = feedEntry{*c, time.Now()}
	feeds.Unlock()
	return nil
}

// peerUID is the uid of the process at the other end of a unix socket (-1 when unknown).
func peerUID(c net.Conn) int {
	uc, ok := c.(*net.UnixConn)
	if !ok {
		return -1
	}
	raw, err := uc.SyscallConn()
	if err != nil {
		return -1
	}
	uid := -1
	raw.Control(func(fd uintptr) { uid = peerCredUID(int(fd)) })
	return uid
}

func peerCredUID(fd int) int {
	cr, err := syscall.GetsockoptUcred(fd, syscall.SOL_SOCKET, syscall.SO_PEERCRED)
	if err != nil {
		return -1
	}
	return int(cr.Uid)
}

// machineCtx is everybody's context at one moment.
type machineCtx struct {
	active string                // who sits at the machine ("" when unknown)
	users  []sysstat.UserContext // this account's first, then the feeds
}

// claude is the usage to show: the active user's when known, else this account's.
func (m machineCtx) claude() *sysstat.Claude {
	for _, u := range m.users {
		if u.User == m.active && u.Claude != nil {
			return u.Claude
		}
	}
	if len(m.users) > 0 {
		return m.users[0].Claude
	}
	return nil
}

// ctxNow is the latest machineCtx: gathering runs herdr and loginctl, so it has its own goroutine (watchCtx) rather
// than holding up the metrics.
var ctxNow struct {
	sync.Mutex
	m machineCtx
}

func latestCtx() machineCtx {
	ctxNow.Lock()
	defer ctxNow.Unlock()
	return ctxNow.m
}

// watchCtx gathers the machine's context every two seconds, and posts notices for what changed.
func watchCtx() {
	for {
		m := gatherCtx()
		ctxNow.Lock()
		ctxNow.m = m
		ctxNow.Unlock()
		agentNotices(m, time.Now())
		time.Sleep(feedEvery)
	}
}

func gatherCtx() machineCtx {
	own := sysstat.LocalContext()
	m := machineCtx{active: sysstat.ActiveUser(), users: []sysstat.UserContext{own}}
	feeds.Lock()
	for uid, f := range feeds.by {
		if time.Since(f.at) > feedStale {
			delete(feeds.by, uid)
			continue
		}
		m.users = append(m.users, f.ctx)
	}
	feeds.Unlock()
	// what the agents' hooks say, joined to their user's (a user with hooks and no feeder shows too)
	now := time.Now()
	for _, uid := range hookUIDs() {
		name := sysstat.UserName(uid)
		i := 0
		for i < len(m.users) && m.users[i].User != name {
			i++
		}
		if i == len(m.users) {
			m.users = append(m.users, sysstat.UserContext{User: name})
		}
		joinHooked(&m.users[i], hookedFor(uid, now))
	}
	sort.SliceStable(m.users[1:], func(i, j int) bool { return m.users[1+i].User < m.users[1+j].User })
	return m
}

// agentList is every user's agents, as the board's stage shows them: at most 8, those that need the user or work
// first when there are more, each keeping its place (ordered by user and key) otherwise.
func (m machineCtx) agentList(now time.Time) []agentMsg {
	type item struct {
		a    sysstat.AgentInfo
		rank int
	}
	var all []item
	users := 0
	for _, u := range m.users {
		if len(u.Agents) > 0 {
			users++
		}
		for _, a := range u.Agents {
			a.User = u.User
			r := map[string]int{"waiting": 0, "busy": 1, "shell": 2}[a.State]
			if a.State == "idle" || a.State == "" {
				r = 3
			}
			all = append(all, item{a, r})
		}
	}
	if len(all) > 8 {
		sort.SliceStable(all, func(i, j int) bool {
			if all[i].rank != all[j].rank {
				return all[i].rank < all[j].rank
			}
			return all[i].a.Since.After(all[j].a.Since) // the most recent idle ones
		})
		all = all[:8]
	}
	sort.SliceStable(all, func(i, j int) bool {
		if all[i].a.User != all[j].a.User {
			return all[i].a.User < all[j].a.User
		}
		return all[i].a.Key < all[j].a.Key
	})
	out := []agentMsg{}
	for _, it := range all {
		a := it.a
		name := a.Name
		if name == "" || name == "." {
			name = a.Kind
		}
		if users > 1 && a.User != "" { // whose it is, when several accounts have agents: c:fichero
			name = a.User[:1] + ":" + name
		}
		st := map[string]int{"busy": agentBusy, "shell": agentShell, "waiting": agentWaiting}[a.State]
		id := a.Key
		if i := strings.LastIndexByte(id, ':'); i >= 0 {
			id = id[i+1:]
		}
		out = append(out, agentMsg{
			ID: clip(a.User+id, 8), Name: clip(ascii(name), 18), Busy: st == agentBusy || st == agentShell, St: st,
			For:  min(max(0, int(now.Sub(a.Since).Seconds())), 65535),
			Kind: clip(a.Kind, 11), Ti: clip(ascii(a.Title), 31), Tok: (a.CtxTok + 500) / 1000, Win: winK(a.CtxWin), Sub: min(a.Subs, 9),
		})
	}
	return out
}

// ---- notices when an agent needs the user, or finishes a long turn ----

type agentSeen struct {
	state string
	since time.Time
}

var (
	agentsSeen  map[string]agentSeen // by user/key; nil until the first look (nothing is news then)
	finishAfter = 20 * time.Second   // a turn shorter than this ends without a notice
)

// agentNotices compares the agents with the last look: an agent that starts waiting for the user gets a notice (gone
// once it stops waiting), and one that ends a turn of a while gets a short one.
func agentNotices(m machineCtx, now time.Time) {
	seen := map[string]agentSeen{}
	first := agentsSeen == nil
	for _, u := range m.users {
		for _, a := range u.Agents {
			k := u.User + "/" + a.Key
			seen[k] = agentSeen{a.State, a.Since}
			if first {
				continue
			}
			was, ok := agentsSeen[k]
			name := a.Name
			if name == "" {
				name = a.Kind
			}
			who := ""
			if len(m.users) > 1 {
				who = u.User
			}
			id := "agent-" + noticeID(k)
			switch {
			case a.State == "waiting" && (!ok || was.state != "waiting"):
				body := a.Title
				if who != "" {
					body = strings.TrimSpace(who + " · " + body)
				}
				ttl := 0
				inbox.Add(notify.Message{ID: id, Level: "action", Title: name + " needs you", Body: body,
					Source: kindLabel(a.Kind), Icon: "bell", TTL: &ttl}, now)
			case ok && was.state == "waiting" && a.State != "waiting":
				inbox.Dismiss(id, false, "ui", now)
			}
			if ok && (was.state == "busy" || was.state == "shell") && a.State == "idle" && now.Sub(was.since) >= finishAfter {
				ttl := 8
				body := a.Title
				if who != "" {
					body = strings.TrimSpace(who + " · " + body)
				}
				inbox.Add(notify.Message{ID: id, Level: "success", Title: name + " finished", Body: body,
					Source: kindLabel(a.Kind), Icon: "check", TTL: &ttl}, now)
			}
		}
	}
	for k := range agentsSeen { // gone while waiting: its notice goes too
		if _, ok := seen[k]; !ok && agentsSeen[k].state == "waiting" {
			inbox.Dismiss("agent-"+noticeID(k), false, "ui", now)
		}
	}
	agentsSeen = seen
}

func kindLabel(k string) string {
	switch k {
	case "claude-code", "":
		return "Claude Code"
	}
	return k
}

// noticeID makes a notice id from an agent's key (letters, digits, - only).
func noticeID(k string) string {
	var b strings.Builder
	for _, r := range k {
		if r >= 'a' && r <= 'z' || r >= 'A' && r <= 'Z' || r >= '0' && r <= '9' {
			b.WriteRune(r)
		} else {
			b.WriteByte('-')
		}
	}
	return clip(b.String(), 48)
}

// ---- the feeder: tft-esp feed ----

// feedLoop sends this account's context to the daemon every two seconds, for as long as it runs.
func feedLoop() {
	warned := false
	for {
		c := sysstat.LocalContext()
		err := notify.CallDaemon("tft-esp", espRequest{Request: notify.Request{Cmd: "feed"}, Feed: &c}, nil, 5*time.Second)
		if err != nil && !warned {
			log.Printf("feed: %v (retrying)", err)
		}
		if err == nil && warned {
			log.Printf("feed: reaching the daemon again")
		}
		warned = err != nil
		time.Sleep(feedEvery)
	}
}

// winK is a context window as the board takes it, in thousands: -1 stays -1 (still being read).
func winK(w int) int {
	if w < 0 {
		return -1
	}
	return w / 1000
}
