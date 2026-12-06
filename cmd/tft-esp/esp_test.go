package main

import (
	"bufio"
	"bytes"
	"encoding/json"
	"image"
	"image/jpeg"
	"net"
	"os/exec"
	"strings"
	"testing"
	"time"

	"github.com/cristiansteib/tft-smarter/internal/notify"
	"github.com/cristiansteib/tft-smarter/internal/selfupdate"
	"github.com/cristiansteib/tft-smarter/internal/sysstat"
)

func TestTarget(t *testing.T) {
	for in, want := range map[string]string{
		"":                      "auto ",
		"auto":                  "auto ",
		"tcp://192.168.0.40":    "tcp 192.168.0.40:7777",
		"tcp://tft-esp.local:9": "tcp tft-esp.local:9",
		"192.168.0.40:7777":     "tcp 192.168.0.40:7777",
		"192.168.0.40":          "tcp 192.168.0.40:7777",
		"/dev/ttyUSB0":          "serial /dev/ttyUSB0",
	} {
		k, a := target(in)
		if got := k + " " + a; got != want {
			t.Errorf("target(%q) = %q, want %q", in, got, want)
		}
	}
}

func TestMDNSPackets(t *testing.T) {
	q := mdnsQuery("tft-esp.local")
	if !strings.Contains(string(q), "\x07tft-esp\x05local\x00") || q[len(q)-2]&0x80 == 0 {
		t.Fatalf("query: % x", q)
	}
	// an answer: the question echoed, then an A record whose name points back at it (compression)
	ans := append([]byte{0, 0, 0x84, 0, 0, 1, 0, 1, 0, 0, 0, 0}, q[12:]...)
	ans = append(ans, 0xC0, 12, 0, 1, 0x80, 1, 0, 0, 0, 120, 0, 4, 192, 168, 0, 40)
	ip, err := mdnsAnswer(ans)
	if err != nil || ip.String() != "192.168.0.40" {
		t.Fatalf("answer: %v %v", ip, err)
	}
	if _, err := mdnsAnswer(ans[:20]); err == nil {
		t.Fatal("a cut packet must fail")
	}
}

func TestPagesStore(t *testing.T) {
	s, now := newPageStore(), time.Now()
	v := 3.0
	if _, err := s.put(notify.Page{ID: "x"}, now); err == nil {
		t.Fatal("a page without widgets must fail")
	}
	s.put(notify.Page{ID: "a", Widgets: []notify.Widget{{Type: "big", Value: &v}}}, now)
	ttl := 1
	s.put(notify.Page{ID: "b", TTL: &ttl, Show: true, Widgets: []notify.Widget{{Type: "text", Text: "hi"}}}, now.Add(time.Millisecond))
	got, _ := s.list(now)
	if len(got) != 2 || got[0].ID != "a" || got[1].show != 1 {
		t.Fatalf("order / show: %+v", got)
	}
	if got, _ := s.list(now.Add(2 * time.Second)); len(got) != 1 {
		t.Fatalf("b expires after 1 s: %d left", len(got))
	}
	for i := 0; i < notify.MaxPages+2; i++ {
		s.put(notify.Page{ID: string(rune('c' + i)), Widgets: []notify.Widget{{Type: "text"}}}, now.Add(time.Duration(i+2)*time.Millisecond))
	}
	if got, _ := s.list(now); len(got) != notify.MaxPages || got[0].ID == "a" {
		t.Fatalf("the oldest goes beyond %d: %d, first %s", notify.MaxPages, len(got), got[0].ID)
	}
	if ids := s.remove("", true); len(ids) != notify.MaxPages {
		t.Fatalf("remove all: %v", ids)
	}
}

func TestNoteMessage(t *testing.T) {
	now := time.Now()
	n, _ := (&notify.Inbox{}).Add(notify.Message{Title: "Build", Level: "error", Fields: notify.Fields{{Label: "a", Value: "b"}}, Chart: []float64{1.234, 2}}, now)
	m := toNote(n, now.Add(time.Second))
	b, _ := json.Marshal(m)
	s := string(b)
	for _, want := range []string{`"icon":"cross"`, `"color":"#FF5560"`, `"fields":[["a","b"]]`, `"chart":[1.2,2]`, `"ttl":599`, `"age":1`} {
		if !strings.Contains(s, want) {
			t.Errorf("missing %s in %s", want, s)
		}
	}
}

