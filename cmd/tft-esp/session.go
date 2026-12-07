package main

import (
	"bufio"
	"encoding/json"
	"fmt"
	"log"
	"math"
	"os"
	"strings"
	"sync"
	"time"

	"github.com/cristiansteib/tft-smarter/internal/sysstat"
	"github.com/cristiansteib/tft-smarter/internal/version"
)

// boardState is what the board last said about itself, for `tft-esp status` and `tft-notify`'s daemons.
type boardState struct {
	Connected bool      `json:"connected"`
	Link      string    `json:"link,omitempty"` // "wifi 192.168.0.40:7777" or "usb /dev/ttyUSB0"
	FW        string    `json:"fw,omitempty"`
	Proto     int       `json:"proto,omitempty"`
	FPS       int       `json:"fps"`   // frames the board painted in the last second
	Loops     int       `json:"loops"` // passes of its render loop (at most 60 a second)
	Busy      int       `json:"busy"`  // % of the time it spent painting
	Worst     int       `json:"worst"` // its slowest frame, ms
	Heap      int       `json:"heap,omitempty"`
	Block     int       `json:"block,omitempty"` // the largest free block on the board's heap
	RSSI      int       `json:"rssi,omitempty"`
	Seen      time.Time `json:"seen,omitempty"`
}

var (
	bmu   sync.Mutex
	board boardState
)

func boardNow() boardState {
	bmu.Lock()
	defer bmu.Unlock()
	return board
}

// toBoard hands one message to the running session (false when no board is connected).
var outbox = make(chan any, 8)

func toBoard(v any) bool {
	if !boardNow().Connected {
		return false
	}
	select {
	case outbox <- v:
		return true
	case <-time.After(time.Second):
		return false
	}
}

// zoneList is the -zones flag: the time zones of the Clock screen's world page.
var zoneList = "local,America/Argentina/Buenos_Aires"

// startBright is the -bright flag: sent to the board on every connection (0 = none).
var startBright int

// collectors are started once and shared by every session.
var (
	slowC *sysstat.Collectors
	gpuR  *sysstat.GPUReader
	aiR   *sysstat.AIWatcher
)

