package main

import (
	"bytes"
	"errors"
	"image"
	"image/jpeg"
	"sort"
)

// tileCodec turns frames into packets for the board. The picture is cut into 16x16 tiles, and a packet carries some
// of them side by side in one small JPEG (and a bitmap saying where each goes). Two ways to choose them:
//
//   - whole (the default): every tile, every frame. Each frame is complete; the JPEG quality is what gives way when a
//     frame is busy, stepping down to fit the link's budget and back up when there is room.
//   - delta: only the tiles whose picture moved since they were last sent. A still scene costs nothing and a calm one
//     very little, but a busy one is capped at the budget, the tiles that changed most going first and the rest a
//     frame or two later: fine for screens and slides, a patchwork of squares on fast camera moves.
//
// Tiles are compared with what was last sent from them (not with what the board shows), so the JPEG's own small
// errors never make a still tile look changed, and nothing drifts: a tile is resent once its picture really moves.
//
// Wire format (see firmware/esp32/PROTOCOL.md): 'T', scale, cols, rows, flags (1: carries the JPEG tables), the
// packet's number (which the board's answer repeats), the bitmap (LSB first), the JPEG. The tables (a third of a
// small frame) come only when they change, which is when the quality does, or after a lost packet: the board keeps
// the last ones.
type tileCodec struct {
	w, h, k, cols, rows int
	quality, maxQ       int
	whole               bool    // every tile every frame (see above)
	sinceQ              int     // frames since the quality last moved
	sent                []byte  // RGB, w x h: each tile as it was when last sent
	stale               []bool  // tiles the board may not show right: sent first, whatever their picture does
	perTile             float64 // bytes a tile costs, learnt as frames go out
	key                 bool    // the next packet carries the JPEG tables (the start, or the board lost a packet)
	tables              []byte
	seq                 byte // the last packet's number
}

const (
	tile      = 16
	minQ      = 20       // the lowest quality whole frames go down to: below it, blocks show
	keyBudget = 8 * 1024 // a packet with the tables may be this big: a one-off, worth a short wait
)

func newTileCodec(w, h, k, quality int, whole bool) *tileCodec {
	c := &tileCodec{w: w, h: h, k: k, cols: w / tile, rows: h / tile, quality: quality, maxQ: quality, whole: whole,
		sent:  make([]byte, w*h*3),
		stale: make([]bool, w/tile*(h/tile)), perTile: 40}
	c.forceKey()
	return c
}

// forceKey starts over: the board lost a packet (or has none yet), so what it shows is no longer what we think. The
// next packet carries the tables, and every tile is resent, the first ones with it and the rest as soon as the budget
// allows: a whole frame at 480 is more than one packet holds.
func (c *tileCodec) forceKey() {
	c.key = true
	for i := range c.stale {
		c.stale[i] = true
	}
}

// change scores how much a tile's picture moved: the mean difference of its channels, and how many pixels jumped.
func (c *tileCodec) change(f []byte, t int) (mean float64, jumps int) {
	x0, y0 := t%c.cols*tile, t/c.cols*tile
	sum := 0
	for y := y0; y < y0+tile; y++ {
		i := (y*c.w + x0) * 3
		a, b := f[i:i+tile*3], c.sent[i:i+tile*3]
		for j := 0; j < len(a); j += 3 {
			d := absDiff(a[j], b[j]) + absDiff(a[j+1], b[j+1]) + absDiff(a[j+2], b[j+2])
			sum += d
			if d > 90 {
				jumps++
			}
		}
	}
	return float64(sum) / (tile * tile * 3), jumps
}

func absDiff(a, b byte) int {
	if a > b {
		return int(a - b)
	}
	return int(b - a)
}

