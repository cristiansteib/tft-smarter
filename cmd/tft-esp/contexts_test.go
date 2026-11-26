package main

import (
	"net"
	"os"
	"strings"
	"testing"
	"time"

	"github.com/cristiansteib/tft-smarter/internal/notify"
	"github.com/cristiansteib/tft-smarter/internal/sysstat"
)

func TestFeedIsFiledUnderTheCallersUser(t *testing.T) {
	c := &sysstat.UserContext{User: "someone-else", Agents: []sysstat.AgentInfo{{Key: "claude:x", State: "busy"}}}
	if err := takeFeed(0, c); err != nil { // uid 0: root, whatever the feed claims
		t.Fatal(err)
	}
	defer func() { feeds.Lock(); delete(feeds.by, 0); feeds.Unlock() }()
	feeds.Lock()
	got := feeds.by[0].ctx.User
	feeds.Unlock()
	if got != "root" {
		t.Fatalf("filed under %q, want root", got)
	}
	if err := takeFeed(-1, c); err == nil {
		t.Fatal("a feed from an unknown caller was taken")
	}
	if err := takeFeed(os.Getuid(), c); err != nil { // its own account: ignored, not an error
		t.Fatal(err)
	}
}

func TestAgentListAcrossUsers(t *testing.T) {
	now := time.Now()
	m := machineCtx{active: "cristian", users: []sysstat.UserContext{
		{User: "dev", Agents: []sysstat.AgentInfo{{Key: "claude:aaaa", Name: "fichero", State: "shell", Since: now}}},
		{User: "cristian", Agents: []sysstat.AgentInfo{{Key: "herdr:t1", Kind: "codex", Name: "3d", State: "waiting", Since: now.Add(-90 * time.Second)}}},
	}}
	l := m.agentList(now)
	if len(l) != 2 || l[0].Name != "c:3d" || l[0].St != agentWaiting || l[0].For < 89 || l[1].Name != "d:fichero" || l[1].St != agentShell || !l[1].Busy {
		t.Fatalf("got %+v", l)
	}
	// more than 8: the waiting and working ones stay, the oldest idle ones go
	var many []sysstat.AgentInfo
	for i := 0; i < 10; i++ {
		many = append(many, sysstat.AgentInfo{Key: "k" + string(rune('a'+i)), Name: "n", State: "idle", Since: now.Add(-time.Duration(i) * time.Minute)})
	}
	many[9].State = "waiting"
	l = machineCtx{users: []sysstat.UserContext{{User: "dev", Agents: many}}}.agentList(now)
	if len(l) != 8 || !strings.Contains(l[7].ID, "kj") || l[7].St != agentWaiting {
		t.Fatalf("got %+v", l)
	}
}

func TestAgentNotices(t *testing.T) {
	inbox, agentsSeen = &notify.Inbox{}, nil
	defer func() { inbox, agentsSeen = &notify.Inbox{}, nil }()
	now := time.Now()
	ctx := func(state string, since time.Time) machineCtx {
		return machineCtx{users: []sysstat.UserContext{{User: "dev", Agents: []sysstat.AgentInfo{
			{Key: "claude:abc", Name: "fichero", Title: "admin page", State: state, Since: since}}}}}
	}
	agentNotices(ctx("waiting", now), now) // the first look: nothing is news
	if a, _ := inbox.List(now); len(a) != 0 {
		t.Fatalf("notices at start: %+v", a)
	}
	agentNotices(ctx("busy", now.Add(-time.Minute)), now)
	agentNotices(ctx("waiting", now), now)
	a, _ := inbox.List(now)
	if len(a) != 1 || a[0].Title != "fichero needs you" || a[0].Level != "action" {
		t.Fatalf("waiting: %+v", a)
	}
	agentNotices(ctx("busy", now), now) // answered: the notice goes
	if a, _ := inbox.List(now); len(a) != 0 {
		t.Fatalf("still there: %+v", a)
	}
	agentNotices(ctx("idle", now), now.Add(30*time.Second)) // a 30 s turn ended
	a, _ = inbox.List(now.Add(30 * time.Second))
	if len(a) != 1 || a[0].Title != "fichero finished" {
		t.Fatalf("finished: %+v", a)
	}
}

func TestPeerUIDOnAnAbstractSocket(t *testing.T) {
	l, err := net.Listen("unix", "@tft-esp-test-peer")
	if err != nil {
		t.Skip(err)
	}
	defer l.Close()
	got := make(chan int, 1)
	go func() {
		c, err := l.Accept()
		if err != nil {
			got <- -2
			return
		}
		got <- peerUID(c)
		c.Close()
	}()
	c, err := net.Dial("unix", "@tft-esp-test-peer")
	if err != nil {
		t.Fatal(err)
	}
	defer c.Close()
	if uid := <-got; uid != os.Getuid() {
		t.Fatalf("peer uid %d, want %d", uid, os.Getuid())
	}
}

func TestASCIIForTheBoard(t *testing.T) {
	if got := ascii("Diseña organizador — ¿Qué? 日本"); got != "Disena organizador - ?Que? ??" {
		t.Errorf("got %q", got)
	}
}
