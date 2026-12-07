// tft-esp drives the ESP32 screen: it streams the PC's metrics as JSON lines (firmware/esp32/PROTOCOL.md) over WiFi
// or USB, ten times a second, and serves the same control socket contract as tft-monitor, so tft-notify reaches both
// screens. On top of that it takes what only the ESP32 can show: icons, charts, buttons answered back to the sender
// (tft-notify wait) and custom pages (tft-notify page).
package main

import (
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"log"
	"os"
	"path/filepath"
	"strings"
	"time"

	"github.com/cristiansteib/tft-smarter/internal/notify"
	"github.com/cristiansteib/tft-smarter/internal/selfupdate"
	"github.com/cristiansteib/tft-smarter/internal/service"
	"github.com/cristiansteib/tft-smarter/internal/sysstat"
	"github.com/cristiansteib/tft-smarter/internal/version"
)

var (
	inbox   = &notify.Inbox{}
	pages   = newPageStore()
	verbose = flag.Bool("v", false, "log what the board prints")

	errLinkClosed = errors.New("the board closed the link")
)

// unit is this daemon as a systemd user service (install / uninstall).
var unit = service.Unit{Name: "tft-esp.service", Description: "ESP32 TFT PC status screen (tft-esp)"}

// feedUnit is the feeder as a systemd user service, in each other account of the machine (feed install).
var feedUnit = service.Unit{Name: "tft-esp-feed.service", Description: "Sends this account's coding agents and Claude usage to the ESP32 screen (tft-esp feed)"}

func main() {
	port := flag.String("port", "auto", "the board: auto (tft-esp.local over WiFi, else a USB ESP32), tcp://host[:7777], host[:port] or a serial device")
	zones := flag.String("zones", zoneList, "the Clock screen's world page: up to 4 time zones, \"local\" is this machine's")
	bright := flag.Int("bright", 0, "screen brightness 10-100 %, sent when the board connects (0 = leave it as the board has it)")
	autoUpd := flag.Bool("auto-update", true, "keep a released build on the latest release, and its board on that release's firmware (also off with "+selfupdate.OptOutEnv+"=1)")
	full := flag.Bool("full", false, "flash: also write the bootloader and the partition table (a blank board)")
	binPath := flag.String("bin", "", "flash: an image to write (PlatformIO's firmware.bin, or a release's esp32.bin); default: this release's firmware")
	shared := flag.Bool("shared", true, "also take notices from other users of this machine (abstract socket @tft-esp)")
	cmd := ""
	if len(os.Args) > 1 && os.Args[1] != "" && os.Args[1][0] != '-' {
		cmd = os.Args[1]
		os.Args = append(os.Args[:1:1], os.Args[2:]...)
	}
	if cmd == "video" {
		videoCmd(os.Args[1:])
		return
	}
	flag.Parse()
	switch cmd {
	case "install":
		if err := unit.Install("-port", *port); err != nil {
			log.Fatal(err)
		}
		return
	case "uninstall":
		if err := unit.Uninstall(); err != nil {
			log.Fatal(err)
		}
		return
	case "feed": // tft-esp feed [install|uninstall]: this account's context, to the daemon another account runs
		switch flag.Arg(0) {
		case "install":
			if err := feedUnit.Install("feed"); err != nil {
				log.Fatal(err)
			}
		case "uninstall":
			if err := feedUnit.Uninstall(); err != nil {
				log.Fatal(err)
			}
		case "":
			feedLoop()
		default:
			log.Fatal("usage: tft-esp feed [install|uninstall]")
		}
		return
	case "flash":
		flashPort = serialTarget(*port)
		if err := cmdFlash(*binPath, *full); err != nil {
			log.Fatal(err)
		}
		return
	case "self-update":
		to, err := updateSelf()
		if err != nil {
			log.Fatal(err)
		}
		if to == "" {
			fmt.Println(updateState().Status)
			return
		}
		fmt.Println("updated to", to, "- restart the service to run it: systemctl --user restart tft-esp")
		return
	case "version":
		fmt.Println("tft-esp", version.Get(), "- board protocol", boardProto)
		return
	case "shot":
		path := "tft-esp-shot.png"
		if flag.NArg() > 0 {
			path = flag.Arg(0)
		}
		abs, _ := filepath.Abs(path)
		var r map[string]any
		if err := notify.CallDaemon("tft-esp", notify.Request{Cmd: "shot", Path: abs}, &r, 2*time.Minute); err != nil {
			log.Fatal(err)
		}
		fmt.Println(abs)
		return
	case "touch": // tft-esp touch tap X Y | long X Y | swipe X Y DX DY
		if err := notify.CallDaemon("tft-esp", notify.Request{Cmd: "touch", ID: strings.Join(flag.Args(), " ")}, nil, 3*time.Second); err != nil {
			log.Fatal(err)
		}
		return
	case "pin": // tft-esp pin [on|off]: nothing moves the board's screen by itself (toggles without an argument)
		arg := flag.Arg(0)
		if arg != "" && arg != "on" && arg != "off" {
			log.Fatal("usage: tft-esp pin [on|off]")
		}
		if err := notify.CallDaemon("tft-esp", notify.Request{Cmd: "screen", ID: "!pin" + arg}, nil, 3*time.Second); err != nil {
			log.Fatal(err)
		}
		return
	case "screen", "bright":
		if flag.NArg() < 1 {
			log.Fatalf("usage: tft-esp %s %s", cmd, map[string]string{"screen": "home|insight|cores|memory|gpu|ai|network|disks|docker|claude|agents|clock|settings|PAGE-ID", "bright": "10-100"}[cmd])
		}
		if err := notify.CallDaemon("tft-esp", notify.Request{Cmd: cmd, ID: flag.Arg(0)}, nil, 3*time.Second); err != nil {
			log.Fatal(err)
		}
		return
	case "status":
		var st map[string]any
		if err := notify.CallDaemon("tft-esp", notify.Request{Cmd: "state"}, &st, 3*time.Second); err != nil {
			log.Fatal(err)
		}
		b, _ := json.MarshalIndent(st, "", "  ")
		fmt.Println(string(b))
		return
	case "":
	default:
		log.Fatalf("unknown command %q (use: install, uninstall, flash, self-update, feed, status, screen, pin, bright, touch, shot, video, version)", cmd)
	}

	closeInheritedTTYs()
	flashPort = serialTarget(*port)
	autoUpdate(*autoUpd)
	slowC, gpuR, aiR = sysstat.StartCollectors(), sysstat.StartGPU(), sysstat.StartAI()
	ioR = sysstat.StartIO(slowC.DockerNames)
	startBright, zoneList = *bright, *zones
	listen(*shared)
	go watchCtx()
	for {
		w, how, err := open(*port)
		if err == nil {
			log.Printf("connected: %s", how)
			err = session(w, how)
			w.Close()
		}
		if runFlash() { // asked to flash: the link is closed now
			continue
		}
		log.Printf("link: %v - retrying", err)
		idle(2 * time.Second)
	}
}

