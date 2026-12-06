package main

import (
	"context"
	"errors"
	"fmt"
	"log"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"time"

	"github.com/cristiansteib/tft-smarter/internal/espflash"
	"github.com/cristiansteib/tft-smarter/internal/notify"
	"github.com/cristiansteib/tft-smarter/internal/selfupdate"
	"github.com/cristiansteib/tft-smarter/internal/version"
)

// ---- flashing the board's firmware from the daemon, which owns the serial port ----
//
// A job is handed to the main loop, which lets go of the board (the session ends), flashes over USB, and connects
// again: the board then says hello with its new version like after any reset. Over WiFi the flash still goes over
// the USB cable: the ROM bootloader only speaks serial.

type flashJob struct {
	parts []espflash.Part
	what  string // for the log: which firmware
	done  chan error
}

var (
	flashCh  = make(chan *flashJob)
	pending  *flashJob // taken from flashCh by the session or the idle wait, run once the link is closed
	flashMu  sync.Mutex
	flashSay string // progress, for `status`
	// flashPort is where the board is on USB ("" = look for it); set from -port when that names a serial device.
	flashPort string
)

var errFlash = errors.New("letting go of the board to flash it")

// usbPort is the board's USB serial device.
func usbPort() (string, error) {
	if flashPort != "" {
		return flashPort, nil
	}
	if d := usbBoard(); d != "" {
		return d, nil
	}
	return "", errors.New("no ESP32 on USB: plug it in (flashing needs the cable, WiFi is not enough)")
}

// runFlash flashes the pending job, if any, with the link closed; true when there was one.
func runFlash() bool {
	j := pending
	if j == nil {
		return false
	}
	pending = nil
	port, err := usbPort()
	if err != nil {
		j.done <- err
		return true
	}
	log.Printf("flash: writing %s (%s) to %s", j.what, espflash.Size(j.parts), port)
	last := ""
	err = espflash.Flash(port, j.parts, func(phase string, done float64) {
		s := fmt.Sprintf("%s %d%%", phase, int(done*100))
		if s != last && (int(done*100)%10 == 0 || phase != "writing") {
			last = s
			flashMu.Lock()
			flashSay = s
			flashMu.Unlock()
		}
	})
	flashMu.Lock()
	flashSay = ""
	flashMu.Unlock()
	if err != nil {
		log.Printf("flash: %v", err)
	} else {
		log.Printf("flash: done")
	}
	j.done <- err
	time.Sleep(3 * time.Second) // the board boots; connecting too soon only resets it again
	return true
}

// idle waits d for the next try at the board, and flashes when asked to meanwhile (a blank or broken board has no
// session to take the job).
func idle(d time.Duration) {
	select {
	case j := <-flashCh:
		pending = j
		runFlash()
	case <-time.After(d):
	}
}

// requestFlash asks the main loop to flash parts and waits for it.
func requestFlash(parts []espflash.Part, what string) error {
	j := &flashJob{parts: parts, what: what, done: make(chan error, 1)}
	select {
	case flashCh <- j:
	case <-time.After(10 * time.Second):
		return errors.New("the daemon is busy (a video?): try again")
	}
	select {
	case err := <-j.done:
		return err
	case <-time.After(5 * time.Minute):
		return errors.New("flashing did not finish")
	}
}

// releaseImage is the ESP32 firmware of this daemon's own release (what it was built and tested with).
func releaseImage(ctx context.Context) ([]byte, selfupdate.Compat, error) {
	v := version.Get()
	if !version.Released(v) {
		return nil, selfupdate.Compat{}, fmt.Errorf("this tft-esp is a build from source (%s) and has no release firmware: give -bin FILE", v)
	}
	rel, err := selfupdate.ByTag(ctx, v)
	if err != nil {
		return nil, selfupdate.Compat{}, err
	}
	c, _ := selfupdate.Compatibility(ctx, rel)
	img, err := selfupdate.Fetch(ctx, rel, selfupdate.ESPImageAsset)
	return img, c, err
}

// flashFile flashes the image at path, or this release's firmware when path is "". full also writes the bootloader
// and the partition table (a blank board needs them; an update does not).
func flashFile(path string, full bool) error {
	ctx, cancel := context.WithTimeout(context.Background(), time.Minute)
	defer cancel()
	var img []byte
	var err error
	what := path
	if path == "" {
		what = "the firmware of v" + version.Get()
		img, _, err = releaseImage(ctx)
	} else {
		img, err = os.ReadFile(path)
	}
	if err != nil {
		return err
	}
	parts, err := espflash.Split(img, full)
	if err != nil {
		return err
	}
	return requestFlash(parts, what)
}

