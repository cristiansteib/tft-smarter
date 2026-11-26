package main

import (
	"bytes"
	"crypto/sha256"
	"encoding/binary"
	"errors"
	"fmt"
	"io"
	"log"
	"os"
	"os/exec"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"sync/atomic"
	"time"
)

// Video: ffmpeg turns any video (a file, or a URL through yt-dlp) into raw frames at the size the board will draw
// them, and tileCodec sends each as the tiles that changed (see videocodec.go): one binary packet (0x02, its length in
// 3 bytes, the frame). The board decodes it straight onto the panel and answers {"t":"vack","ms":...}. Two packets are
// in flight at most (the board has room for two): one arrives while the other is drawn.

const videoMax = 9400 // a frame slot on the board, less the workspace its two cores draw with

type videoOpts struct {
	Src     string
	FPS     int     // frames a second, in real time: late frames are skipped
	Width   int     // picture width: up to 240 is drawn doubled, up to 480 as is (a multiple of 16)
	Quality int     // JPEG quality 1..100 (whole frames: the most; it goes down when a frame does not fit)
	Delta   bool    // only the tiles that changed (see tileCodec)
	KBps    int     // what the link carries: each frame gets KBps/FPS
	Secs    float64 // how much of it to send
}

// size is the picture the board gets: Width wide, 16:9 (in whole tiles, as the screen allows at its scale); another
// shape is letterboxed into it.
func (o videoOpts) size() (w, h, k int) {
	k = 1
	if o.Width <= 240 {
		k = 2
	}
	w = o.Width / tile * tile
	return w, min(320/k/tile*tile, (w*9/16+tile-1)/tile*tile), k
}

type videoStats struct {
	Read       int     `json:"read"`    // frames in the clip
	Frames     int     `json:"frames"`  // on the screen: sent, or still the same
	Updates    int     `json:"updates"` // packets the board drew
	Skipped    int     `json:"skipped"` // a newer frame came before the board had room for them
	Failed     int     `json:"failed"`  // taken but not drawn (the board could not decode them)
	Refused    int     `json:"refused"` // the board had no room for them (the first one always: it asks for room)
	Lost       int     `json:"lost"`    // never answered: bytes lost on the way
	Seconds    float64 `json:"seconds"`
	FPS        float64 `json:"fps"`        // frames on the screen per second
	KBPerFrame float64 `json:"kbPerFrame"` // average packet
	Tiles      float64 `json:"tiles"`      // average tiles a packet
	LinkKBps   float64 `json:"linkKBps"`   // what the link carried
	DecodeMs   float64 `json:"decodeMs"`   // the board's average decode + draw time
	RxMs       float64 `json:"rxMs"`       // the average time a packet takes to arrive
	SendMs     float64 `json:"sendMs"`     // average time from sending a packet to its answer
}

// vack is the board's answer for a frame: how long it took, or that it could not take or draw it.
type vack struct {
	seq  int // the packet's number
	ms   int // -1: not taken
	rx   int // how long it took to arrive, first byte to last
	fail bool
}

type videoJob struct {
	opts videoOpts
	res  chan videoResult
}
type videoResult struct {
	stats videoStats
	err   error
}

var (
	videoReq = make(chan *videoJob)
	vacks    = make(chan vack, 8) // the board's answer, one per frame
)

// ffmpegCmd builds the encoder. A URL is fetched first by yt-dlp (see fetchURL).
func ffmpegCmd(o videoOpts) (*exec.Cmd, error) {
	in := []string{"-i", o.Src}
	switch {
	case o.Src == "test": // ffmpeg's own moving test card: no file needed
		in = []string{"-f", "lavfi", "-i", "testsrc2=size=640x360:rate=30"}
	case strings.HasPrefix(o.Src, "http://") || strings.HasPrefix(o.Src, "https://"):
		f, err := fetchURL(o.Src)
		if err != nil {
			return nil, err
		}
		in = []string{"-i", f}
	}
	w, h, _ := o.size()
	vf := fmt.Sprintf("fps=%d,scale=%d:%d:force_original_aspect_ratio=decrease:flags=area,pad=%d:%d:(ow-iw)/2:(oh-ih)/2",
		o.FPS, w, h, w, h)
	args := append([]string{"-hide_banner", "-loglevel", "error"}, in...)
	args = append(args, "-t", strconv.FormatFloat(o.Secs, 'f', 1, 64),
		"-vf", vf, "-an", "-f", "rawvideo", "-pix_fmt", "rgb24", "-")
	return exec.Command("ffmpeg", args...), nil
}

