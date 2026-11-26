package main

import (
	"bytes"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

const claudeSettings = `{
  "model": "opus",
  "hooks": {
    "PreToolUse": [
      {
        "matcher": "Grep|Glob",
        "hooks": [
          {
            "type": "command",
            "command": "\"$HOME/.claude/hooks/other\"",
            "timeout": 5
          }
        ]
      }
    ]
  },
  "theme": "dark"
}
`

const codexConfig = "model = \"gpt\"\n\n[[hooks.SessionStart]]\nmatcher = \"startup\"\n\n[[hooks.SessionStart.hooks]]\ntype = \"command\"\ncommand = \"other\"\n"

func TestAgentsInstallHooksEveryTool(t *testing.T) {
	home := t.TempDir()
	t.Setenv("HOME", home)
	t.Setenv("PATH", t.TempDir()) // no agent on the PATH: found by their config directories
	for _, d := range []string{".claude", ".codex", ".config/opencode", ".config/devin"} {
		os.MkdirAll(filepath.Join(home, d), 0o755)
	}
	cs, cc := filepath.Join(home, ".claude/settings.json"), filepath.Join(home, ".codex/config.toml")
	os.WriteFile(cs, []byte(claudeSettings), 0o600)
	os.WriteFile(cc, []byte(codexConfig), 0o644)
	install := func(extra ...string) {
		t.Helper()
		var out bytes.Buffer
		stdout = &out
		if code := run(append([]string{"agents-install"}, extra...)); code != exitOK {
			t.Fatalf("exit %d: %s", code, out.String())
		}
	}
	install()
	s, _ := os.ReadFile(cs)
	for _, want := range []string{`"model": "opus"`, `"$HOME/.claude/hooks/other\"`, "hook claude", `"PermissionRequest"`, `"matcher": "AskUserQuestion"`} {
		if !strings.Contains(string(s), want) {
			t.Errorf("claude settings lack %q:\n%s", want, s)
		}
	}
	if strings.Index(string(s), `"model"`) > strings.Index(string(s), `"theme"`) {
		t.Error("claude settings' keys moved")
	}
	if st, _ := os.Stat(cs); st.Mode().Perm() != 0o600 {
		t.Errorf("claude settings now %v", st.Mode().Perm())
	}
	c, _ := os.ReadFile(cc)
	if !strings.Contains(string(c), "command = \"other\"") || strings.Count(string(c), "hook codex") != len(codexEvents) {
		t.Errorf("codex config:\n%s", c)
	}
	if _, err := os.Stat(filepath.Join(home, ".config/opencode/plugins/tft-notify.js")); err != nil {
		t.Error("no opencode plugin")
	}
	for _, f := range []string{".claude/skills/tft-notify/SKILL.md", ".agents/skills/tft-notify/SKILL.md"} {
		if _, err := os.Stat(filepath.Join(home, f)); err != nil {
			t.Errorf("no skill at %s", f)
		}
	}
	dv, _ := os.ReadFile(filepath.Join(home, ".config/devin/config.json"))
	if strings.Count(string(dv), "hook devin") != len(devinEvents) {
		t.Errorf("devin config:\n%s", dv)
	}
	if _, err := os.Stat(filepath.Join(home, ".config/devin/skills/tft-notify/SKILL.md")); err != nil {
		t.Error("no Devin skill")
	}
	install() // again: nothing doubles
	s2, _ := os.ReadFile(cs)
	c2, _ := os.ReadFile(cc)
	if !bytes.Equal(s, s2) || !bytes.Equal(c, c2) {
		t.Error("a second install changed the configs")
	}
	install("--remove")
	s3, _ := os.ReadFile(cs)
	c3, _ := os.ReadFile(cc)
	if string(s3) != claudeSettings {
		t.Errorf("claude settings after remove:\n%s", s3)
	}
	if string(c3) != codexConfig {
		t.Errorf("codex config after remove:\n%q", c3)
	}
}

func TestHookStates(t *testing.T) {
	for _, c := range []struct {
		e    hookEvent
		want string
	}{
		{hookEvent{Event: "UserPromptSubmit"}, "busy"},
		{hookEvent{Event: "PermissionRequest"}, "waiting"},
		{hookEvent{Event: "PreToolUse", Tool: "AskUserQuestion"}, "waiting"},
		{hookEvent{Event: "PreToolUse", Tool: "Bash"}, "busy"},
		{hookEvent{Event: "Notification", Notification: "idle_prompt"}, "idle"},
		{hookEvent{Event: "Notification", Notification: "auth_success"}, ""},
		{hookEvent{Event: "Stop"}, "idle"},
		{hookEvent{Event: "SessionEnd"}, "end"},
		{hookEvent{State: "waiting"}, "waiting"}, // opencode's plugin says it
	} {
		if got := hookState(c.e); got != c.want {
			t.Errorf("%+v: %q, want %q", c.e, got, c.want)
		}
	}
}