// A whole session against a fake board on the other end of a pipe.
func TestSession(t *testing.T) {
	inbox, pages = &notify.Inbox{}, newPageStore()
	slowC, gpuR, aiR = sysstat.StartCollectors(), &sysstat.GPUReader{}, &sysstat.AIWatcher{}
	pc, boardEnd := net.Pipe()
	done := make(chan error, 1)
	go func() { done <- session(pc, "test") }()

	lines := make(chan map[string]any, 100)
	go func() {
		sc := bufio.NewScanner(boardEnd)
		sc.Buffer(make([]byte, 64<<10), 64<<10)
		for sc.Scan() {
			var m map[string]any
			if json.Unmarshal(sc.Bytes(), &m) == nil {
				lines <- m
			}
		}
		close(lines)
	}()
	next := func(typ string) map[string]any {
		t.Helper()
		deadline := time.After(3 * time.Second)
		for {
			select {
			case m := <-lines:
				if m["t"] == typ {
					return m
				}
			case <-deadline:
				t.Fatalf("no %q line", typ)
			}
		}
	}
	if hi := next("hi"); hi["agent"] != "tft-esp" {
		t.Fatalf("hello: %v", hi)
	}
	m := next("m")
	if _, ok := m["cores"].([]any); !ok || m["time"] == "" {
		t.Fatalf("metrics: %v", m)
	}
	next("s")
	if n := next("n"); len(n["list"].([]any)) != 0 {
		t.Fatalf("no notices yet: %v", n)
	}

	note, _ := inbox.Add(notify.Message{Title: "Ship it?", Level: "action", Buttons: []string{"Yes", "No"}}, time.Now())
	n := next("n")
	got := n["list"].([]any)[0].(map[string]any)
	if got["id"] != note.ID || got["icon"] != "bell" {
		t.Fatalf("notice line: %v", got)
	}
	answer := make(chan notify.Answer)
	go func() { answer <- inbox.Wait(note.ID, 3*time.Second) }()
	boardEnd.Write([]byte(`{"t":"hi","proto":1,"fw":"test","board":"esp32","fps":58,"up":1000}` + "\n"))
	boardEnd.Write([]byte(`WIFI up some log line` + "\n"))
	boardEnd.Write([]byte(`{"t":"btn","id":"` + note.ID + `","b":"Yes"}` + "\n"))
	if a := <-answer; a.Result != "button" || a.Button != "Yes" {
		t.Fatalf("the tap answers the sender: %+v", a)
	}
	if b := boardNow(); b.FPS != 58 || b.FW != "test" || !b.Connected {
		t.Fatalf("board state: %+v", b)
	}

	v := 75.0
	pages.put(notify.Page{ID: "ci", Title: "CI", Widgets: []notify.Widget{{Type: "gauge", Label: "Coverage", Value: &v}}}, time.Now())
	p := next("p")
	pg := p["list"].([]any)[0].(map[string]any)
	if pg["id"] != "ci" || pg["w"].([]any)[0].(map[string]any)["value"].(float64) != 75 {
		t.Fatalf("page line: %v", pg)
	}
	boardEnd.Close()
	select {
	case <-done:
	case <-time.After(3 * time.Second):
		t.Fatal("the session must end when the board goes away")
	}
	if boardNow().Connected {
		t.Fatal("still connected")
	}
}

func TestHandleContract(t *testing.T) {
	inbox, pages = &notify.Inbox{}, newPageStore()
	r := handleReq(notify.Request{Cmd: "notify", Message: &notify.Message{Title: "hello", Buttons: []string{"OK"}}})
	if !r.OK {
		t.Fatal(r.Error)
	}
	id := r.Data.(notify.Notice).ID
	go func() { time.Sleep(20 * time.Millisecond); inbox.Answer(id, "OK", "touch", time.Now()) }()
	if a := handleReq(notify.Request{Cmd: "wait", ID: id, Timeout: 2}); a.Data.(notify.Answer).Button != "OK" {
		t.Fatalf("wait: %+v", a)
	}
	if r := handleReq(notify.Request{Cmd: "page", Screen: &notify.Page{ID: "p", Widgets: []notify.Widget{{Type: "text", Text: "x"}}}}); !r.OK {
		t.Fatal(r.Error)
	}
	if r := handleReq(notify.Request{Cmd: "pages"}); len(r.Data.([]notify.Page)) != 1 {
		t.Fatalf("pages: %+v", r)
	}
	if r := handleReq(notify.Request{Cmd: "no-such-command"}); r.Error != "unknown cmd" {
		t.Fatalf("tft-notify counts on this exact error to skip a daemon: %q", r.Error)
	}
}