// fetchURL downloads a video's picture alone, small enough for the screen, into the cache, and says where it is; the
// same URL again is played from there. (Sites like YouTube refuse their stream addresses to anything but yt-dlp, and
// a pipe cannot carry their HD formats, whose picture and sound are separate files.)
func fetchURL(url string) (string, error) {
	base, err := os.UserCacheDir()
	if err != nil {
		return "", err
	}
	dir := filepath.Join(base, "tft-esp", "video")
	if err := os.MkdirAll(dir, 0o755); err != nil {
		return "", err
	}
	key := fmt.Sprintf("%x", sha256.Sum256([]byte(url)))[:16]
	if m, _ := filepath.Glob(filepath.Join(dir, key+".*")); len(m) > 0 {
		return m[0], nil
	}
	args := []string{"-q", "--no-warnings", "--no-playlist", "-f", "bv*[height<=480][height>=240]/bv*[height<=720]/b",
		"-o", filepath.Join(dir, key+".%(ext)s"), "--print", "after_move:filepath", url}
	// YouTube changes often and breaks yt-dlp releases a few months old (distribution packages lag): when the one
	// installed fails, the latest is tried through uvx, with node for YouTube's JavaScript checks.
	tries := [][]string{append([]string{"yt-dlp"}, args...)}
	if _, err := exec.LookPath("uvx"); err == nil {
		latest := []string{"uvx", "--from", "yt-dlp[default]@latest", "yt-dlp"}
		if _, err := exec.LookPath("node"); err == nil {
			latest = append(latest, "--js-runtimes", "node")
		}
		tries = append(tries, append(latest, args...))
	}
	var errs []string
	for _, t := range tries {
		if _, err := exec.LookPath(t[0]); err != nil {
			continue
		}
		var stderr bytes.Buffer
		dl := exec.Command(t[0], t[1:]...)
		dl.Stderr = &stderr
		out, err := dl.Output()
		if f := strings.TrimSpace(string(out)); err == nil && f != "" {
			return f, nil
		}
		errs = append(errs, fmt.Sprintf("%s: %v %s", strings.Join(t[:min(len(t), 4)], " "), err, strings.TrimSpace(stderr.String())))
	}
	if len(errs) == 0 {
		return "", errors.New("playing a URL needs yt-dlp (or uvx to fetch it)")
	}
	return "", errors.New(strings.Join(errs, "; "))
}

// videoPacket frames a packet for the board.
func videoPacket(jpg []byte) []byte {
	p := make([]byte, 4, 4+len(jpg))
	p[0] = 0x02
	var n [4]byte
	binary.LittleEndian.PutUint32(n[:], uint32(len(jpg)))
	copy(p[1:4], n[:3])
	return append(p, jpg...)
}

// videoOn is set while a video plays: the metrics wait, the link is the video's.
var videoOn atomic.Bool

// latestFrame hands the newest frame from the reader to the sender: one the sender did not take in time is replaced.
type latestFrame struct {
	mu      sync.Mutex
	cond    *sync.Cond
	f       []byte
	seq     int
	done    bool
	skipped int
}

func (l *latestFrame) put(f []byte) {
	l.mu.Lock()
	if l.f != nil {
		l.skipped++
	}
	l.f = f
	l.seq++
	l.mu.Unlock()
	l.cond.Broadcast()
}

func (l *latestFrame) end() {
	l.mu.Lock()
	l.done = true
	l.mu.Unlock()
	l.cond.Broadcast()
}

// take waits for a frame newer than the last one taken; false when the clip is over.
func (l *latestFrame) take() ([]byte, bool) {
	l.mu.Lock()
	defer l.mu.Unlock()
	for l.f == nil && !l.done {
		l.cond.Wait()
	}
	f := l.f
	l.f = nil
	return f, f != nil
}