// autoFlashed: each firmware version is looked at once per run.
var autoFlashed sync.Map

// autoFlash keeps the board on the firmware of this release, for a released daemon that updates itself: it flashes
// when the board's firmware cannot be driven or is from before this release's last firmware change; never over a
// build from source (somebody is working on it), and at most once per firmware per run. Called by the session once
// the board has said hello.
func autoFlash() {
	b := boardNow()
	if !updateState().Auto || !b.Connected || b.FW == "" || !version.Released(b.FW) {
		return
	}
	if _, done := autoFlashed.LoadOrStore(b.FW, true); done {
		return
	}
	go func() {
		ctx, cancel := context.WithTimeout(context.Background(), time.Minute)
		defer cancel()
		img, c, err := releaseImage(ctx)
		if err != nil {
			log.Printf("flash: no release firmware: %v", err)
			return
		}
		if !needFlash(b.FW, b.Proto, c) {
			return
		}
		parts, err := espflash.Split(img, false)
		if err != nil {
			log.Printf("flash: release firmware: %v", err)
			return
		}
		if _, err := usbPort(); err != nil {
			log.Printf("flash: the board runs v%s, this release wants a newer one, and %v", b.FW, err)
			autoFlashed.Delete(b.FW) // try again when the cable is in
			return
		}
		ttl := 120
		inbox.Add(notify.Message{ID: "tft-flash", Level: "info", Source: "tft-esp", TTL: &ttl,
			Title: "Updating the screen", Body: fmt.Sprintf("Firmware %s -> v%s. Back in about 30 s.", b.FW, version.Get())}, time.Now())
		time.Sleep(2 * time.Second) // long enough to be read
		if err := requestFlash(parts, "v"+version.Get()+" (automatic)"); err != nil {
			ttl := 0
			inbox.Add(notify.Message{ID: "tft-flash", Level: "error", Source: "tft-esp", TTL: &ttl,
				Title: "Firmware update failed", Body: err.Error(), Action: "Run: tft-esp flash"}, time.Now())
			return
		}
		inbox.Dismiss("tft-flash", false, "tft-esp", time.Now())
	}()
}

// needFlash: the board's firmware cannot be driven by this daemon (and is older: newer firmware wants a newer
// daemon, not a downgrade), or it is a release older than the one this daemon's firmware was last changed in.
func needFlash(fw string, proto int, c selfupdate.Compat) bool {
	if !version.Released(fw) {
		return false
	}
	if proto != 0 && proto < boardProto {
		return true
	}
	return c.ESPSince != "" && version.Newer(c.ESPSince, fw)
}

// cmdFlash is `tft-esp flash [-full] [-bin FILE]`: through the running daemon when there is one (it owns the
// port), else straight to the port.
func cmdFlash(binPath string, full bool) error {
	if binPath != "" {
		abs, err := filepath.Abs(binPath)
		if err != nil {
			return err
		}
		binPath = abs
	}
	id := ""
	if full {
		id = "full"
	}
	err := notify.CallDaemon("tft-esp", notify.Request{Cmd: "flash", Path: binPath, ID: id}, nil, 6*time.Minute)
	if err == nil {
		fmt.Println("flashed (through the running tft-esp)")
		return nil
	}
	if !errors.Is(err, notify.ErrNotRunning) || strings.Contains(err.Error(), "not allowed") {
		return err
	}
	var img []byte
	if binPath == "" {
		ctx, cancel := context.WithTimeout(context.Background(), time.Minute)
		defer cancel()
		img, _, err = releaseImage(ctx)
	} else {
		img, err = os.ReadFile(binPath)
	}
	if err != nil {
		return err
	}
	parts, err := espflash.Split(img, full)
	if err != nil {
		return err
	}
	port, err := usbPort()
	if err != nil {
		return err
	}
	fmt.Printf("flashing %s to %s\n", espflash.Size(parts), port)
	err = espflash.Flash(port, parts, func(phase string, done float64) {
		fmt.Printf("\r%-10s %3d%%", phase, int(done*100))
	})
	fmt.Println()
	return err
}

func flashProgress() string {
	flashMu.Lock()
	defer flashMu.Unlock()
	return flashSay
}