// boardProto is the version of the board protocol this agent speaks.
const boardProto = version.ESPProto

// videoCmd: tft-esp video [--fps N] [--width W] [--q Q] [--delta] [--kbps K] [--secs S] SOURCE (a file, a URL, or "test").
func videoCmd(args []string) {
	fs := flag.NewFlagSet("video", flag.ExitOnError)
	o := videoOpts{}
	fs.IntVar(&o.FPS, "fps", 30, "frames a second, in real time")
	fs.IntVar(&o.Width, "width", 240, "picture width, a multiple of 16: up to 240 is drawn doubled (fast), up to 480 as is (sharp)")
	fs.IntVar(&o.Quality, "q", 70, "JPEG quality: 1 (smallest) .. 100 (best); whole frames go down from it when they do not fit")
	fs.BoolVar(&o.Delta, "delta", false, "send only the tiles that changed: faster on calm pictures (screens, slides), squares on busy ones")
	fs.IntVar(&o.KBps, "kbps", 78, "what the link carries, KB/s (USB: about 80): each frame gets kbps/fps")
	fs.Float64Var(&o.Secs, "secs", 20, "how much of it to play")
	fs.Usage = func() {
		fmt.Fprintln(fs.Output(), "usage: tft-esp video [flags] FILE | URL | test")
		fs.PrintDefaults()
	}
	fs.Parse(args)
	if fs.NArg() != 1 || o.FPS < 1 || o.FPS > 60 || o.Width < 32 || o.Width > 480 || o.Width%16 != 0 ||
		o.Quality < 1 || o.Quality > 100 || o.KBps < 4 {
		fs.Usage()
		os.Exit(2)
	}
	o.Src = fs.Arg(0)
	if !strings.Contains(o.Src, "://") && o.Src != "test" {
		o.Src, _ = filepath.Abs(o.Src) // the daemon runs ffmpeg, from its own directory
	}
	var st videoStats
	if err := notify.CallDaemon("tft-esp", espRequest{Request: notify.Request{Cmd: "video"}, Video: &o}, &st, time.Duration(o.Secs*3+60)*time.Second); err != nil {
		log.Fatal(err)
	}
	fmt.Printf("%d of %d frames on screen in %.1f s: %.1f fps (%d skipped; packets: %d refused, %d lost, %d not drawn)\n",
		st.Frames, st.Read, st.Seconds, st.FPS, st.Skipped, st.Refused, st.Lost, st.Failed)
	fmt.Printf("%d updates of %.0f tiles, %.2f KB each; link %.0f KB/s; an update arrives in %.0f ms, is drawn in %.0f ms, answered after %.0f ms\n",
		st.Updates, st.Tiles, st.KBPerFrame, st.LinkKBps, st.RxMs, st.DecodeMs, st.SendMs)
}

// serialTarget is the -port when it names a serial device (the one a flash goes to), else "" (look for the board).
func serialTarget(port string) string {
	if kind, addr := target(port); kind == "serial" {
		return addr
	}
	return ""
}
