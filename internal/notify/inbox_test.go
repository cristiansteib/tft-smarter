package notify

import (
	"testing"
	"time"
)

func ip(v int) *int { return &v }

func TestInbox(t *testing.T) {
	b, now := &Inbox{}, time.Date(2026, 11, 11, 10, 0, 0, 0, time.UTC)
	if _, err := b.Add(Message{}, now); err == nil {
		t.Fatal("a message without a title must fail")
	}
	if _, err := b.Add(Message{Title: "x", Level: "loud"}, now); err == nil {
		t.Fatal("an unknown level must fail")
	}
	info, _ := b.Add(Message{Title: "fyi"}, now)
	if info.ID == "" || info.Level != "info" || info.Expires == nil || info.Expires.Sub(now) != 20*time.Second {
		t.Fatalf("defaults: %+v", info)
	}
	act, _ := b.Add(Message{Title: "need you", Level: "urgent"}, now.Add(time.Second))
	if act.Level != "action" || act.Expires != nil {
		t.Fatalf("action stays until tapped: %+v", act)
	}
	b.Add(Message{Title: "oops", Level: "crit", ID: "ci"}, now.Add(2*time.Second))
	a, _ := b.List(now.Add(3 * time.Second))
	if len(a) != 3 || a[0].ID != act.ID || a[1].ID != "ci" || a[2].ID != info.ID {
		t.Fatalf("most urgent first: %+v", a)
	}
	// the same id updates the notice in place (it keeps its creation time)
	u, _ := b.Add(Message{Title: "oops again", Level: "error", ID: "ci", Progress: ip(140)}, now.Add(4*time.Second))
	if u.Created != now.Add(2*time.Second) || *u.Progress != 100 {
		t.Fatalf("update: %+v", u)
	}
	if a, _ := b.List(now.Add(5 * time.Second)); len(a) != 3 {
		t.Fatalf("an update must not stack: %d", len(a))
	}
	// expiry and dismissal leave the notice findable, closed
	if a, rc := b.List(now.Add(25 * time.Second)); len(a) != 2 || len(rc) != 1 || rc[0].State != "expired" {
		t.Fatalf("info expires after 20 s: %+v / %+v", a, rc)
	}
	if ids := b.Dismiss(act.ID, false, "touch", now.Add(26*time.Second)); len(ids) != 1 {
		t.Fatalf("dismiss: %v", ids)
	}
	if n, ok := b.Get(act.ID, now.Add(27*time.Second)); !ok || n.State != "dismissed" || n.DismissedBy != "touch" || n.ClosedAt == nil {
		t.Fatalf("get after dismiss: %+v", n)
	}
	// sending a closed id again shows it again
	if n, _ := b.Add(Message{Title: "back", ID: act.ID, Level: "action"}, now.Add(28*time.Second)); n.State != "active" {
		t.Fatalf("reopen: %+v", n)
	}
	if _, rc := b.List(now.Add(28 * time.Second)); len(rc) != 1 {
		t.Fatalf("a reopened notice leaves the closed list: %d", len(rc))
	}
	b.Dismiss("", true, "cli", now.Add(29*time.Second))
	if a, _ := b.List(now.Add(29 * time.Second)); len(a) != 0 {
		t.Fatalf("dismiss all left %d", len(a))
	}
	for i := 0; i < MaxActive+5; i++ {
		b.Add(Message{Title: "spam", TTL: ip(0)}, now.Add(30*time.Second))
	}
	if a, _ := b.List(now.Add(30 * time.Second)); len(a) != MaxActive {
		t.Fatalf("at most %d active, got %d", MaxActive, len(a))
	}
}
