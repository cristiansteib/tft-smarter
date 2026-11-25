package main

import (
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"os"
	"strconv"
	"strings"
	"time"

	"github.com/cristiansteib/tft-smarter/internal/notify"
)

// Pages are the ESP32's (tft-esp): a small dashboard any script can keep on the screen.

var pageFlags = []opt{
	{Name: "title", Short: "T", Type: "string", Arg: "TEXT", Help: "the page's title (default: its id)"},
	{Name: "icon", Short: "i", Type: "string", Enum: notify.Icons, Arg: "ICON", Help: "an icon in the header"},
	{Name: "color", Short: "c", Type: "string", Arg: "COLOR", Help: "accent colour: #RRGGBB, #RGB or a name"},
	{Name: "gauge", Type: "string", Repeat: true, Arg: "LABEL=VALUE[/MAX][ UNIT]", Help: "a ring gauge, e.g. 'Coverage=81.5 %' or 'Queue=12/50'"},
	{Name: "bar", Type: "string", Repeat: true, Arg: "LABEL=VALUE[/MAX][ UNIT]", Help: "a horizontal bar"},
	{Name: "big", Type: "string", Repeat: true, Arg: "LABEL=VALUE[ UNIT]", Help: "a large number (or short text), e.g. 'Deploys today=14'"},
	{Name: "spark", Type: "string", Repeat: true, Arg: "LABEL=N,N,...[ UNIT]", Help: "a sparkline, oldest first (at most 60)"},
	{Name: "kv", Type: "string", Repeat: true, Arg: "KEY=VALUE", Help: "a label/value row (rows next to each other form one block, up to 6)"},
	{Name: "text", Type: "string", Repeat: true, Arg: "TEXT", Help: "a paragraph"},
	{Name: "ttl", Short: "t", Type: "duration", Arg: "DUR", Help: "remove it after this long (default: stays until unpage)"},
	{Name: "show", Short: "s", Type: "bool", Help: "bring it on screen now (otherwise it waits in the carousel)"},
	{Name: "message", Short: "m", Type: "json", Arg: "JSON", Help: "the whole page as JSON ('-' reads stdin): {id, title, icon, color, ttl, widgets: [{type, label, value, max, unit, text, color, values, rows}]}"},
	jsonOpt,
}

// numbers parses "1,2.5,3" (spaces allowed).
func numbers(s string) ([]float64, error) {
	var out []float64
	for _, f := range strings.FieldsFunc(s, func(r rune) bool { return r == ',' || r == ' ' }) {
		v, err := strconv.ParseFloat(f, 64)
		if err != nil {
			return nil, fmt.Errorf("%q is not a number", f)
		}
		out = append(out, v)
	}
	if len(out) == 0 {
		return nil, errors.New("no numbers")
	}
	return out, nil
}

// widget turns one widget flag into a widget: "LABEL=VALUE[/MAX][ UNIT]".
func widget(kind, spec string) (notify.Widget, error) {
	w := notify.Widget{Type: kind}
	if kind == "text" {
		w.Text = spec
		return w, nil
	}
	label, rest, ok := strings.Cut(spec, "=")
	if !ok {
		return w, fmt.Errorf("--%s wants LABEL=VALUE, not %q", kind, spec)
	}
	w.Label, rest = strings.TrimSpace(label), strings.TrimSpace(rest)
	val, unit, _ := strings.Cut(rest, " ")
	w.Unit = strings.TrimSpace(unit)
	switch kind {
	case "spark":
		v, err := numbers(val)
		if err != nil {
			return w, fmt.Errorf("--spark %s: %v", w.Label, err)
		}
		w.Values = v
	case "big":
		if v, err := strconv.ParseFloat(val, 64); err == nil {
			w.Value = &v
		} else {
			w.Text, w.Unit = rest, "" // not a number: show it as it is
		}
	default: // gauge, bar
		num, mx, hasMax := strings.Cut(val, "/")
		v, err := strconv.ParseFloat(num, 64)
		if err != nil {
			return w, fmt.Errorf("--%s %s: %q is not a number", kind, w.Label, num)
		}
		w.Value = &v
		if hasMax {
			if w.Max, err = strconv.ParseFloat(mx, 64); err != nil || w.Max <= 0 {
				return w, fmt.Errorf("--%s %s: bad max %q", kind, w.Label, mx)
			}
		}
	}
	return w, nil
}

