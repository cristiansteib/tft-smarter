package notify

import (
	"errors"
	"fmt"
	"slices"
	"strings"
)

// A Page is a small dashboard any script can push to the ESP32 screen (tft-notify page): it joins the screens the
// user swipes through, and stays until it is removed or its TTL runs out. tft-monitor (the Mega) has no pages.
type Page struct {
	ID      string   `json:"id"`              // required: pushing the same id again updates the page in place
	Title   string   `json:"title"`           // shown in the page's header
	Icon    string   `json:"icon,omitempty"`  // one of Icons
	Color   string   `json:"color,omitempty"` // accent, as for a notice
	Widgets []Widget `json:"widgets"`
	TTL     *int     `json:"ttl,omitempty"`  // seconds; 0 or omitted = until removed
	Show    bool     `json:"show,omitempty"` // bring it on screen now (otherwise it waits in the carousel)
}

// A Widget is one block of a page, laid out top to bottom, two per row where they fit.
//
//	gauge  a ring: value of max (default 100), with label and unit
//	bar    a horizontal bar: value of max
//	big    a large number: value (or text) with label and unit
//	text   a paragraph: text
//	kv     label/value rows: rows
//	spark  a sparkline: values, with label and the last value
type Widget struct {
	Type   string    `json:"type"`
	Label  string    `json:"label,omitempty"`
	Value  *float64  `json:"value,omitempty"`
	Max    float64   `json:"max,omitempty"`
	Unit   string    `json:"unit,omitempty"`
	Text   string    `json:"text,omitempty"`
	Color  string    `json:"color,omitempty"`
	Values []float64 `json:"values,omitempty"`
	Rows   Fields    `json:"rows,omitempty"`
}

// WidgetTypes are the widget kinds a page can hold.
var WidgetTypes = []string{"gauge", "bar", "big", "text", "kv", "spark"}

// Limits of a page.
const (
	MaxWidgets = 8
	MaxPages   = 6
)

// Normalize validates a page and fills defaults.
func (p *Page) Normalize() error {
	p.ID, p.Title = cut(strings.TrimSpace(p.ID), 64), cut(strings.TrimSpace(p.Title), 40)
	if p.ID == "" {
		return errors.New("page: id is required")
	}
	if p.Title == "" {
		p.Title = p.ID
	}
	if p.Icon != "" && !slices.Contains(Icons, p.Icon) {
		return fmt.Errorf("page: unknown icon %q", p.Icon)
	}
	if p.Color != "" {
		c, err := ParseColor(p.Color)
		if err != nil {
			return err
		}
		p.Color = c
	}
	if len(p.Widgets) == 0 {
		return errors.New("page: no widgets")
	}
	if len(p.Widgets) > MaxWidgets {
		p.Widgets = p.Widgets[:MaxWidgets]
	}
	for i := range p.Widgets {
		w := &p.Widgets[i]
		w.Type = strings.ToLower(w.Type)
		if !slices.Contains(WidgetTypes, w.Type) {
			return fmt.Errorf("page: widget %d: unknown type %q (use %s)", i+1, w.Type, strings.Join(WidgetTypes, ", "))
		}
		if w.Color != "" {
			c, err := ParseColor(w.Color)
			if err != nil {
				return err
			}
			w.Color = c
		}
		w.Label, w.Unit, w.Text = cut(w.Label, 24), cut(w.Unit, 8), cut(w.Text, 300)
		if len(w.Values) > MaxChart {
			w.Values = w.Values[len(w.Values)-MaxChart:]
		}
		if len(w.Rows) > MaxFields {
			w.Rows = w.Rows[:MaxFields]
		}
		if (w.Type == "gauge" || w.Type == "bar") && w.Max <= 0 {
			w.Max = 100
		}
	}
	if p.TTL != nil && *p.TTL < 0 {
		return errors.New("page: ttl must be >= 0")
	}
	return nil
}
