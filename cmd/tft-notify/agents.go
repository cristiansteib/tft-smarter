package main

// agents-install: teach every coding agent on this account about the screen. For each agent tool installed (Claude
// Code, Codex, opencode), the skill where it reads skills, and hooks that run `tft-notify hook TOOL`, so the screen
// knows what each agent is doing (working, waiting for the user, idle) without the agent having to say it. Each
// tool's config keeps everything else it has: tft-notify's entries are found again by their command, and replaced.

import (
	"bytes"
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"strings"
)

// agentTool is a coding agent tool tft-notify knows how to hook.
type agentTool struct {
	Name  string // as `tft-notify hook` takes it
	Bin   string // its command
	Conf  string // its config directory, under home
	hooks func(home, cmd string, remove bool) (string, error)
}

var agentTools = []agentTool{
	{"claude", "claude", ".claude", claudeHooks},
	{"codex", "codex", ".codex", codexHooks},
	{"opencode", "opencode", ".config/opencode", opencodeHooks},
	{"devin", "devin", ".config/devin", devinHooks},
}

// installed: its command is on the PATH, or its config directory exists (installed some other way).
func (t agentTool) installed(home string) bool {
	if _, err := exec.LookPath(t.Bin); err == nil {
		return true
	}
	st, err := os.Stat(filepath.Join(home, t.Conf))
	return err == nil && st.IsDir()
}

// hookCmd is how the hooks run tft-notify: mise's "latest" link when this binary is a mise install (it survives
// upgrades), else this binary's own path.
func hookCmd() string {
	exe, err := os.Executable()
	if err != nil {
		return "tft-notify"
	}
	exe, _ = filepath.EvalSymlinks(exe)
	dir := filepath.Dir(exe)
	latest := filepath.Join(filepath.Dir(dir), "latest", filepath.Base(exe))
	if l, err := filepath.EvalSymlinks(latest); err == nil && l == exe {
		return latest
	}
	return exe
}

func shellQuote(s string) string {
	if regexp.MustCompile(`^[A-Za-z0-9_@%+=:,./-]+$`).MatchString(s) {
		return s
	}
	return "'" + strings.ReplaceAll(s, "'", `'\''`) + "'"
}

func cmdAgentsInstall(a *args) error {
	if a.flag("print") {
		fmt.Fprint(stdout, skill)
		return nil
	}
	home, err := os.UserHomeDir()
	if err != nil {
		return err
	}
	remove, refresh := a.flag("remove"), a.flag("refresh")
	var tools []agentTool
	for _, t := range agentTools {
		if t.installed(home) {
			tools = append(tools, t)
		}
	}
	// the skill: Claude Code's own directory, and the shared ~/.agents/skills (Codex and opencode read it)
	dirs := a.vals["dir"]
	if len(dirs) == 0 {
		for _, t := range tools {
			if t.Name == "claude" {
				dirs = append(dirs, filepath.Join(home, ".claude", "skills"))
			}
		}
		shared := false
		if st, err := os.Stat(filepath.Join(home, ".agents")); err == nil && st.IsDir() {
			shared = true
		}
		for _, t := range tools {
			shared = shared || t.Name == "codex" || t.Name == "opencode"
		}
		if shared {
			dirs = append(dirs, filepath.Join(home, ".agents", "skills"))
		}
		for _, t := range tools {
			if t.Name == "devin" { // Devin reads its own directory
				dirs = append(dirs, filepath.Join(home, ".config", "devin", "skills"))
			}
		}
	}
	var skills []string
	for _, d := range dirs {
		dir := filepath.Join(d, skillName)
		f := filepath.Join(dir, "SKILL.md")
		if _, err := os.Stat(f); err != nil && refresh {
			continue
		}
		if remove {
			if err := os.Remove(f); err != nil && !errors.Is(err, os.ErrNotExist) {
				return err
			}
			os.Remove(dir) // only if empty
			skills = append(skills, f)
			continue
		}
		if err := os.MkdirAll(dir, 0o755); err != nil {
			return err
		}
		if err := os.WriteFile(f, []byte(skill), 0o644); err != nil {
			return err
		}
		skills = append(skills, f)
	}
	// the hooks (not with --dir: that is only about where the skill goes)
	hooks := map[string]string{}
	var lines []string
	if len(a.vals["dir"]) == 0 && !a.flag("no-hooks") {
		cmd := shellQuote(hookCmd())
		for _, t := range tools {
			if refresh && !hasOurHooks(home, t) {
				continue
			}
			f, err := t.hooks(home, cmd, remove)
			if err != nil {
				lines = append(lines, fmt.Sprintf("%s hooks: %v", t.Name, err))
				continue
			}
			hooks[t.Name] = f
			lines = append(lines, fmt.Sprintf("%s hooks: %s", t.Name, f))
		}
	}
	verb := "installed"
	if remove {
		verb = "removed"
	}
	names := []string{}
	for _, t := range tools {
		names = append(names, t.Name)
	}
	text := fmt.Sprintf("agents found: %s\nskill %s:\n  %s", strings.Join(names, ", "), verb, strings.Join(skills, "\n  "))
	if len(lines) > 0 {
		text += "\n" + strings.Join(lines, "\n")
	}
	emit(a, map[string]any{"agents": names, verb: skills, "hooks": hooks}, text)
	return nil
}