// encode returns the packet for frame f (RGB, w x h) within budget bytes (a packet with the tables may take up to
// keyBudget), how many tiles it carries, or nil when nothing moved.
func (c *tileCodec) encode(f []byte, budget int) ([]byte, int, error) {
	if c.whole {
		return c.encodeWhole(f, budget)
	}
	n := c.cols * c.rows
	key := c.key
	if key {
		budget = max(budget, keyBudget)
	}
	type cand struct {
		t     int
		score float64
	}
	var pick []cand
	for t := 0; t < n; t++ {
		mean, jumps := c.change(f, t)
		switch {
		case c.stale[t]:
			pick = append(pick, cand{t, 1e9 + mean})
		case mean > 2.5 || jumps >= 3:
			pick = append(pick, cand{t, mean + float64(jumps)})
		}
	}
	if len(pick) == 0 {
		return nil, 0, nil
	}
	// the budget: stale tiles first, then the ones that moved most
	sort.Slice(pick, func(i, j int) bool { return pick[i].score > pick[j].score })
	extra := 40.0
	if key {
		extra += float64(len(c.tables)) + 600 // the tables, before we know them
	}
	if most := int((float64(budget) - extra) / c.perTile); len(pick) > most {
		pick = pick[:max(1, most)]
	}
	tiles := make([]int, len(pick))
	for i, p := range pick {
		tiles[i] = p.t
	}
	sort.Ints(tiles) // the strip holds them in grid order: the board finds each one's place from the bitmap
	pkt, err := c.packet(f, tiles, key)
	if err != nil {
		return nil, 0, err
	}
	if len(pkt) > budget && len(tiles) > 1 { // the guess was off: fewer, once
		keep := max(1, len(tiles)*budget*9/(10*len(pkt)))
		tiles = tiles[:0]
		for _, p := range pick[:keep] {
			tiles = append(tiles, p.t)
		}
		sort.Ints(tiles)
		if pkt, err = c.packet(f, tiles, key); err != nil {
			return nil, 0, err
		}
	}
	for _, t := range tiles { // the board will show these as they are now
		c.stale[t] = false
		x0, y0 := t%c.cols*tile, t/c.cols*tile
		for y := y0; y < y0+tile; y++ {
			i := (y*c.w + x0) * 3
			copy(c.sent[i:i+tile*3], f[i:i+tile*3])
		}
	}
	c.seq++
	c.perTile = 0.7*c.perTile + 0.3*float64(len(pkt))/float64(len(tiles))
	c.key = false
	return pkt, len(tiles), nil
}

// encodeWhole sends every tile, the quality following the budget: down a step when a frame is over it, at once if far
// over; up a step when frames have had room to spare for a while (a change costs the new tables, so not often).
func (c *tileCodec) encodeWhole(f []byte, budget int) ([]byte, int, error) {
	all := make([]int, c.cols*c.rows)
	for i := range all {
		all[i] = i
	}
	pkt, err := c.packet(f, all, c.key)
	if err != nil {
		return nil, 0, err
	}
	c.sinceQ++
	switch {
	case len(pkt) > budget*3/2 && c.quality > minQ: // far over: this frame again, lower
		c.quality = max(minQ, c.quality-10)
		c.sinceQ = 0
		if pkt, err = c.packet(f, all, c.key); err != nil {
			return nil, 0, err
		}
	case len(pkt) > budget && c.quality > minQ && c.sinceQ > 3:
		c.quality = max(minQ, c.quality-5)
		c.sinceQ = 0
	case len(pkt) < budget*3/4 && c.quality < c.maxQ && c.sinceQ > 30:
		c.quality = min(c.maxQ, c.quality+5)
		c.sinceQ = 0
	}
	for len(pkt) > videoMax && c.quality > minQ { // more than the board holds: lower until it fits
		c.quality = max(minQ, c.quality-10)
		c.sinceQ = 0
		if pkt, err = c.packet(f, all, c.key); err != nil {
			return nil, 0, err
		}
	}
	c.seq++
	c.key = false
	return pkt, len(all), nil
}