func buildPage(a *args) (notify.Page, error) {
	var p notify.Page
	if j := a.str("message"); j != "" {
		b := []byte(j)
		if j == "-" {
			var err error
			if b, err = io.ReadAll(os.Stdin); err != nil {
				return p, err
			}
		}
		if err := json.Unmarshal(b, &p); err != nil {
			return p, usageErr{"--message: " + err.Error()}
		}
	}
	if len(a.pos) > 0 {
		p.ID = a.pos[0]
	}
	if a.has("title") {
		p.Title = a.str("title")
	}
	if a.has("icon") {
		p.Icon = a.str("icon")
	}
	if a.has("color") {
		p.Color = a.str("color")
	}
	if a.has("ttl") {
		d, _ := parseDur(a.str("ttl"))
		s := int((d + time.Second - 1) / time.Second)
		p.TTL = &s
	}
	p.Show = p.Show || a.flag("show")
	for _, f := range a.order {
		switch f[0] {
		case "kv": // consecutive rows share one block
			k, v, ok := strings.Cut(f[1], "=")
			if !ok {
				return p, usageErr{fmt.Sprintf("--kv wants KEY=VALUE, not %q", f[1])}
			}
			row := notify.Field{Label: strings.TrimSpace(k), Value: strings.TrimSpace(v)}
			if n := len(p.Widgets); n > 0 && p.Widgets[n-1].Type == "kv" && len(p.Widgets[n-1].Rows) < notify.MaxFields {
				p.Widgets[n-1].Rows = append(p.Widgets[n-1].Rows, row)
			} else {
				p.Widgets = append(p.Widgets, notify.Widget{Type: "kv", Rows: notify.Fields{row}})
			}
		case "gauge", "bar", "big", "spark", "text":
			w, err := widget(f[0], f[1])
			if err != nil {
				return p, usageErr{err.Error()}
			}
			p.Widgets = append(p.Widgets, w)
		}
	}
	if err := p.Normalize(); err != nil {
		return p, usageErr{err.Error()}
	}
	return p, nil
}

func cmdPage(a *args) error {
	p, err := buildPage(a)
	if err != nil {
		return err
	}
	var got notify.Page
	if err := notify.Call(notify.Request{Cmd: "page", Screen: &p}, &got); err != nil {
		return daemonErr(err)
	}
	emit(a, map[string]any{"id": p.ID, "widgets": len(p.Widgets)}, p.ID)
	return nil
}

func cmdUnpage(a *args) error {
	if !a.flag("all") && len(a.pos) == 0 {
		return usageErr{"give page ids or --all"}
	}
	removed := []string{}
	ids := a.pos
	if a.flag("all") {
		ids = []string{""}
	}
	for _, id := range ids {
		var r struct {
			Removed []string `json:"removed"`
		}
		if err := notify.Call(notify.Request{Cmd: "unpage", ID: id, All: a.flag("all")}, &r); err != nil {
			return daemonErr(err)
		}
		removed = append(removed, r.Removed...)
	}
	emit(a, map[string]any{"removed": removed}, strings.Join(removed, "\n"))
	return nil
}

func cmdPages(a *args) error {
	var ps []notify.Page
	if err := notify.Call(notify.Request{Cmd: "pages"}, &ps); err != nil {
		return daemonErr(err)
	}
	var lines []string
	for _, p := range ps {
		lines = append(lines, fmt.Sprintf("%-16s %-24s %d widgets", p.ID, p.Title, len(p.Widgets)))
	}
	emit(a, map[string]any{"pages": ps}, strings.Join(lines, "\n"))
	return nil
}