// session runs one connection to the board until it breaks: it streams the metrics, the slower data, the notices and
// the pages, and answers what the board reports (buttons, dismissals).
func session(w wire, how string) error {
	var wmu sync.Mutex
	send := func(v any) error {
		wmu.Lock()
		defer wmu.Unlock()
		_, err := w.Write(line(v))
		return err
	}
	sendRaw := func(b []byte) error { // a video frame: one write, so no line can land in the middle of it
		wmu.Lock()
		defer wmu.Unlock()
		_, err := w.Write(b)
		return err
	}
	bmu.Lock()
	board = boardState{Connected: true, Link: how}
	bmu.Unlock()
	defer func() {
		bmu.Lock()
		board.Connected = false
		bmu.Unlock()
	}()

	started := time.Now()
	resend := make(chan struct{}, 1) // the board (re)started: send it everything again
	errc := make(chan error, 1)
	go func() { errc <- readBoard(w, resend) }()

	host, _ := os.Hostname()
	hello := map[string]any{"t": "hi", "agent": "tft-esp", "ver": version.Get(), "host": host}
	if err := send(hello); err != nil {
		return err
	}
	if startBright > 0 {
		if err := send(map[string]any{"t": "cfg", "bright": startBright}); err != nil {
			return err
		}
	}

	// Over WiFi, four lines a second instead of ten: a weak signal loses packets, and the board's network stack keeps
	// what arrives out of order in memory until the gap is filled; less traffic keeps that small. The board glides
	// between samples either way.
	period := 100 * time.Millisecond
	if strings.HasPrefix(how, "wifi") {
		period = 250 * time.Millisecond
	}
	slowEvery := int(2 * time.Second / period)
	tick := time.NewTicker(period)
	defer tick.Stop()
	cpuI, cpuT := sysstat.CPUTimes()
	coreI, coreT := sysstat.CoreTimes()
	dsk := newDiskLive()
	dnW, upW := rateWindow{span: time.Second}, rateWindow{span: time.Second} // network: bits/s over the last second
	tempFile := sysstat.CPUTempFile()
	var cpuE float64 // a light smoothing: the board glides between samples, this only takes the jitter out
	var sentN, sentP uint64 = ^uint64(0), ^uint64(0)
	var lastFull time.Time
	for n := 0; ; n++ {
		select {
		case err := <-errc:
			return err
		case <-resend: // it restarted (opening USB resets it): everything again, our hello first
			sentN, sentP, n = ^uint64(0), ^uint64(0), 0
			if err := send(hello); err != nil {
				return err
			}
		case j := <-flashCh: // asked to flash: let go of the board
			pending = j
			return errFlash
		case j := <-videoReq: // streams beside the metrics; the job answers when it is done
			go func() {
				st, err := streamVideo(j.opts, sendRaw)
				j.res <- videoResult{st, err}
			}()
			continue
		case v := <-outbox:
			if err := send(v); err != nil {
				return err
			}
			continue
		case j := <-shotReq:
			shotMu.Lock()
			shotCur = j
			shotMu.Unlock()
			if err := send(map[string]string{"t": "shot"}); err != nil {
				return err
			}
			continue
		case <-tick.C:
		}
		now := time.Now()
		// The board says hello every 5 s. Silence means the link is dead even though it looks open: something else
		// opened the port (ModemManager probes serial ports when it restarts, which resets the board and changes the
		// port's speed), or the network stalled. Reopening it is the cure.
		bmu.Lock()
		last := board.Seen
		bmu.Unlock()
		if last.Before(started) {
			last = started
		}
		if now.Sub(last) > boardQuiet {
			return fmt.Errorf("the board said nothing for %s", boardQuiet)
		}
		if videoOn.Load() { // a video has the link and the screen: the metrics would only slow it
			continue
		}

		// live metrics, every tick
		i, t := sysstat.CPUTimes()
		cpu := sysstat.Busy(cpuI, cpuT, i, t)
		cpuI, cpuT = i, t
		ci, ct := sysstat.CoreTimes()
		cores := make([]int, len(ci))
		for k := range ci {
			if k < len(coreI) {
				cores[k] = int(sysstat.Busy(coreI[k], coreT[k], ci[k], ct[k]) + 0.5)
			}
		}
		coreI, coreT = ci, ct
		rx, tx := sysstat.NetBytes()
		dr, dw, db := dsk.read(now)
		dn, up := 8*dnW.add(now, rx), 8*upW.add(now, tx)
		if n == 0 {
			cpuE = cpu
		}
		cpuE += 0.5 * (cpu - cpuE)
		cpuLast.Store(math.Float64bits(cpuE))
		mem := sysstat.ReadMem()
		g := gpuR.Get()
		la := sysstat.LoadAvg()
		var temp int
		if tempFile != "" {
			temp = atoi(sysstat.ReadFile(tempFile)) / 1000
		}
		upS, _, _ := strings.Cut(sysstat.ReadFile("/proc/uptime"), ".")
		m := metricsMsg{T: "m", CPU: f1(cpuE), Cores: cores, RAM: f1(memPct(mem)), Swap: mem.Swap, CT: temp,
			GPU: g.Util, GT: g.Temp, VRAM: g.VRAM, GW: g.Watts, GL: g.Limit, Dn: int64(dn), Up: int64(up),
			Load: [3]f1{f1(float64(la[0]) / 100), f1(float64(la[1]) / 100), f1(float64(la[2]) / 100)},
			Time: now.Format("15:04:05"), Upt: uint64(atoi(upS)), DR: dr, DW: dw, DB: db}
		if err := send(m); err != nil {
			return err
		}

		// slower data, every 2 s
		if n%slowEvery == 0 {
			if err := send(slowData()); err != nil {
				return err
			}
		}

		// notices and pages: when they change, and every 10 s anyway (a time left to show, a board that missed one)
		full := now.Sub(lastFull) > 10*time.Second
		if gn := inbox.Gen(); gn != sentN || full {
			act, _ := inbox.List(now)
			list := []noteMsg{}
			for _, x := range act[:min(len(act), 5)] {
				list = append(list, toNote(x, now))
			}
			if err := send(fitList("n", list)); err != nil {
				return err
			}
			sentN = gn
		}
		if ps, gp := pages.list(now); gp != sentP || full {
			list := []pageMsg{}
			for _, p := range ps {
				list = append(list, toPage(p))
			}
			if err := send(fitList("p", list)); err != nil {
				return err
			}
			sentP = gp
		}
		if full {
			lastFull = now
		}
	}
}

// boardQuiet is how long the board may say nothing before the link counts as dead: four of its hellos.
const boardQuiet = 20 * time.Second

// readBoard handles what the board sends until the link breaks.
func readBoard(w wire, resend chan<- struct{}) error {
	sc := bufio.NewScanner(w)
	sc.Buffer(make([]byte, 64<<10), 64<<10) // screenshot lines are ~8 KB
	var lastUp int64 = -1
	for sc.Scan() {
		b := sc.Bytes()
		if len(b) == 0 || b[0] != '{' {
			if *verbose {
				log.Printf("board: %s", b) // boot log, WIFI replies
			}
			continue
		}
		var m boardMsg
		if json.Unmarshal(b, &m) != nil {
			continue
		}
		now := time.Now()
		switch m.T {
		case "hi":
			bmu.Lock()
			board.FW, board.Proto, board.FPS, board.Loops, board.Busy, board.Worst, board.Heap, board.Block, board.RSSI, board.Seen = m.FW, m.Proto, m.FPS, m.Loops, m.Busy, m.Worst, m.Heap, m.Block, m.RSSI, now
			bmu.Unlock()
			if lastUp < 0 && m.FW != "" {
				autoFlash()
			}
			if lastUp < 0 || m.Up < lastUp { // first word from it, or it restarted (USB keeps the link through a reset)
				select {
				case resend <- struct{}{}:
				default:
				}
			}
			lastUp = m.Up
		case "btn":
			if inbox.Answer(m.ID, m.B, "touch", now) {
				log.Printf("notice %s: %q tapped", m.ID, m.B)
			}
		case "dis":
			inbox.Dismiss(m.ID, m.All, "touch", now)
		case "shot":
			shotPart(m)
		case "vack":
			select {
			case vacks <- vack{m.Seq, m.MS, m.RX, m.Fail}:
			default:
			}
		}
	}
	if err := sc.Err(); err != nil {
		return err
	}
	return errLinkClosed
}
