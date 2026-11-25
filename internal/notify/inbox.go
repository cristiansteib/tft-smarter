package notify

import (
	"crypto/rand"
	"encoding/hex"
	"errors"
	"sort"
	"strconv"
	"sync"
	"time"
)

// Inbox keeps the notices sent with tft-notify (or the desktop app): the active ones are shown, most urgent first,
// until they expire, are tapped away or answered; the closed ones are kept for a while so senders can wait on them.
// Both daemons (tft-monitor, tft-esp) keep their notices in one.
type Inbox struct {
	mu      sync.Mutex
	active  []*Notice
	recent  []*Notice     // closed, newest first
	gen     uint64        // bumped on every change, so a daemon can tell when to redraw
	changed chan struct{} // closed (and replaced) on every change: Wait sleeps on it
}

const keepRecent = 30

func newID() string {
	b := make([]byte, 4)
	rand.Read(b)
	return hex.EncodeToString(b)
}

// touch records a change: wakes the waiters. Call with mu held.
func (b *Inbox) touch() {
	b.gen++
	if b.changed != nil {
		close(b.changed)
	}
	b.changed = make(chan struct{})
}

// Gen is a counter that moves whenever a notice is added, updated or closed.
func (b *Inbox) Gen() uint64 {
	b.mu.Lock()
	defer b.mu.Unlock()
	return b.gen
}

// Add shows a message. A message with the id of a notice already there (active or recently closed) updates it and
// shows it again.
func (b *Inbox) Add(m Message, now time.Time) (Notice, error) {
	ttl, err := m.Normalize()
	if err != nil {
		return Notice{}, err
	}
	b.mu.Lock()
	defer b.mu.Unlock()
	b.expire(now)
	n := &Notice{State: "active", Created: now}
	if m.ID == "" {
		m.ID = newID()
	} else if i := b.find(b.active, m.ID); i >= 0 {
		n.Created = b.active[i].Created
		b.active = append(b.active[:i], b.active[i+1:]...)
	} else if i := b.find(b.recent, m.ID); i >= 0 {
		b.recent = append(b.recent[:i], b.recent[i+1:]...)
	}
	n.Message, n.Updated = m, now
	if ttl > 0 {
		e := now.Add(ttl)
		n.Expires = &e
	}
	b.active = append(b.active, n)
	for len(b.active) > MaxActive { // too many: the least urgent, oldest one goes
		b.sort()
		b.close(b.active[len(b.active)-1], "expired", "", "", now)
	}
	b.sort()
	b.touch()
	return *n, nil
}

func (b *Inbox) find(list []*Notice, id string) int {
	for i, n := range list {
		if n.ID == id {
			return i
		}
	}
	return -1
}

func prio(n *Notice) int { _, p, _ := LevelOf(n.Level); return p }

// sort: most urgent first, then newest first.
func (b *Inbox) sort() {
	sort.SliceStable(b.active, func(i, j int) bool {
		if pi, pj := prio(b.active[i]), prio(b.active[j]); pi != pj {
			return pi > pj
		}
		return b.active[i].Updated.After(b.active[j].Updated)
	})
}

func (b *Inbox) close(n *Notice, state, by, answer string, now time.Time) {
	if i := b.find(b.active, n.ID); i >= 0 {
		b.active = append(b.active[:i], b.active[i+1:]...)
	}
	t := now
	n.State, n.ClosedAt, n.DismissedBy, n.Answer = state, &t, by, answer
	b.recent = append([]*Notice{n}, b.recent...)
	if len(b.recent) > keepRecent {
		b.recent = b.recent[:keepRecent]
	}
	b.touch()
}

func (b *Inbox) expire(now time.Time) {
	for _, n := range append([]*Notice(nil), b.active...) {
		if n.Expires != nil && !now.Before(*n.Expires) {
			b.close(n, "expired", "", "", now)
		}
	}
}

// Dismiss closes one notice (or all of them) and returns the ids it closed.
func (b *Inbox) Dismiss(id string, all bool, by string, now time.Time) []string {
	b.mu.Lock()
	defer b.mu.Unlock()
	var ids []string
	for _, n := range append([]*Notice(nil), b.active...) {
		if all || n.ID == id {
			b.close(n, "dismissed", by, "", now)
			ids = append(ids, n.ID)
		}
	}
	return ids
}

