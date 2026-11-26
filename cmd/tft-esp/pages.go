package main

import (
	"sort"
	"sync"
	"time"

	"github.com/cristiansteib/tft-smarter/internal/notify"
)

// storedPage is a page pushed with `tft-notify page`, as the daemon keeps it.
type storedPage struct {
	notify.Page
	added   time.Time
	expires time.Time // zero: until removed
	show    int       // bumped by a push with show: the board brings the page on screen once per bump
}

// pageStore keeps the custom pages, oldest first (the order they appear in the board's carousel).
type pageStore struct {
	mu    sync.Mutex
	pages map[string]*storedPage
	gen   uint64
}

func newPageStore() *pageStore { return &pageStore{pages: map[string]*storedPage{}} }

// put adds or replaces a page. A new page beyond MaxPages pushes out the oldest one.
func (s *pageStore) put(p notify.Page, now time.Time) (storedPage, error) {
	if err := p.Normalize(); err != nil {
		return storedPage{}, err
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	s.expire(now)
	sp := &storedPage{Page: p, added: now}
	if old, ok := s.pages[p.ID]; ok {
		sp.added, sp.show = old.added, old.show
	}
	if p.Show {
		sp.show++
	}
	if p.TTL != nil && *p.TTL > 0 {
		sp.expires = now.Add(time.Duration(*p.TTL) * time.Second)
	}
	s.pages[p.ID] = sp
	for len(s.pages) > notify.MaxPages {
		oldest := s.sorted()[0]
		delete(s.pages, oldest.ID)
	}
	s.gen++
	return *sp, nil
}

// remove takes a page (or all of them) away and returns the ids it removed.
func (s *pageStore) remove(id string, all bool) []string {
	s.mu.Lock()
	defer s.mu.Unlock()
	ids := []string{}
	for k := range s.pages {
		if all || k == id {
			delete(s.pages, k)
			ids = append(ids, k)
		}
	}
	if len(ids) > 0 {
		s.gen++
	}
	sort.Strings(ids)
	return ids
}

func (s *pageStore) expire(now time.Time) {
	for k, p := range s.pages {
		if !p.expires.IsZero() && !now.Before(p.expires) {
			delete(s.pages, k)
			s.gen++
		}
	}
}

func (s *pageStore) sorted() []*storedPage {
	out := make([]*storedPage, 0, len(s.pages))
	for _, p := range s.pages {
		out = append(out, p)
	}
	sort.Slice(out, func(i, j int) bool {
		if !out[i].added.Equal(out[j].added) {
			return out[i].added.Before(out[j].added)
		}
		return out[i].ID < out[j].ID
	})
	return out
}

// list returns the pages in carousel order, and the generation they belong to (it moves on every change).
func (s *pageStore) list(now time.Time) ([]storedPage, uint64) {
	s.mu.Lock()
	defer s.mu.Unlock()
	s.expire(now)
	out := []storedPage{}
	for _, p := range s.sorted() {
		out = append(out, *p)
	}
	return out, s.gen
}
