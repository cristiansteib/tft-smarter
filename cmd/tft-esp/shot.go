package main

import (
	"encoding/base64"
	"errors"
	"fmt"
	"image"
	"image/color"
	"image/png"
	"log"
	"os"
	"sync"
	"time"
)

// A screenshot: the board paints the whole screen once more, but sends the pixels here instead of to the panel
// (run-length encoded, base64, 8 rows per line). Exact to the pixel, over USB or WiFi.

type shotJob struct {
	img   *image.RGBA
	done  chan struct{}
	once  sync.Once
	lines int
}

var (
	shotMu  sync.Mutex
	shotCur *shotJob
	shotReq = make(chan *shotJob)
)

// shotPart is one line of a screenshot from the board.
func shotPart(m boardMsg) {
	shotMu.Lock()
	j := shotCur
	shotMu.Unlock()
	if j == nil {
		return
	}
	if m.End {
		if *verbose {
			log.Printf("shot: %d lines", j.lines)
		}
		j.once.Do(func() { close(j.done) })
		return
	}
	j.lines++
	raw, err := base64.StdEncoding.DecodeString(m.D)
	if err != nil {
		return
	}
	x, y := m.X, m.Y
	for i := 0; i+2 < len(raw) && y < m.Y+m.H; i += 3 {
		c := uint16(raw[i+1])<<8 | uint16(raw[i+2]) // RGB565
		rgb := color.RGBA{uint8(c>>11) << 3, uint8(c>>5&63) << 2, uint8(c&31) << 3, 255}
		for k := 0; k < int(raw[i]); k++ {
			j.img.SetRGBA(x, y, rgb)
			if x++; x >= m.X+m.W {
				x, y = m.X, y+1
			}
		}
	}
}

// takeShot asks the connected board for a screenshot and writes it to path as a PNG.
func takeShot(path string) (map[string]any, error) {
	j := &shotJob{img: image.NewRGBA(image.Rect(0, 0, 480, 320)), done: make(chan struct{})}
	t0 := time.Now()
	select {
	case shotReq <- j:
	case <-time.After(3 * time.Second):
		return nil, errors.New("the board is not connected")
	}
	defer func() { shotMu.Lock(); shotCur = nil; shotMu.Unlock() }()
	select {
	case <-j.done:
	case <-time.After(90 * time.Second):
		return nil, errors.New("the board did not finish the screenshot")
	}
	f, err := os.Create(path)
	if err != nil {
		return nil, err
	}
	defer f.Close()
	if err := png.Encode(f, j.img); err != nil {
		return nil, err
	}
	return map[string]any{"path": path, "w": 480, "h": 320, "ms": time.Since(t0).Milliseconds()}, nil
}

func shotErr(err error) error { return fmt.Errorf("shot: %w", err) }
