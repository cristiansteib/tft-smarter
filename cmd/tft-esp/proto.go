package main

import (
	"encoding/json"
	"math"
	"strconv"
	"strings"
	"time"
	"unicode/utf8"

	"github.com/cristiansteib/tft-smarter/internal/notify"
)

// The objects sent to the board, one per line (firmware/esp32/PROTOCOL.md). Keys are short: the board parses every
// line, ten times a second.

// f1 is a number sent with one decimal: enough for the screen, and it keeps the lines short.
type f1 float64

func (f f1) MarshalJSON() ([]byte, error) {
	v := float64(f)
	if math.IsNaN(v) || math.IsInf(v, 0) {
		v = 0
	}
	return strconv.AppendFloat(nil, math.Round(v*10)/10, 'f', -1, 64), nil
}

type metricsMsg struct {
	T     string `json:"t"` // "m"
	CPU   f1     `json:"cpu"`
	Cores []int  `json:"cores"`
	RAM   f1     `json:"ram"`
	Swap  int    `json:"swap"`
	CT    int    `json:"ct"`
	GPU   int    `json:"gpu"`
	GT    int    `json:"gt"`
	VRAM  int    `json:"vram"`
	GW    int    `json:"gw"`
	GL    int    `json:"gl"`
	Dn    int64  `json:"dn"` // bit/s
	Up    int64  `json:"up"`
	Load  [3]f1  `json:"load"`
	Time  string `json:"time"`
	Upt   uint64 `json:"upt"`
	DR    int64  `json:"dr"` // disk read, byte/s
	DW    int64  `json:"dw"` // disk write, byte/s
	DB    int    `json:"db"` // how busy the busiest disk is, %
}

type dockerMsg struct {
	Up      int      `json:"up"`
	Total   int      `json:"total"`
	Bad     int      `json:"bad"`
	Top     [][2]any `json:"top"`     // [container, MB], the biggest first
	BadList []string `json:"badList"` // the unhealthy / restarting / exited ones
}

type claudeMsg struct {
	Ctx   int `json:"ctx"`
	S5h   int `json:"s5h"`
	Wk    int `json:"wk"`
	Reset int `json:"reset"` // minutes until the 5-hour window resets
	Busy  int `json:"busy"`
	// the strip under the rings
	Tok   int    `json:"tok,omitempty"`   // tokens in the context, thousands
	Win   int    `json:"win,omitempty"`   // the context window, thousands
	Model string `json:"model,omitempty"` // as short as it reads
	End   string `json:"end,omitempty"`   // when the 5-hour window ends, local "15:04" ("" = none open)
	WkAt  string `json:"wkat,omitempty"`  // when the week resets, local "Mon 15:04"
	Proj  int    `json:"proj"`            // the week's use projected to its end, % (-1: unknown)
	Plan  int    `json:"plan"`            // points ahead (+) or behind (-) an even spread over the week
	Age   int    `json:"age"`             // minutes since the usage numbers were fetched (-1: unknown)
	RS    int    `json:"rs"`              // seconds until the 5-hour window ends (-1: none open): the board counts down from it
	WS    int    `json:"ws"`              // seconds until the week resets (-1: unknown)
}

type slowMsg struct {
	T      string     `json:"t"` // "s"
	Docker *dockerMsg `json:"docker,omitempty"`
	Claude *claudeMsg `json:"claude,omitempty"`
	Top    [][2]any   `json:"top"`   // [name, % of one core]
	Mem    [][2]any   `json:"mem"`   // [name, MB]
	Disks  [][2]any   `json:"disks"` // [name, %]
	Lat    int        `json:"lat"`
	Date   string     `json:"date"` // "Thu 26 Nov 2026"
	Agents []agentMsg `json:"agents"`
	User   string     `json:"user,omitempty"` // who sits at the machine (several accounts may be logged in)
	Zones  []zoneMsg  `json:"zones"`          // the Clock screen's world page
	AI     *aiMsg     `json:"ai,omitempty"`   // the local AI (Ollama), when a server answers
	IO     *ioMsg     `json:"io,omitempty"`   // the Insight screen
}

// aiMsg is the Local AI screen: the Ollama servers, the models loaded, and what runs.
type aiMsg struct {
	Srv   []aiSrvMsg `json:"srv"`
	Run   []aiRunMsg `json:"run"`
	Ph    int        `json:"ph"`    // aiIdle, aiPrompt, aiGen, aiLoad
	TPS   f1         `json:"tps"`   // writing, tokens/s
	PPS   f1         `json:"pps"`   // reading the prompt, tokens/s
	Prog  int        `json:"prog"`  // how far into the prompt, %
	Gen   int        `json:"gen"`   // tokens written so far
	Last  f1         `json:"last"`  // the last answer: tokens/s
	LastN int        `json:"lastn"` // and its tokens
	Req   int        `json:"req"`   // requests in the last ten minutes
	CPU   int        `json:"cpu"`   // the runners' CPU, % of one core
	VU    int        `json:"vu"`    // the GPU's memory in use, MB
	VT    int        `json:"vt"`    // and all of it
}