// hasOurHooks: tft-notify's hooks are in this tool's config already (refresh rewrites only those).
func hasOurHooks(home string, t agentTool) bool {
	for _, f := range []string{".claude/settings.json", ".codex/config.toml", ".config/opencode/plugins/tft-notify.js", ".config/devin/config.json"} {
		if !strings.HasPrefix(f, t.Conf+"/") {
			continue
		}
		b, err := os.ReadFile(filepath.Join(home, f))
		return err == nil && bytes.Contains(b, []byte("tft-notify"))
	}
	return false
}

// ---- Claude Code: ~/.claude/settings.json "hooks" ----

// claudeEvents: the events that change what the screen shows, with the matcher each needs.
var claudeEvents = []struct{ event, matcher string }{
	{"SessionStart", ""}, {"UserPromptSubmit", ""}, {"PermissionRequest", ""}, {"PreToolUse", "AskUserQuestion"},
	{"PostToolUse", ""}, {"Elicitation", ""}, {"Notification", "permission_prompt|idle_prompt|elicitation_dialog"},
	{"Stop", ""}, {"SessionEnd", ""},
}

func claudeHooks(home, cmd string, remove bool) (string, error) {
	return jsonHooks(filepath.Join(home, ".claude", "settings.json"), claudeEvents, cmd+" hook claude", remove)
}

// Devin: Claude-style hooks in ~/.config/devin/config.json, with fewer events.
var devinEvents = []struct{ event, matcher string }{
	{"SessionStart", ""}, {"UserPromptSubmit", ""}, {"PermissionRequest", ""}, {"PostToolUse", ""}, {"Stop", ""}, {"SessionEnd", ""},
}

func devinHooks(home, cmd string, remove bool) (string, error) {
	return jsonHooks(filepath.Join(home, ".config", "devin", "config.json"), devinEvents, cmd+" hook devin", remove)
}