// packet builds the wire packet carrying tiles (in grid order) of frame f: the strip as two JPEGs, its top rows and
// the rest, which the board decodes on its two cores at once.
func (c *tileCodec) packet(f []byte, tiles []int, key bool) ([]byte, error) {
	srows := (len(tiles) + c.cols - 1) / c.cols
	top := min(len(tiles), (srows+1)/2*c.cols)
	tables, part1, err := c.strip(f, tiles[:top])
	if err != nil {
		return nil, err
	}
	key = key || !bytes.Equal(tables, c.tables) // new tables (the quality moved): the board must have them
	c.tables = tables
	var part2 []byte
	if top < len(tiles) {
		if _, part2, err = c.strip(f, tiles[top:]); err != nil {
			return nil, err
		}
	}
	bitmap := make([]byte, (c.cols*c.rows+7)/8)
	for _, t := range tiles {
		bitmap[t/8] |= 1 << (t % 8)
	}
	var flags byte
	if key {
		flags = 1
		part1 = append(append([]byte{0xFF, 0xD8}, tables...), part1[2:]...)
	}
	p := append([]byte{'T', byte(c.k), byte(c.cols), byte(c.rows), flags, c.seq + 1}, bitmap...)
	p = append(p, byte(len(part1)), byte(len(part1)>>8))
	p = append(p, part1...)
	return append(p, part2...), nil
}

// strip encodes tiles (in grid order) of frame f side by side, cols to a row, as a JPEG without its tables (SOI, SOF,
// SOS, data), and says what the tables were.
func (c *tileCodec) strip(f []byte, tiles []int) (tables, jpg []byte, err error) {
	srows := (len(tiles) + c.cols - 1) / c.cols
	img := image.NewRGBA(image.Rect(0, 0, c.cols*tile, srows*tile))
	for s, t := range tiles {
		x0, y0 := t%c.cols*tile, t/c.cols*tile
		sx, sy := s%c.cols*tile, s/c.cols*tile
		for y := 0; y < tile; y++ {
			src := f[((y0+y)*c.w+x0)*3:]
			dst := img.Pix[img.PixOffset(sx, sy+y):]
			for x := 0; x < tile; x++ {
				dst[x*4], dst[x*4+1], dst[x*4+2], dst[x*4+3] = src[x*3], src[x*3+1], src[x*3+2], 0xFF
			}
		}
	}
	var j bytes.Buffer
	if err := jpeg.Encode(&j, img, &jpeg.Options{Quality: c.quality}); err != nil {
		return nil, nil, err
	}
	tables, sof, rest, err := splitJPEG(j.Bytes())
	if err != nil {
		return nil, nil, err
	}
	return tables, append(append([]byte{0xFF, 0xD8}, sof...), rest...), nil
}

// splitJPEG cuts a baseline JPEG into its tables (DQT, DHT: the same for every frame of a quality), its frame header
// (SOF0) and the rest (SOS, the data, EOI). The board reads the tables before the SOF.
func splitJPEG(j []byte) (tables, sof, rest []byte, err error) {
	if len(j) < 4 || j[0] != 0xFF || j[1] != 0xD8 {
		return nil, nil, nil, errors.New("not a JPEG")
	}
	for i := 2; i+4 <= len(j); {
		if j[i] != 0xFF {
			return nil, nil, nil, errors.New("bad JPEG segment")
		}
		m, l := j[i+1], int(j[i+2])<<8|int(j[i+3])
		if i+2+l > len(j) {
			return nil, nil, nil, errors.New("short JPEG segment")
		}
		seg := j[i : i+2+l]
		switch m {
		case 0xDA: // SOS: the rest is data
			return tables, sof, j[i:], nil
		case 0xC0:
			sof = seg
		case 0xDB, 0xC4:
			tables = append(tables, seg...)
		}
		i += 2 + l
	}
	return nil, nil, nil, errors.New("no image data")
}
