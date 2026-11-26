package sysstat

import (
	"encoding/json"
	"testing"
	"time"
)

func TestMergeAgentsJoinsClaudeAndHerdr(t *testing.T) {
	now := time.Now()
	claude := []Agent{{ID: "s1", Project: "fichero", State: "shell", Since: now, Pid: 42}}
	herdr := []herdrAgent{
		{AgentInfo: AgentInfo{Key: "herdr:t1", Kind: "claude-code", Name: "fichero ws", Title: "admin page", State: "busy"}, pid: 42},
		{AgentInfo: AgentInfo{Key: "herdr:t2", Kind: "codex", Name: "3d", State: "waiting"}, pid: 7},
	}
	got := mergeAgents(claude, herdr)
	if len(got) != 2 {
		t.Fatalf("got %+v", got)
	}
	if c := got[0]; c.Key != "claude:s1" || c.State != "shell" || c.Name != "fichero ws" || c.Title != "admin page" {
		t.Fatalf("the Claude session: %+v", c)
	}
	if h := got[1]; h.Key != "herdr:t2" || h.Kind != "codex" || h.State != "waiting" {
		t.Fatalf("the codex one: %+v", h)
	}
}

func TestHerdrStatusInBothShapes(t *testing.T) {
	for raw, want := range map[string]string{`"working"`: "working", `{"app":"codex","state":"blocked"}`: "blocked", `null`: ""} {
		if got := (herdrTerm{Status: json.RawMessage(raw)}).state(); got != want {
			t.Errorf("%s: %q, want %q", raw, got, want)
		}
	}
	if herdrTitle("Diseña organizador | portaUsb") != "Diseña organizador" {
		t.Error("title")
	}
}