func TestRateWindow(t *testing.T) {
	var w = rateWindow{span: time.Second}
	t0 := time.Unix(0, 0)
	if r := w.add(t0, 0); r != 0 {
		t.Fatalf("one reading: %v", r)
	}
	at := func(ms int) time.Time { return t0.Add(time.Duration(ms) * time.Millisecond) }
	if r := w.add(at(100), 500); r != 500 { // the first second: never more than the bytes over a whole second
		t.Fatalf("start-up must not spike: %v", r)
	}
	for ms := 200; ms <= 2000; ms += 100 { // quiet for two seconds
		w.add(at(ms), 500)
	}
	// 1000 bytes in one 100 ms tick, then nothing: 1000/s for a whole second, then 0
	var rs []float64
	for ms := 2100; ms <= 3300; ms += 100 {
		v := uint64(500)
		if ms >= 2100 {
			v = 1500
		}
		rs = append(rs, w.add(at(ms), v))
	}
	for i, r := range rs[:10] { // 2.1 s .. 3.0 s: the burst is inside the last second
		if r < 999 || r > 1001 {
			t.Errorf("at %d ms: %v, want 1000 (all %v)", 2100+100*i, r, rs)
		}
	}
	if rs[len(rs)-1] != 0 { // 3.3 s: it has left the window
		t.Errorf("after the window: %v", rs)
	}
	if r := w.add(at(3400), 10); r != 0 { // the counter went back: start again
		t.Errorf("reset: %v", r)
	}
}

func TestZones(t *testing.T) {
	madrid, _ := time.LoadLocation("Europe/Madrid")
	t.Setenv("TZ", "Europe/Madrid")
	prev := time.Local
	time.Local = madrid
	defer func() { time.Local = prev }()
	winter := time.Date(2026, 11, 26, 12, 0, 0, 0, madrid)
	z := zonesAt("local, America/Argentina/Buenos_Aires, Nowhere/Atlantis", winter)
	if len(z) != 2 || z[0].City != "Madrid" || z[0].CC != "es" || z[0].Off != 0 {
		t.Fatalf("local: %+v", z)
	}
	if z[1].City != "Buenos Aires" || z[1].CC != "ar" || z[1].Off != -4*3600 { // CET +1, Argentina -3
		t.Fatalf("Argentina in winter: %+v", z[1])
	}
	summer := time.Date(2026, 7, 1, 12, 0, 0, 0, madrid)
	if z := zonesAt("America/Argentina/Buenos_Aires", summer); z[0].Off != -5*3600 { // CEST +2
		t.Fatalf("Argentina in summer: %+v", z)
	}
}

func TestTouchMsg(t *testing.T) {
	m, err := touchMsg([]string{"swipe", "400", "160", "-200", "0"})
	if err != nil || m["dx"] != -200 || m["ms"] != 250 || m["x"] != 400 {
		t.Fatalf("swipe: %v %v", m, err)
	}
	if m, _ := touchMsg([]string{"long", "10", "20"}); m["ms"] != 900 {
		t.Fatalf("long: %v", m)
	}
	for _, bad := range [][]string{{"tap"}, {"tap", "x", "1"}, {"swipe", "1", "2"}, {"pinch", "1", "2"}} {
		if _, err := touchMsg(bad); err == nil {
			t.Errorf("must fail: %v", bad)
		}
	}
}

func handleReq(r notify.Request) ctlResp { return handle(espRequest{Request: r}) }

func TestVideoFraming(t *testing.T) {
	jpg := []byte{0xFF, 0xD8, 1, 2, 0xFF, 0x00, 3, 0xFF, 0xD9}
	p := videoPacket(jpg)
	if p[0] != 2 || p[1] != 9 || p[2] != 0 || p[3] != 0 || !bytes.Equal(p[4:], jpg) {
		t.Fatalf("packet: % x", p)
	}
}

