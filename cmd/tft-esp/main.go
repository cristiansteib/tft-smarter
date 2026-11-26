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
	"time"

	"github.com/cristiansteib/tft-smarter/internal/notify"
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

func main() {
	port := flag.String("port", "auto", "the board: auto (tft-esp.local over WiFi, else a USB ESP32), tcp://host[:7777], host[:port] or a serial device")
	zones := flag.String("zones", zoneList, "the Clock screen's world page: up to 4 time zones, \"local\" is this machine's")
	bright := flag.Int("bright", 0, "screen brightness 10-100 %, sent when the board connects (0 = leave it as the board has it)")
	shared := flag.Bool("shared", true, "also take notices from other users of this machine (abstract socket @tft-esp)")
	cmd := ""
	if len(os.Args) > 1 && os.Args[1] != "" && os.Args[1][0] != '-' {
		cmd = os.Args[1]
		os.Args = append(os.Args[:1:1], os.Args[2:]...)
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
	case "screen", "bright":
		if flag.NArg() < 1 {
			log.Fatalf("usage: tft-esp %s %s", cmd, map[string]string{"screen": "home|cores|memory|gpu|network|disks|claude|PAGE-ID", "bright": "10-100"}[cmd])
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
		log.Fatalf("unknown command %q (use: install, uninstall, status, screen, bright, shot, version)", cmd)
	}

	slowC, gpuR = sysstat.StartCollectors(), sysstat.StartGPU()
	startBright, zoneList = *bright, *zones
	listen(*shared)
	for {
		w, how, err := open(*port)
		if err == nil {
			log.Printf("connected: %s", how)
			err = session(w, how)
			w.Close()
		}
		log.Printf("link: %v - retrying", err)
		time.Sleep(2 * time.Second)
	}
}

// boardProto is the version of the board protocol this agent speaks.
const boardProto = 1