// streamVideo runs ffmpeg and sends its frames in real time: a reader releases frame i at i/fps, and the sender takes
// the newest one whenever the board has room, so the clip lasts as long as it should and the board shows as many of
// its frames as the link and its decoder allow.
func streamVideo(o videoOpts, sendRaw func([]byte) error) (videoStats, error) {
	var st videoStats
	ff, err := ffmpegCmd(o)
	if err != nil {
		return st, err
	}
	out, err := ff.StdoutPipe()
	if err != nil {
		return st, err
	}
	var stderr bytes.Buffer
	ff.Stderr = &stderr
	if err := ff.Start(); err != nil {
		return st, fmt.Errorf("ffmpeg: %w", err)
	}
	defer ff.Process.Kill()
	for len(vacks) > 0 { // answers left from an earlier video
		<-vacks
	}
	videoOn.Store(true)
	defer videoOn.Store(false)

	w, h, k := o.size()
	codec := newTileCodec(w, h, k, o.Quality, !o.Delta)
	budget := min(o.KBps*1024/o.FPS, videoMax-1024)
	frames := &latestFrame{}
	frames.cond = sync.NewCond(&frames.mu)
	var t0 time.Time // when the first frame came out of ffmpeg (yt-dlp and ffmpeg take a while to start)
	var read atomic.Int64
	go func() {
		defer frames.end()
		dur := time.Second / time.Duration(o.FPS)
		for i := 0; ; i++ {
			f := make([]byte, w*h*3)
			if _, err := io.ReadFull(out, f); err != nil {
				return
			}
			if i == 0 {
				t0 = time.Now()
			} else if d := time.Until(t0.Add(time.Duration(i) * dur)); d > 0 {
				time.Sleep(d)
			}
			read.Add(1)
			frames.put(f)
		}
	}()

	var bytesSent, tilesSum, decodeSum, rxSum, sendSum float64
	missed := 0
	type flight struct {
		seq         int
		at          time.Time
		size, tiles int
	}
	var sent []flight
	lost := func(f flight, why string) {
		st.Lost++
		log.Printf("video: packet %d (%d bytes) %s", f.seq, f.size, why)
		codec.forceKey() // the board misses its tiles: start over
	}
	awaitAck := func() error { // the next answer from the board, for the packets in flight
		select {
		case a := <-vacks:
			missed = 0
			i := 0
			for i < len(sent) && sent[i].seq != a.seq {
				i++
			}
			if i == len(sent) { // not one of ours (an earlier video's)
				return nil
			}
			for _, f := range sent[:i] { // answered past: their bytes were lost on the way
				lost(f, "lost")
			}
			f := sent[i]
			sent = sent[i+1:]
			switch {
			case a.ms < 0: // it had no room (the first one asks it to make room)
				st.Refused++
				codec.forceKey()
			case a.fail:
				st.Failed++
				codec.forceKey()
			default:
				st.Updates++
				bytesSent += float64(f.size)
				tilesSum += float64(f.tiles)
				decodeSum += float64(a.ms)
				rxSum += float64(a.rx)
				sendSum += float64(time.Since(f.at).Milliseconds())
			}
		case <-time.After(2 * time.Second):
			for _, f := range sent {
				lost(f, "not answered")
			}
			sent = nil
			if missed++; missed == 3 {
				return errors.New("the board stopped answering (an older firmware without video?)")
			}
		}
		return nil
	}
	for {
		for len(sent) >= 2 {
			if err := awaitAck(); err != nil {
				return st, err
			}
		}
		f, ok := frames.take()
		if !ok {
			break
		}
		st.Frames++
		pkt, tiles, err := codec.encode(f, budget)
		if err != nil {
			return st, err
		}
		if pkt == nil { // nothing moved: the screen already shows it
			continue
		}
		if len(pkt) > videoMax { // only a single tile can do this: never at sane qualities
			return st, fmt.Errorf("a %d KB packet, more than the board takes: lower --q", len(pkt)/1024)
		}
		if err := sendRaw(videoPacket(pkt)); err != nil {
			return st, err
		}
		sent = append(sent, flight{int(pkt[5]), time.Now(), len(pkt), tiles})
	}
	for len(sent) > 0 { // the last answers
		if err := awaitAck(); err != nil {
			return st, err
		}
	}
	ff.Wait()
	st.Read = int(read.Load())
	frames.mu.Lock()
	st.Skipped = frames.skipped
	frames.mu.Unlock()
	if st.Read == 0 {
		if stderr.Len() > 0 {
			return st, fmt.Errorf("ffmpeg: %s", strings.TrimSpace(stderr.String()))
		}
		return st, errors.New("ffmpeg gave no frames")
	}
	st.Seconds = time.Since(t0).Seconds()
	st.FPS = float64(st.Frames) / st.Seconds
	if st.Updates > 0 {
		u := float64(st.Updates)
		st.KBPerFrame = bytesSent / u / 1024
		st.Tiles = tilesSum / u
		st.LinkKBps = bytesSent / 1024 / st.Seconds
		st.DecodeMs = decodeSum / u
		st.RxMs = rxSum / u
		st.SendMs = sendSum / u
	}
	return st, nil
}