// decodeTiles reads a codec packet back: the bitmap's tiles, and the strip's two pictures (the tables put back as
// the board does).
func decodeTiles(t *testing.T, c *tileCodec, p []byte) ([]int, []image.Image) {
	t.Helper()
	if p[0] != 'T' || int(p[1]) != c.k || int(p[2]) != c.cols || int(p[3]) != c.rows {
		t.Fatalf("header % x", p[:5])
	}
	n := c.cols * c.rows
	hdr := 6 + (n+7)/8
	var tiles []int
	for i := 0; i < n; i++ {
		if p[6+i/8]>>(i%8)&1 == 1 {
			tiles = append(tiles, i)
		}
	}
	len1 := int(p[hdr]) | int(p[hdr+1])<<8
	parts := [][]byte{p[hdr+2 : hdr+2+len1], p[hdr+2+len1:]}
	var imgs []image.Image
	for i, j := range parts {
		if len(j) == 0 {
			continue
		}
		if i == 1 || p[4]&1 == 0 {
			j = append(append([]byte{0xFF, 0xD8}, c.tables...), j[2:]...)
		}
		img, err := jpeg.Decode(bytes.NewReader(j))
		if err != nil {
			t.Fatalf("part %d: %v", i, err)
		}
		imgs = append(imgs, img)
	}
	return tiles, imgs
}

func stripTiles(imgs []image.Image) (n int) {
	for _, m := range imgs {
		n += m.Bounds().Dx() / tile * (m.Bounds().Dy() / tile)
	}
	return n
}

func TestTileCodec(t *testing.T) {
	c := newTileCodec(64, 32, 2, 60, false) // 4 x 2 tiles
	f := make([]byte, 64*32*3)
	for i := range f {
		f[i] = byte(i * 7)
	}
	p, n, err := c.encode(f, 1000)
	if err != nil || n != 8 || p[4] != 1 {
		t.Fatalf("key frame: %d tiles, flags %x, %v", n, p[4], err)
	}
	if tiles, imgs := decodeTiles(t, c, p); len(tiles) != 8 || len(imgs) != 2 || stripTiles(imgs) != 8 {
		t.Fatalf("key frame: %v, %d parts", tiles, len(imgs))
	}
	if p, _, _ := c.encode(f, 1000); p != nil {
		t.Fatal("a still frame is sent")
	}
	g := append([]byte(nil), f...)
	for y := 16; y < 32; y++ { // tile 6 (row 1, column 2) turns white
		for x := 32; x < 48; x++ {
			i := (y*64 + x) * 3
			g[i], g[i+1], g[i+2] = 255, 255, 255
		}
	}
	p, n, err = c.encode(g, 1000)
	if err != nil || n != 1 || p[4] != 0 || len(p) > 300 {
		t.Fatalf("one tile: %d tiles, flags %x, %d bytes, %v", n, p[4], len(p), err)
	}
	tiles, imgs := decodeTiles(t, c, p)
	if len(tiles) != 1 || tiles[0] != 6 || len(imgs) != 1 {
		t.Fatalf("tiles %v, %d parts", tiles, len(imgs))
	}
	if r, g, b, _ := imgs[0].At(8, 8).RGBA(); r>>8 < 240 || g>>8 < 240 || b>>8 < 240 {
		t.Fatalf("the tile is not white: %d %d %d", r>>8, g>>8, b>>8)
	}
	for i := range g { // everything moves, little room: the budget holds
		g[i] ^= 0x80
	}
	if p, n, _ = c.encode(g, 200); n == 0 || n == 8 || len(p) > 260 {
		t.Fatalf("budget: %d tiles in %d bytes", n, len(p))
	}
}

func TestVideoTestCard(t *testing.T) {
	if _, err := exec.LookPath("ffmpeg"); err != nil {
		t.Skip("no ffmpeg")
	}
	var packets [][]byte
	st, err := streamVideo(videoOpts{Src: "test", FPS: 20, Width: 240, Quality: 50, KBps: 85, Secs: 1}, func(b []byte) error {
		packets = append(packets, b)
		vacks <- vack{seq: int(b[4+5]), ms: 5} // the board answers at once
		return nil
	})
	if err != nil || st.Read < 18 || st.Updates != len(packets) || st.Updates < 10 || st.DecodeMs != 5 || packets[0][4] != 'T' {
		t.Fatalf("stats %+v err %v (%d sent)", st, err, len(packets))
	}
}