// jsonHooks puts the hook command on events in a Claude-style settings file ("hooks": {EVENT: [{matcher, hooks}]}).
func jsonHooks(f string, events []struct{ event, matcher string }, command string, remove bool) (string, error) {
	b, err := os.ReadFile(f)
	if errors.Is(err, os.ErrNotExist) {
		b, err = []byte("{}"), nil
	}
	if err != nil {
		return "", err
	}
	top, err := parseObject(b)
	if err != nil {
		return "", fmt.Errorf("%s: %v", f, err)
	}
	var hooks orderedObj
	if raw, ok := top.get("hooks"); ok {
		if hooks, err = parseObject(raw); err != nil {
			return "", fmt.Errorf("%s hooks: %v", f, err)
		}
	}
	// take ours out: a group with none of ours stays as it is, byte for byte; one with only ours goes; a mixed one
	// keeps the rest
	for i := range hooks {
		var groups []json.RawMessage
		if json.Unmarshal(hooks[i].v, &groups) != nil {
			continue
		}
		var keep []json.RawMessage
		changed := false
		for _, raw := range groups {
			var g map[string]any
			if json.Unmarshal(raw, &g) != nil {
				keep = append(keep, raw)
				continue
			}
			hs, _ := g["hooks"].([]any)
			var rest []any
			for _, h := range hs {
				if m, ok := h.(map[string]any); ok && isOurs(fmt.Sprint(m["command"])) {
					continue
				}
				rest = append(rest, h)
			}
			switch {
			case len(rest) == len(hs):
				keep = append(keep, raw)
			case len(rest) == 0:
				changed = true
			default:
				g["hooks"] = rest
				b, _ := json.Marshal(g)
				keep = append(keep, b)
				changed = true
			}
		}
		if changed {
			hooks[i].v = joinRaw(keep)
		}
	}
	if !remove {
		for _, e := range events {
			var groups []json.RawMessage
			if raw, ok := hooks.get(e.event); ok {
				json.Unmarshal(raw, &groups)
			}
			g := map[string]any{"hooks": []any{map[string]any{"type": "command", "command": command, "timeout": 5}}}
			if e.matcher != "" {
				g["matcher"] = e.matcher
			}
			b, _ := json.Marshal(g)
			hooks.set(e.event, joinRaw(append(groups, b)))
		}
	}
	// events left with no groups go
	var kept orderedObj
	for _, kv := range hooks {
		if !bytes.Equal(bytes.TrimSpace(kv.v), []byte("[]")) && !bytes.Equal(bytes.TrimSpace(kv.v), []byte("null")) {
			kept = append(kept, kv)
		}
	}
	if len(kept) == 0 {
		top.del("hooks")
	} else {
		top.set("hooks", kept.marshal())
	}
	return f, writeKeepingMode(f, top.indent())
}

func joinRaw(items []json.RawMessage) json.RawMessage {
	if len(items) == 0 {
		return json.RawMessage("[]")
	}
	parts := make([][]byte, len(items))
	for i, it := range items {
		parts[i] = it
	}
	return append(append([]byte("["), bytes.Join(parts, []byte(","))...), ']')
}

func isOurs(command string) bool {
	return strings.Contains(command, "tft-notify") && strings.Contains(command, " hook ")
}

// ---- Codex: a marked block of [[hooks.EVENT]] tables in ~/.codex/config.toml ----

const (
	codexBegin = "# >>> tft-notify hooks >>>"
	codexEnd   = "# <<< tft-notify hooks <<<"
)

var codexEvents = []string{"SessionStart", "UserPromptSubmit", "PermissionRequest", "PostToolUse", "Stop"}

func codexHooks(home, cmd string, remove bool) (string, error) {
	f := filepath.Join(home, ".codex", "config.toml")
	b, err := os.ReadFile(f)
	if err != nil && !errors.Is(err, os.ErrNotExist) {
		return "", err
	}
	s := string(b)
	if i := strings.Index(s, codexBegin); i >= 0 {
		if j := strings.Index(s[i:], codexEnd); j >= 0 {
			s = strings.TrimRight(s[:i], "\n") + "\n" + strings.TrimLeft(s[i+j+len(codexEnd):], "\n")
		}
	}
	if !remove {
		var blk strings.Builder
		blk.WriteString(codexBegin + "\n# the ESP32 screen shows what each agent does (tft-notify agents-install; --remove takes this out)\n")
		for _, e := range codexEvents {
			fmt.Fprintf(&blk, "[[hooks.%s]]\nmatcher = \"*\"\n\n[[hooks.%s.hooks]]\ntype = \"command\"\ncommand = %q\ntimeout = 5\n\n",
				e, e, cmd+" hook codex")
		}
		blk.WriteString(codexEnd + "\n")
		s = strings.TrimRight(s, "\n") + "\n\n" + blk.String()
	}
	if err := os.MkdirAll(filepath.Dir(f), 0o755); err != nil {
		return "", err
	}
	return f, writeKeepingMode(f, []byte(s))
}

// ---- opencode: a plugin in ~/.config/opencode/plugins (opencode loads every file there) ----

