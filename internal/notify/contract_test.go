package notify

import (
	"bufio"
	"encoding/json"
	"net"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"time"
)

func TestAnswerAndWait(t *testing.T) {
	b := &Inbox{}
	n, err := b.Add(Message{Title: "Deploy to prod?", Level: "action", Buttons: []string{"Approve", " Deny ", "Approve", "x", "too many"}}, time.Now())
	if err != nil {
		t.Fatal(err)
	}
	if len(n.Buttons) != 3 || n.Buttons[1] != "Deny" {
		t.Fatalf("buttons: trimmed, unique, at most 3: %q", n.Buttons)
	}
	done := make(chan Answer)
	go func() { done <- b.Wait(n.ID, 5*time.Second) }()
	time.Sleep(20 * time.Millisecond)
	if b.Answer(n.ID, "Maybe", "touch", time.Now()) {
		t.Fatal("a label the notice does not have must not answer it")
	}
	if !b.Answer(n.ID, "Deny", "touch", time.Now()) {
		t.Fatal("answer refused")
	}
	if a := <-done; a.Result != "button" || a.Button != "Deny" || a.By != "touch" {
		t.Fatalf("wait: %+v", a)
	}
	if g, _ := b.Get(n.ID, time.Now()); g.State != "answered" || g.Answer != "Deny" {
		t.Fatalf("closed as answered: %+v", g)
	}
	if a := b.Wait(n.ID, time.Second); a.Result != "button" {
		t.Fatalf("waiting on an answered notice returns at once: %+v", a)
	}
	short, _ := b.Add(Message{Title: "brief", TTL: ip(1)}, time.Now())
	if a := b.Wait(short.ID, 5*time.Second); a.Result != "expired" {
		t.Fatalf("expiry ends the wait: %+v", a)
	}
	other, _ := b.Add(Message{Title: "stays", TTL: ip(0)}, time.Now())
	if a := b.Wait(other.ID, 50*time.Millisecond); a.Result != "timeout" {
		t.Fatalf("timeout: %+v", a)
	}
	if a := b.Wait("nope", time.Second); a.Result != "unknown" {
		t.Fatalf("unknown id: %+v", a)
	}
}

func TestMessageExtras(t *testing.T) {
	m := Message{Title: "x", Icon: "Rocket", Chart: make([]float64, 100)}
	if _, err := m.Normalize(); err != nil || m.Icon != "rocket" || len(m.Chart) != MaxChart {
		t.Fatalf("icon %q chart %d err %v", m.Icon, len(m.Chart), err)
	}
	if _, err := (&Message{Title: "x", Icon: "unicorn"}).Normalize(); err == nil {
		t.Fatal("an unknown icon must fail")
	}
}

func TestPageNormalize(t *testing.T) {
	v := 42.0
	p := Page{ID: "ci", Widgets: []Widget{{Type: "GAUGE", Value: &v}, {Type: "kv", Rows: Fields{{"a", "b"}}}}}
	if err := p.Normalize(); err != nil || p.Title != "ci" || p.Widgets[0].Type != "gauge" || p.Widgets[0].Max != 100 {
		t.Fatalf("%+v %v", p, err)
	}
	for _, bad := range []Page{{Widgets: []Widget{{Type: "text"}}}, {ID: "x"}, {ID: "x", Widgets: []Widget{{Type: "video"}}}} {
		if bad.Normalize() == nil {
			t.Errorf("must fail: %+v", bad)
		}
	}
}

// fakeDaemon answers the control socket like a daemon: ok for the commands it knows, "unknown cmd" otherwise.
func fakeDaemon(t *testing.T, path string, knows map[string]bool) *[]string {
	l, err := net.Listen("unix", path)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { l.Close() })
	var mu sync.Mutex
	got := &[]string{}
	go func() {
		for {
			c, err := l.Accept()
			if err != nil {
				return
			}
			var r Request
			line, _ := bufio.NewReader(c).ReadBytes('\n')
			json.Unmarshal(line, &r)
			mu.Lock()
			*got = append(*got, r.Cmd)
			mu.Unlock()
			if knows[r.Cmd] {
				c.Write([]byte(`{"ok":true,"data":{"id":"` + filepath.Base(path) + `"}}` + "\n"))
			} else {
				c.Write([]byte(`{"ok":false,"error":"unknown cmd"}` + "\n"))
			}
			c.Close()
		}
	}()
	return got
}

func TestClientReachesEveryDaemon(t *testing.T) {
	dir := t.TempDir()
	t.Setenv("XDG_RUNTIME_DIR", dir)
	SharedSocket = "@tft-test-nobody-" + filepath.Base(dir) // never reach a real daemon's shared socket
	defer func() { SharedSocket = "@tft-monitor" }()
	ds := Daemons()
	ds[1].Shared = "@tft-test-nobody2-" + filepath.Base(dir)
	if !strings.HasSuffix(ds[0].Socket, "tft-monitor.ctl") || !strings.HasSuffix(ds[1].Socket, "tft-esp.ctl") {
		t.Fatalf("sockets: %+v", ds)
	}
	if err := Call(Request{Cmd: "notify"}, nil); err == nil || !strings.Contains(err.Error(), "no screen daemon") {
		t.Fatalf("nothing running: %v", err)
	}
	mega := fakeDaemon(t, ds[0].Socket, map[string]bool{"notify": true, "notices": true})
	esp := fakeDaemon(t, ds[1].Socket, map[string]bool{"notify": true, "notices": true, "page": true, "wait": true})

	var r struct{ ID string }
	if err := Call(Request{Cmd: "notify"}, &r); err != nil || r.ID != "tft-monitor.ctl" {
		t.Fatalf("notify: %v %+v", err, r)
	}
	if err := Call(Request{Cmd: "page"}, nil); err != nil {
		t.Fatalf("a page reaches tft-esp even though tft-monitor does not know it: %v", err)
	}
	r.ID = ""
	if err := Call(Request{Cmd: "wait"}, &r); err != nil || r.ID != "tft-esp.ctl" {
		t.Fatalf("wait goes to the daemon that knows it: %v %+v", err, r)
	}
	if err := Call(Request{Cmd: "notices"}, nil); err != nil {
		t.Fatal(err)
	}
	time.Sleep(20 * time.Millisecond)
	want := func(got *[]string, cmds string) {
		if strings.Join(*got, " ") != cmds {
			t.Errorf("got %q, want %q", strings.Join(*got, " "), cmds)
		}
	}
	want(mega, "notify page wait notices") // asked first, said no to page and wait
	want(esp, "notify page wait")          // notices was answered by tft-monitor already
	if err := Call(Request{Cmd: "flash"}, nil); err == nil {
		t.Fatal("a command nobody knows must fail")
	}
	t.Setenv("TFT_DAEMON", "tft-esp")
	*mega, *esp = nil, nil
	Call(Request{Cmd: "notify"}, nil)
	time.Sleep(20 * time.Millisecond)
	want(mega, "") // TFT_DAEMON keeps the notice off the other screen
	want(esp, "notify")
}
