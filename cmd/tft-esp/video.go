package main

import (
	"bufio"
	"bytes"
	"encoding/binary"
	"errors"
	"fmt"
	"io"
	"os/exec"
	"strconv"
	"strings"
	"time"
)

// Video: ffmpeg turns any video (a file, or a URL through yt-dlp) into small JPEG frames, and each goes to the board
// as one binary packet (0x02, its length in 3 bytes, the JPEG). The board decodes it straight onto the panel and
// answers {"t":"vack","ms":decode time}. Two frames are in flight at most (the board has room for two), so the link is
// never flooded and the frame rate settles at whichever is slower, the link or the decoder.

const videoMax = 22 * 1024 // the board lends a 23 KB tile for a frame: bigger ones are not sent (raise --q)

type videoOpts struct {
	Src     string
	FPS     int     // frames a second asked of ffmpeg
	Width   int     // frame width on the PC; the board scales it to fit the screen
	Quality int     // ffmpeg -q:v: 2 (best, biggest) .. 31 (worst, smallest)
	Secs    float64 // how much of it to send
}

type videoStats struct {
	Read       int     `json:"read"`    // frames in the clip
	Frames     int     `json:"frames"`  // shown
	Skipped    int     `json:"skipped"` // not sent: their moment had passed while the board was still drawing
	Failed     int     `json:"failed"`  // taken but not drawn (the board could not decode them)
	Dropped    int     `json:"dropped"` // too big for the board, or not acknowledged in time
	Seconds    float64 `json:"seconds"`
	FPS        float64 `json:"fps"`        // frames shown per second, end to end
	KBPerFrame float64 `json:"kbPerFrame"` // average JPEG size
	LinkKBps   float64 `json:"linkKBps"`   // what the link carried
	DecodeMs   float64 `json:"decodeMs"`   // the board's average decode + draw time
	RxMs       float64 `json:"rxMs"`       // the average time a frame takes to arrive
	SendMs     float64 `json:"sendMs"`     // average time from sending a frame to its answer
}

