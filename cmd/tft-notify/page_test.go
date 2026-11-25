package main

import (
	"testing"
)

func TestBuildPage(t *testing.T) {
	a, err := parse([]string{"page", "ci", "--title", "CI", "--gauge", "Coverage=81.5 %", "--kv", "branch=main", "--kv", "sha=abc",
		"--big", "Deploys=14", "--big", "State=green and calm", "--bar", "Queue=12/50 jobs", "--spark", "Build s=50,48,61", "--text", "all good", "--show"})
	if err != nil {
		t.Fatal(err)
	}
	p, err := buildPage(a)
	if err != nil {
		t.Fatal(err)
	}
	types := ""
	for _, w := range p.Widgets {
		types += w.Type + " "
	}
	if types != "gauge kv big big bar spark text " {
		t.Fatalf("widgets in the order given, kv rows together: %s", types)
	}
	g, kv, txt, bar, sp := p.Widgets[0], p.Widgets[1], p.Widgets[3], p.Widgets[4], p.Widgets[5]
	if *g.Value != 81.5 || g.Unit != "%" || g.Max != 100 || len(kv.Rows) != 2 || txt.Text != "green and calm" || txt.Value != nil {
		t.Fatalf("parsed: %+v %+v %+v", g, kv, txt)
	}
	if *bar.Value != 12 || bar.Max != 50 || bar.Unit != "jobs" || len(sp.Values) != 3 || sp.Unit != "s" && sp.Label != "Build s" {
		t.Fatalf("bar %+v spark %+v", bar, sp)
	}
	if !p.Show || p.Title != "CI" {
		t.Fatalf("page: %+v", p)
	}
	for _, bad := range [][]string{{"page"}, {"page", "x"}, {"page", "x", "--gauge", "nope"}, {"page", "x", "--spark", "a=1,b"}} {
		a, _ := parse(bad)
		if _, err := buildPage(a); err == nil {
			t.Errorf("must fail: %v", bad)
		}
	}
}

func TestSendExtras(t *testing.T) {
	a, err := parse([]string{"Deploy?", "-l", "action", "-i", "rocket", "--chart", "1,2,3", "-B", "Yes", "-B", "No"})
	if err != nil {
		t.Fatal(err)
	}
	if a.str("icon") != "rocket" || len(a.vals["button"]) != 2 {
		t.Fatalf("%+v", a.vals)
	}
	if _, err := parse([]string{"x", "--icon", "unicorn"}); err == nil {
		t.Fatal("an unknown icon is a usage error")
	}
}