type aiSrvMsg struct {
	V  string `json:"v"`  // version
	At string `json:"at"` // "host :11434", or the container's name
	N  int    `json:"n"`  // models installed
	GB f1     `json:"gb"` // their size
}

type aiRunMsg struct {
	N   string `json:"n"`
	P   string `json:"p,omitempty"` // parameters: 26.1B
	Q   string `json:"q,omitempty"` // quantization: Q4_K_M
	GB  f1     `json:"gb"`          // its size in memory
	VGB f1     `json:"vgb"`         // the part on the GPU
	Ctx int    `json:"ctx"`
	Exp int    `json:"exp"` // seconds until it unloads (-1: never)
	S   int    `json:"s"`   // its server
}

const (
	aiIdle = iota
	aiPrompt
	aiGen
	aiLoad
)

// agentMsg is one live Claude Code session: the board draws a little Claude for each.
type agentMsg struct {
	ID   string `json:"id"`            // the start of the session id: what the board picks its colour from
	Name string `json:"n"`             // the project
	Busy bool   `json:"b"`             // working (busy or shell)
	St   int    `json:"st"`            // agentIdle, agentBusy, agentShell, agentWaiting
	For  int    `json:"for"`           // seconds in that state
	Kind string `json:"k,omitempty"`   // claude-code, codex, opencode, devin...
	Ti   string `json:"ti,omitempty"`  // what it is doing (its terminal's title)
	Tok  int    `json:"tok,omitempty"` // the tokens in its context, thousands
	Sub  int    `json:"sub,omitempty"` // subagents it has running
	Win  int    `json:"win,omitempty"` // its model's window, thousands (0: unknown, -1: still being read)
}

const (
	agentIdle    = iota // its turn ended: the user's move
	agentBusy           // a turn runs
	agentShell          // a background command it started still runs
	agentWaiting        // it asks the user something: a permission prompt or a question
)

// noteMsg is a notice as the board needs it: the accent resolved, the time left instead of a date.
type noteMsg struct {
	ID     string      `json:"id"`
	Lvl    string      `json:"lvl"`
	Title  string      `json:"title"`
	Body   string      `json:"body,omitempty"`
	Src    string      `json:"src,omitempty"`
	Act    string      `json:"act,omitempty"`
	Prog   *int        `json:"prog,omitempty"`
	Fields [][2]string `json:"fields,omitempty"`
	Color  string      `json:"color"`
	Icon   string      `json:"icon,omitempty"`
	Chart  []f1        `json:"chart,omitempty"`
	Btn    []string    `json:"btn,omitempty"`
	TTL    int         `json:"ttl"` // seconds left; 0 = stays until tapped
	Age    int         `json:"age"`
}

type listMsg struct {
	T    string `json:"t"` // "n" or "p"
	List any    `json:"list"`
}

// defaultIcon is the icon a notice gets when the sender did not pick one.
func defaultIcon(level string) string {
	switch level {
	case "success":
		return "check"
	case "warn":
		return "warn"
	case "error":
		return "cross"
	case "action":
		return "bell"
	}
	return "info"
}

// What the board keeps (firmware/esp32/src/model.h, link.cpp): sending more only makes the lines longer, and a line
// over boardLineMax is dropped whole.
const (
	boardLineMax  = 4096 // LINE_MAX
	boardMaxChart = 48   // MAX_CHART: the board keeps this many values
	boardTitle    = 95   // Note.title, Note.act
	boardBody     = 359  // Note.body
	boardText     = 95   // Widget.text
)

// clip shortens s to at most n bytes, on a character boundary.
func clip(s string, n int) string {
	if len(s) <= n {
		return s
	}
	for n > 0 && !utf8.RuneStart(s[n]) {
		n--
	}
	return s[:n]
}

// newest keeps the last boardMaxChart values: they are sent oldest first, and the latest matter most.
func newest(v []float64) []float64 { return v[max(0, len(v)-boardMaxChart):] }

// fitList drops items from the end of a list until its line fits the board's line buffer.
func fitList[T any](t string, list []T) listMsg {
	for len(list) > 0 && len(line(listMsg{t, list})) > boardLineMax {
		list = list[:len(list)-1]
	}
	return listMsg{t, list}
}

func toNote(n notify.Notice, now time.Time) noteMsg {
	m := noteMsg{ID: n.ID, Lvl: n.Level, Title: clip(n.Title, boardTitle), Body: clip(n.Body, boardBody), Src: n.Source,
		Act: clip(n.Action, boardTitle), Prog: n.Progress,
		Color: n.Accent(), Icon: n.Icon, Btn: n.Buttons, Age: int(now.Sub(n.Created).Seconds())}
	if m.Icon == "" {
		m.Icon = defaultIcon(n.Level)
	}
	for _, f := range n.Fields {
		m.Fields = append(m.Fields, [2]string{f.Label, f.Value})
	}
	for _, v := range newest(n.Chart) {
		m.Chart = append(m.Chart, f1(v))
	}
	if n.Expires != nil {
		m.TTL = max(1, int(math.Ceil(n.Expires.Sub(now).Seconds())))
	}
	return m
}