// vack is the board's answer for a frame: how long it took, or that it could not take or draw it.
type vack struct {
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

// ffmpegCmd builds the pipeline: yt-dlp first when the source is a URL.
func ffmpegCmd(o videoOpts) (*exec.Cmd, *exec.Cmd) {
	vf := fmt.Sprintf("fps=%d,scale=%d:-2:flags=fast_bilinear", o.FPS, o.Width)
	args := []string{"-hide_banner", "-loglevel", "error", "-i", "-", "-t", strconv.FormatFloat(o.Secs, 'f', 1, 64),
		"-vf", vf, "-an", "-f", "image2pipe", "-c:v", "mjpeg", "-q:v", strconv.Itoa(o.Quality), "-"}
	if strings.HasPrefix(o.Src, "http://") || strings.HasPrefix(o.Src, "https://") {
		dl := exec.Command("yt-dlp", "-q", "-f", "best[height<=480]/best", "-o", "-", o.Src)
		return exec.Command("ffmpeg", args...), dl
	}
	if o.Src == "test" { // ffmpeg's own moving test card: no file needed
		args = append([]string{"-f", "lavfi"}, args...)
		args[6] = "testsrc2=size=640x360:rate=30"
		return exec.Command("ffmpeg", args...), nil
	}
	args[4] = o.Src
	return exec.Command("ffmpeg", args...), nil
}

// nextJPEG reads one JPEG (SOI .. EOI) from an MJPEG stream.
func nextJPEG(r *bufio.Reader) ([]byte, error) {
	var b bytes.Buffer
	for { // find the start marker
		c, err := r.ReadByte()
		if err != nil {
			return nil, err
		}
		if c == 0xFF {
			if d, _ := r.Peek(1); len(d) == 1 && d[0] == 0xD8 {
				r.ReadByte()
				b.Write([]byte{0xFF, 0xD8})
				break
			}
		}
	}
	for { // until the end marker (in the entropy data an 0xFF is always followed by 0x00 or a restart marker)
		c, err := r.ReadByte()
		if err != nil {
			return nil, err
		}
		b.WriteByte(c)
		if c == 0xFF {
			d, err := r.ReadByte()
			if err != nil {
				return nil, err
			}
			b.WriteByte(d)
			if d == 0xD9 {
				return b.Bytes(), nil
			}
		}
	}
}

// videoPacket frames a JPEG for the board.
func videoPacket(jpg []byte) []byte {
	p := make([]byte, 4, 4+len(jpg))
	p[0] = 0x02
	var n [4]byte
	binary.LittleEndian.PutUint32(n[:], uint32(len(jpg)))
	copy(p[1:4], n[:3])
	return append(p, jpg...)
}

// streamVideo runs ffmpeg and sends its frames in real time: frame i is due i/fps after the first, an early one waits
// for its moment, and one whose moment has passed while the board was busy is skipped, so the clip lasts as long as it
// should and the board shows as many of its frames as it can draw.
func streamVideo(o videoOpts, sendRaw func([]byte) error) (videoStats, error) {
	var st videoStats
	ff, dl := ffmpegCmd(o)
	if dl != nil {
		pipe, err := dl.StdoutPipe()
		if err != nil {
			return st, err
		}
		ff.Stdin = pipe
		if err := dl.Start(); err != nil {
			return st, fmt.Errorf("yt-dlp: %w", err)
		}
		defer dl.Process.Kill()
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
	r := bufio.NewReaderSize(out, 64<<10)
	var t0 time.Time // when the first frame came out of ffmpeg (yt-dlp and ffmpeg take a while to start)
	frameDur := time.Second / time.Duration(o.FPS)
	var bytesSent, decodeSum, rxSum, sendSum float64
	missed := 0
	type flight struct {
		at   time.Time
		size int
	}
	var sent []flight
	awaitAck := func() error { // the board's answer for the oldest frame in flight
		f := sent[0]
		sent = sent[1:]
		select {
		case a := <-vacks:
			missed = 0
			if a.ms < 0 { // it could not take it (the first frame asks it to make room)
				st.Dropped++
				return nil
			}
			if a.fail {
				st.Failed++
				return nil
			}
			ms := a.ms
			st.Frames++
			bytesSent += float64(f.size)
			decodeSum += float64(ms)
			rxSum += float64(a.rx)
			sendSum += float64(time.Since(f.at).Milliseconds())
		case <-time.After(2 * time.Second):
			st.Dropped++
			if missed++; missed == 5 {
				return errors.New("the board stopped answering (an older firmware without video?)")
			}
		}
		return nil
	}
	for {
		jpg, err := nextJPEG(r)
		if err == io.EOF || errors.Is(err, io.ErrUnexpectedEOF) {
			break
		}
		if err != nil {
			return st, err
		}
		if t0.IsZero() {
			t0 = time.Now()
		}
		due := t0.Add(time.Duration(st.Read) * frameDur)
		st.Read++
		if len(jpg) > videoMax {
			st.Dropped++
			continue
		}
		if late := time.Since(due); late > frameDur {
			st.Skipped++
			continue
		} else if late < 0 {
			time.Sleep(-late)
		}
		// two frames in flight: the board holds two, and decodes one while the next arrives
		if err := sendRaw(videoPacket(jpg)); err != nil {
			return st, err
		}
		sent = append(sent, flight{time.Now(), len(jpg)})
		for len(sent) >= 2 {
			if err := awaitAck(); err != nil {
				return st, err
			}
		}
	}
	for len(sent) > 0 {
		if err := awaitAck(); err != nil {
			return st, err
		}
	}
	ff.Wait()
	if st.Frames == 0 && stderr.Len() > 0 {
		return st, fmt.Errorf("ffmpeg: %s", strings.TrimSpace(stderr.String()))
	}
	if t0.IsZero() {
		return st, errors.New("ffmpeg gave no frames")
	}
	st.Seconds = time.Since(t0).Seconds()
	if st.Frames > 0 {
		st.FPS = float64(st.Frames) / st.Seconds
		st.KBPerFrame = bytesSent / float64(st.Frames) / 1024
		st.LinkKBps = bytesSent / 1024 / st.Seconds
		st.DecodeMs = decodeSum / float64(st.Frames)
		st.RxMs = rxSum / float64(st.Frames)
		st.SendMs = sendSum / float64(st.Frames)
	}
	return st, nil
}