func TestTileCodecSplitsAWholeFrame(t *testing.T) {
	c := newTileCodec(480, 320, 1, 40, false) // 600 tiles of noise: far more than one packet holds
	f := make([]byte, 480*320*3)
	seed := uint32(1)
	for i := range f {
		seed = seed*1664525 + 1013904223
		f[i] = byte(seed >> 24)
	}
	covered := map[int]bool{}
	for i := 0; len(covered) < 600; i++ {
		if i == 20 {
			t.Fatalf("only %d tiles in 20 packets", len(covered))
		}
		p, n, err := c.encode(f, 3000)
		if err != nil || p == nil || len(p) > 8*1024+600 || (p[4]&1 == 1) != (i == 0) {
			t.Fatalf("packet %d: %d tiles, %d bytes, flags %x, %v", i, n, len(p), p[4], err)
		}
		tiles, _ := decodeTiles(t, c, p)
		for _, x := range tiles {
			covered[x] = true
		}
	}
	if p, _, _ := c.encode(f, 3000); p != nil {
		t.Fatal("the frame is all sent, yet more comes")
	}
}

func TestWholeFramesFitTheBudget(t *testing.T) {
	c := newTileCodec(240, 144, 2, 90, true)
	f := make([]byte, 240*144*3)
	seed := uint32(7)
	for n := 0; n < 40; n++ { // noise: the hardest picture there is
		for i := range f {
			seed = seed*1664525 + 1013904223
			f[i] = byte(seed >> 24)
		}
		p, tiles, err := c.encode(f, 3000)
		if err != nil || tiles != 135 || len(p) > videoMax {
			t.Fatalf("frame %d: %d tiles, %d bytes, %v", n, tiles, len(p), err)
		}
		if _, imgs := decodeTiles(t, c, p); stripTiles(imgs) < 135 {
			t.Fatalf("frame %d: the strip holds %d tiles", n, stripTiles(imgs))
		}
	}
	if c.quality >= 90 {
		t.Fatal("the quality never went down")
	}
}

func TestVideoNoticesLostPackets(t *testing.T) {
	if _, err := exec.LookPath("ffmpeg"); err != nil {
		t.Skip("no ffmpeg")
	}
	n := 0
	start := time.Now()
	st, err := streamVideo(videoOpts{Src: "test", FPS: 20, Width: 240, Quality: 50, KBps: 85, Secs: 1}, func(b []byte) error {
		if n++; n%7 != 0 { // every 7th one never arrives
			vacks <- vack{seq: int(b[4+5]), ms: 5}
		}
		return nil
	})
	if err != nil || st.Lost == 0 || st.Updates < 10 || time.Since(start) > 3*time.Second {
		t.Fatalf("stats %+v err %v in %s", st, err, time.Since(start))
	}
}

func TestNeedFlash(t *testing.T) {
	c := selfupdate.Compat{ESPSince: "0.18.0"}
	for _, tc := range []struct {
		fw    string
		proto int
		want  bool
	}{
		{"0.17.2", 1, true},          // from before the release's firmware change
		{"0.18.0", 1, false},         // already has it
		{"0.19.1", 1, false},         // newer
		{"v0.18.0-3-gabc", 1, false}, // a build from source is never flashed over
		{"0.19.0", 0, false},
	} {
		if got := needFlash(tc.fw, tc.proto, c); got != tc.want {
			t.Errorf("needFlash(%q, %d) = %v, want %v", tc.fw, tc.proto, got, tc.want)
		}
	}
	if needFlash("0.17.0", 1, selfupdate.Compat{}) {
		t.Error("a release that does not say its firmware changed flashes nothing")
	}
}

func TestClaudeOf(t *testing.T) {
	now := time.Now()
	c := &sysstat.Claude{Ctx: 18, S5h: 10, S5hResetMin: 90, Wk: 20, WkProj: 40, UsageAge: 3, CtxTok: 177450, CtxWin: 1_000_000,
		Model: "claude-sonnet-5-5", SessionResetAt: now.Add(90 * time.Minute), WeeklyResetAt: now.Add(3*24*time.Hour + 12*time.Hour)}
	m := claudeOf(c, now)
	if m.Tok != 177 || m.Win != 1000 || m.Model != "sonnet-5-5" || m.End == "" || m.WkAt == "" || m.Proj != 40 {
		t.Fatalf("%+v", m)
	}
	if m.RS <= 0 || m.WS < 3*86400 { // seconds the board counts down from
		t.Fatalf("rs=%d ws=%d", m.RS, m.WS)
	}
	if m.Plan != -30 { // 3.5 days left: half the week gone, 20% used
		t.Fatalf("plan = %d, want -30", m.Plan)
	}
	if m := claudeOf(&sysstat.Claude{Wk: -1, S5hResetMin: -1}, now); m.End != "" || m.WkAt != "" || m.RS != -1 || m.WS != -1 {
		t.Fatalf("no window, no week: %+v", m)
	}
}