// widgetMsg is a page widget with its rows as pairs, like a notice's fields.
type widgetMsg struct {
	Type   string      `json:"type"`
	Label  string      `json:"label,omitempty"`
	Value  *f1         `json:"value,omitempty"`
	Max    f1          `json:"max,omitempty"`
	Unit   string      `json:"unit,omitempty"`
	Text   string      `json:"text,omitempty"`
	Color  string      `json:"color,omitempty"`
	Values []f1        `json:"values,omitempty"`
	Rows   [][2]string `json:"rows,omitempty"`
}

type pageMsg struct {
	ID    string      `json:"id"`
	Title string      `json:"title"`
	Icon  string      `json:"icon,omitempty"`
	Color string      `json:"color"`
	W     []widgetMsg `json:"w"`
	Show  int         `json:"show,omitempty"` // bumps when the sender asks to bring the page on screen
}

func toPage(p storedPage) pageMsg {
	m := pageMsg{ID: p.ID, Title: p.Title, Icon: p.Icon, Color: p.Color, Show: p.show}
	if m.Color == "" {
		m.Color = notify.Levels[0].Color
	}
	for _, w := range p.Widgets {
		x := widgetMsg{Type: w.Type, Label: w.Label, Max: f1(w.Max), Unit: w.Unit, Text: clip(w.Text, boardText), Color: w.Color}
		if w.Value != nil {
			v := f1(*w.Value)
			x.Value = &v
		}
		for _, v := range newest(w.Values) {
			x.Values = append(x.Values, f1(v))
		}
		for _, r := range w.Rows {
			x.Rows = append(x.Rows, [2]string{r.Label, r.Value})
		}
		m.W = append(m.W, x)
	}
	return m
}

// boardMsg is anything the board sends.
type boardMsg struct {
	T     string `json:"t"`
	Proto int    `json:"proto"`
	FW    string `json:"fw"`
	Board string `json:"board"`
	FPS   int    `json:"fps"`
	Loops int    `json:"loops"`
	Busy  int    `json:"busy"`
	Worst int    `json:"worst"`
	Heap  int    `json:"heap"`
	Block int    `json:"block"` // the largest free block: fragmentation shows here before an allocation fails
	RSSI  int    `json:"rssi"`
	Up    int64  `json:"up"` // board uptime, ms: when it goes back, the board restarted and needs everything again
	ID    string `json:"id"`
	B     string `json:"b"`
	All   bool   `json:"all"`
	// a screenshot line
	X, Y, W, H int
	D          string `json:"d"`
	End        bool   `json:"end"`
	Seq        int    `json:"s"`    // vack: the packet's number
	MS         int    `json:"ms"`   // vack: how long the board took to decode and draw a video frame
	RX         int    `json:"rx"`   // vack: how long the frame took to arrive
	Fail       bool   `json:"fail"` // vack: it could not draw it
}

func line(v any) []byte {
	b, _ := json.Marshal(v)
	return append(b, '\n')
}

// ascii makes text the board's fonts can draw (they hold ASCII only): accented letters lose their accents, other
// characters become '?'.
func ascii(s string) string {
	var b strings.Builder
	for _, r := range s {
		switch {
		case r < 0x80:
			b.WriteRune(r)
		case foldMap[r] != "":
			b.WriteString(foldMap[r])
		case r == ' ' || r == ' ':
			b.WriteByte(' ')
		default:
			b.WriteByte('?')
		}
	}
	return b.String()
}

var foldMap = func() map[rune]string {
	m := map[rune]string{'ß': "ss", 'Æ': "AE", 'æ': "ae", 'Ø': "O", 'ø': "o", '–': "-", '—': "-", '‘': "'", '’': "'",
		'“': `"`, '”': `"`, '…': "...", '·': "-", '•': "*"}
	for _, g := range []struct{ to, from string }{
		{"A", "ÀÁÂÃÄÅ"}, {"a", "àáâãäå"}, {"C", "Ç"}, {"c", "ç"}, {"E", "ÈÉÊË"}, {"e", "èéêë"}, {"I", "ÌÍÎÏ"},
		{"i", "ìíîï"}, {"N", "Ñ"}, {"n", "ñ"}, {"O", "ÒÓÔÕÖ"}, {"o", "òóôõö"}, {"U", "ÙÚÛÜ"}, {"u", "ùúûü"},
		{"Y", "Ý"}, {"y", "ýÿ"},
	} {
		for _, r := range g.from {
			m[r] = g.to
		}
	}
	return m
}()