// Answer closes a notice with the button the user tapped on it. It reports whether the notice was active and had
// that button.
func (b *Inbox) Answer(id, button, by string, now time.Time) bool {
	b.mu.Lock()
	defer b.mu.Unlock()
	i := b.find(b.active, id)
	if i < 0 {
		return false
	}
	n := b.active[i]
	for _, l := range n.Buttons {
		if l == button {
			b.close(n, "answered", by, button, now)
			return true
		}
	}
	return false
}

// Get finds a notice, active or recently closed.
func (b *Inbox) Get(id string, now time.Time) (Notice, bool) {
	b.mu.Lock()
	defer b.mu.Unlock()
	b.expire(now)
	for _, l := range [][]*Notice{b.active, b.recent} {
		if i := b.find(l, id); i >= 0 {
			return *l[i], true
		}
	}
	return Notice{}, false
}

// List returns copies of the active notices (screen order) and the recently closed ones.
func (b *Inbox) List(now time.Time) (active, recent []Notice) {
	b.mu.Lock()
	defer b.mu.Unlock()
	b.expire(now)
	active, recent = []Notice{}, []Notice{}
	for _, n := range b.active {
		active = append(active, *n)
	}
	for _, n := range b.recent {
		recent = append(recent, *n)
	}
	return
}

// Wait blocks until the notice is closed (answered, dismissed or expired) or the timeout runs out, and says how it
// ended. A notice that does not exist is "unknown".
func (b *Inbox) Wait(id string, timeout time.Duration) Answer {
	deadline := time.Now().Add(timeout)
	for {
		now := time.Now()
		b.mu.Lock()
		b.expire(now)
		if b.changed == nil {
			b.changed = make(chan struct{})
		}
		ch := b.changed
		var found *Notice
		for _, l := range [][]*Notice{b.active, b.recent} {
			if i := b.find(l, id); i >= 0 {
				found = l[i]
				break
			}
		}
		var a *Answer
		switch {
		case found == nil:
			a = &Answer{ID: id, Result: "unknown"}
		case found.State == "answered":
			a = &Answer{ID: id, Result: "button", Button: found.Answer, By: found.DismissedBy}
		case found.State != "active":
			a = &Answer{ID: id, Result: found.State, By: found.DismissedBy}
		}
		var next time.Time // the notice's own expiry wakes us too
		if found != nil && found.Expires != nil {
			next = *found.Expires
		}
		b.mu.Unlock()
		if a != nil {
			return *a
		}
		left := time.Until(deadline)
		if left <= 0 {
			return Answer{ID: id, Result: "timeout"}
		}
		if !next.IsZero() && time.Until(next) < left {
			left = max(time.Until(next), time.Millisecond)
		}
		select {
		case <-ch:
		case <-time.After(left):
		}
	}
}

// Serve answers the notice commands both daemons have: notify, notices, notice, dismiss and wait. ok is false for any
// other command (the daemon handles it, or answers "unknown cmd").
func (b *Inbox) Serve(r Request, now time.Time) (data any, err error, ok bool) {
	switch r.Cmd {
	case "notify":
		if r.Message == nil {
			return nil, errors.New("no message"), true
		}
		n, err := b.Add(*r.Message, now)
		if err != nil {
			return nil, err, true
		}
		return n, nil, true
	case "notices":
		a, rc := b.List(now)
		return map[string]any{"active": a, "recent": rc}, nil, true
	case "notice":
		n, found := b.Get(r.ID, now)
		if !found {
			return nil, errors.New("unknown id " + strconv.Quote(r.ID)), true
		}
		return n, nil, true
	case "dismiss":
		if r.ID == "" && !r.All {
			return nil, errors.New("give an id or all"), true
		}
		by := r.By
		if by == "" {
			by = "cli"
		}
		ids := b.Dismiss(r.ID, r.All, by, now)
		if ids == nil {
			if _, found := b.Get(r.ID, now); !found && !r.All {
				return nil, errors.New("unknown id " + strconv.Quote(r.ID)), true
			}
			ids = []string{} // already closed
		}
		return map[string]any{"dismissed": ids}, nil, true
	case "wait":
		t := time.Duration(r.Timeout) * time.Second
		if t <= 0 {
			t = 5 * time.Minute
		}
		return b.Wait(r.ID, min(t, 24*time.Hour)), nil, true
	}
	return nil, nil, false
}