const opencodePlugin = `// tft-notify: generated by "tft-notify agents-install" (rewritten on each install; --remove deletes it).
// Tells the ESP32 screen what each opencode session does: working, waiting for you, idle.
import { spawn } from 'node:child_process';

const CMD = %s;

function report(sessionID, state, directory) {
  if (!sessionID) return;
  try {
    const p = spawn(CMD, ['hook', 'opencode'], { stdio: ['pipe', 'ignore', 'ignore'] });
    p.on('error', () => {});
    p.stdin.end(JSON.stringify({ session_id: sessionID, state, cwd: directory }));
  } catch {}
}

export const TftNotify = async ({ directory }) => ({
  event: async ({ event }) => {
    const p = event?.properties ?? {};
    const id = p.sessionID ?? p.info?.id;
    switch (event?.type) {
      case 'session.created': return report(id, 'idle', directory);
      case 'session.status': return report(id, p.status?.type === 'idle' ? 'idle' : 'busy', directory);
      case 'session.idle': return report(id, 'idle', directory);
      case 'permission.asked': case 'question.asked': return report(id, 'waiting', directory);
      case 'permission.replied': return report(id, 'busy', directory);
      case 'session.deleted': return report(id, 'end', directory);
    }
  },
});
`

func opencodeHooks(home, cmd string, remove bool) (string, error) {
	f := filepath.Join(home, ".config", "opencode", "plugins", "tft-notify.js")
	if remove {
		if err := os.Remove(f); err != nil && !errors.Is(err, os.ErrNotExist) {
			return "", err
		}
		return f, nil
	}
	exe := strings.Trim(cmd, "'")
	q, _ := json.Marshal(exe)
	if err := os.MkdirAll(filepath.Dir(f), 0o755); err != nil {
		return "", err
	}
	return f, os.WriteFile(f, []byte(fmt.Sprintf(opencodePlugin, q)), 0o644)
}

// writeKeepingMode replaces a file through a temporary one, keeping its permissions (settings may be private).
func writeKeepingMode(f string, b []byte) error {
	mode := os.FileMode(0o644)
	if st, err := os.Stat(f); err == nil {
		if bytes.Equal(mustRead(f), b) {
			return nil
		}
		mode = st.Mode().Perm()
	}
	tmp := f + ".tft-notify.tmp"
	if err := os.WriteFile(tmp, b, mode); err != nil {
		return err
	}
	return os.Rename(tmp, f)
}

func mustRead(f string) []byte { b, _ := os.ReadFile(f); return b }

// ---- a JSON object that keeps its keys in order (settings files are read by people too) ----

type kv struct {
	k string
	v json.RawMessage
}
type orderedObj []kv

func parseObject(b []byte) (orderedObj, error) {
	d := json.NewDecoder(bytes.NewReader(b))
	t, err := d.Token()
	if err != nil {
		return nil, err
	}
	if t != json.Delim('{') {
		return nil, errors.New("not a JSON object")
	}
	var o orderedObj
	for d.More() {
		t, err := d.Token()
		if err != nil {
			return nil, err
		}
		var v json.RawMessage
		if err := d.Decode(&v); err != nil {
			return nil, err
		}
		o = append(o, kv{t.(string), v})
	}
	return o, nil
}

func (o orderedObj) get(k string) (json.RawMessage, bool) {
	for _, x := range o {
		if x.k == k {
			return x.v, true
		}
	}
	return nil, false
}

func (o *orderedObj) set(k string, v json.RawMessage) {
	for i := range *o {
		if (*o)[i].k == k {
			(*o)[i].v = v
			return
		}
	}
	*o = append(*o, kv{k, v})
}

func (o *orderedObj) del(k string) {
	for i := range *o {
		if (*o)[i].k == k {
			*o = append((*o)[:i], (*o)[i+1:]...)
			return
		}
	}
}

func (o orderedObj) marshal() json.RawMessage {
	var b bytes.Buffer
	b.WriteByte('{')
	for i, x := range o {
		if i > 0 {
			b.WriteByte(',')
		}
		k, _ := json.Marshal(x.k)
		b.Write(k)
		b.WriteByte(':')
		b.Write(x.v)
	}
	b.WriteByte('}')
	return b.Bytes()
}

func (o orderedObj) indent() []byte {
	var out bytes.Buffer
	json.Indent(&out, o.marshal(), "", "  ")
	out.WriteByte('\n')
	return out.Bytes()
}
