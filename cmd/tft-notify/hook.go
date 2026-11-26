package main

// tft-notify hook TOOL: what a coding agent's hooks run (agents-install sets them up). It reads the hook's event as
// JSON on stdin and tells the screen what the agent does now: working, waiting for the user, idle, or gone. It is
// quick, prints nothing (some agents add a hook's output to the conversation) and never fails: a screen that is off
// must not get in an agent's way.

import (
	"encoding/json"
	"io"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"time"

	"github.com/cristiansteib/tft-smarter/internal/notify"
)

// hookEvent is what Claude Code and Codex send (the same shape), and what the opencode plugin sends: it says the
// state itself.
type hookEvent struct {
	Event        string `json:"hook_event_name"`
	Session      string `json:"session_id"`
	Cwd          string `json:"cwd"`
	Tool         string `json:"tool_name"`
	Notification string `json:"notification_type"`
	State        string `json:"state"` // opencode: busy, idle, waiting, end
}

// hookState maps an event to a state ("" when it says nothing about one).
func hookState(e hookEvent) string {
	if e.State != "" {
		return e.State
	}
	switch e.Event {
	case "SessionStart", "Stop":
		return "idle"
	case "UserPromptSubmit", "PostToolUse":
		return "busy"
	case "PermissionRequest", "Elicitation":
		return "waiting"
	case "PreToolUse":
		if e.Tool == "AskUserQuestion" { // a question for the user
			return "waiting"
		}
		return "busy"
	case "Notification":
		switch e.Notification {
		case "permission_prompt", "elicitation_dialog":
			return "waiting"
		case "idle_prompt":
			return "idle"
		}
	case "SessionEnd":
		return "end"
	}
	return ""
}

// hookKinds names each tool as the screen does (Claude Code's sessions are also read from its files: same key).
var hookKinds = map[string]string{"claude": "claude-code", "claude-code": "claude-code", "codex": "codex", "opencode": "opencode", "devin": "devin"}

func runHook(argv []string) int {
	defer func() { recover() }() // whatever happens, the agent goes on
	tool := "claude"
	if len(argv) > 0 {
		tool = argv[0]
	}
	kind := hookKinds[tool]
	if kind == "" {
		kind = tool
	}
	b, _ := io.ReadAll(io.LimitReader(os.Stdin, 1<<20))
	var e hookEvent
	if json.Unmarshal(b, &e) != nil || e.Session == "" {
		return exitOK
	}
	st := hookState(e)
	if st == "" {
		return exitOK
	}
	if e.Cwd == "" {
		e.Cwd, _ = os.Getwd()
	}
	r := &notify.AgentReport{Tool: kind, Session: e.Session, Cwd: e.Cwd, State: st, Pid: agentPid(), Event: e.Event}
	notify.CallDaemon("tft-esp", notify.Request{Cmd: "agent", Agent: r}, nil, 800*time.Millisecond)
	return exitOK
}

// agentPid is the agent that ran this hook: the parent, past the shell it may have run the command through.
func agentPid() int {
	pid := os.Getppid()
	for i := 0; i < 3 && pid > 1; i++ {
		comm, _ := os.ReadFile("/proc/" + strconv.Itoa(pid) + "/comm")
		switch strings.TrimSpace(string(comm)) {
		case "sh", "bash", "zsh", "dash", "fish", "env", "timeout":
			pid = parentOf(pid)
			continue
		}
		break
	}
	return pid
}

func parentOf(pid int) int {
	b, err := os.ReadFile(filepath.Join("/proc", strconv.Itoa(pid), "stat"))
	if err != nil {
		return 0
	}
	s := string(b)
	i := strings.LastIndexByte(s, ')') // the command may hold spaces and parentheses
	if i < 0 {
		return 0
	}
	f := strings.Fields(s[i+1:]) // state, ppid, ...
	if len(f) < 2 {
		return 0
	}
	p, _ := strconv.Atoi(f[1])
	return p
}
