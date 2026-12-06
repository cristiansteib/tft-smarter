// tft-monitor streams PC stats to the Arduino TFT dashboard over USB serial using small
// CRC-checked binary frames (see protocol.go): stats every 0.25 s, Claude/Docker every ~2 s,
// disks every ~2 s (each resent at least every 5 s).
package main

import (
	"bufio"
	"bytes"
	"encoding/json"
	"flag"
	"fmt"
	"log"
	"os"
	"os/signal"
	"runtime"
	"strconv"
	"strings"
	"sync"
	"sync/atomic"
	"syscall"
	"time"

	"go.bug.st/serial"

	"github.com/cristiansteib/tft-smarter/internal/notify"
	"github.com/cristiansteib/tft-smarter/internal/selfupdate"
	"github.com/cristiansteib/tft-smarter/internal/service"
	"github.com/cristiansteib/tft-smarter/internal/version"
)

// ema is an exponential moving average; alpha closer to 0 = smoother.
type ema struct {
	v    float64
	init bool
}

func (e *ema) add(x, alpha float64) int {
	if !e.init {
		e.v, e.init = x, true
	} else {
		e.v += alpha * (x - e.v)
	}
	return int(e.v + 0.5)
}

var wmu sync.Mutex
var byeFn atomic.Value // func(), set while a serial port is open

var (
	collectors *bg
	eng        *engine
	pan        *panel
	gpus       *gpuReader
)

func run(port serial.Port, cpuT string) error {
	idle0, tot0 := cpuTimes()
	rx0, tx0 := netBytes()
	tNet := time.Now() // when rx0/tx0 were read: the rate is bytes between two reads over the time between those same reads
	t0 := time.Now()
	var gpu gpuInfo // read on the first tick (n%4 == 1)
	var eCPU, eCPUT, eGPU, eGPUT, eGPUW ema
	var lastC []byte
	var lastCT time.Time
	snap := &snapshot{memTotal: memTotalBytes(), ncpu: runtime.NumCPU()}
	var nh netHist
	var avgDown, avgUp avgN
	en := loadEnergy()
	var uptime uint64
	mkSum := func() []byte {
		rx, tx := netBytes()
		d := 0
		if len(snap.disks) > 0 {
			d = snap.disks[0].pct
		}
		return summaryFrame(uint32(uptime), uint32(en.Wh*10+0.5), [5]int{en.PeakCPU, en.PeakGPU, en.PeakCT, en.PeakGT, en.avgCPU()}, rx/1_000_000, tx/1_000_000, d) // decimal MB
	}
	pan.name, pan.shown, pan.pending = "", map[byte]cell{}, nil
	verbose := os.Getenv("TFT_VERBOSE") != ""
	send := func(b []byte) error {
		wmu.Lock()
		defer wmu.Unlock()
		_, err := port.Write(b)
		if verbose {
			fmt.Printf("% x\n", b)
		}
		return err
	}
	// on SIGTERM (power off, reboot, service stop) tell the board, so it can start its screensaver
	byeFn.Store(func() {
		t := time.Now()
		reason := shutdownReason()
		en.save()
		for i := 0; i < 2; i++ {
			send(mkSum())
			send(byeFrame(reason, t.Hour(), t.Minute()))
		}
		wmu.Lock()
		port.Drain()
		wmu.Unlock()
	})
	// the board reports "ok=N bad=M" (frames accepted / rejected by CRC) every 5 s
	go func() {
		r := bufio.NewReader(port)
		for {
			line, err := r.ReadString('\n')
			if err != nil {
				return
			}
			if ev, ok := parseTouch(line); ok {
				queueTouch(ev)
			}
			boardLine(line)
			if verbose {
				fmt.Print("board: ", line)
			}
		}
	}()

	boardUp(time.Now())
	defer boardDown()
	tick := time.NewTicker(250 * time.Millisecond)
	defer tick.Stop()
	for n := 1; ; n++ {
		<-tick.C
		if takeFlash() {
			return errFlash
		}
		now := time.Now()
		dt := now.Sub(t0).Seconds()
		t0 = now
		if n%8 == 1 {
			snap.cl = claudeStats()
			snap.disks = disks()
			snap.psi, snap.fullMem, snap.fullIO = psi()
			snap.nvmeT = nvmeTemp()
			docker := -1
			if snap.dock.ok {
				docker = snap.dock.up
			}
			if c := claudeFrame(snap.cl, docker); !bytes.Equal(c, lastC) || now.Sub(lastCT) > 5*time.Second {
				if err := send(c); err != nil {
					return err
				}
				lastC, lastCT = c, now
			}
		}
		if n%4 == 1 { // nvidia-smi samples once a second
			gpu = gpus.get()
			gpu.util, gpu.temp = eGPU.add(float64(gpu.util), 0.5), eGPUT.add(float64(gpu.temp), 0.4)
			gpu.watts = eGPUW.add(float64(gpu.watts), 0.5)
			snap.gpuW, snap.gpuLimit = gpu.watts, gpu.limit
		}
		idle, tot := cpuTimes()
		cpu := 0
		if tot > tot0 {
			cpu = int(100*(1-float64(idle-idle0)/float64(tot-tot0)) + 0.5)
		}
		idle0, tot0 = idle, tot
		en.add(now, dt, cpu, gpu.watts)
		cpu = eCPU.add(float64(cpu), 0.5)
		rx, tx := netBytes()
		tn := time.Now()
		dtn := max(tn.Sub(tNet).Seconds(), 0.05)
		down, up := kbps(rx, rx0, dtn), kbps(tx, tx0, dtn)
		rx0, tx0, tNet = rx, tx, tn
		nh.update(now, rx, tx)
		snap.downAvg, snap.upAvg = int(avgDown.add(float64(down))), int(avgUp.add(float64(up)))
		snap.netRx, snap.netTx = rx, tx
		snap.netRxH, snap.netTxH = nh.hour(rx, tx)
		temp := 0
		if cpuT != "" {
			t, _ := strconv.Atoi(strings.TrimSpace(readFile(cpuT)))
			temp = eCPUT.add(float64(t)/1000, 0.15)
		}
		upS, _, _ := strings.Cut(readFile("/proc/uptime"), ".")
		uptime, _ = strconv.ParseUint(upS, 10, 32)
		mem := readMem()
		ram, swap := mem.ram, mem.swap
		snap.ramUsed, snap.swapUsed, snap.swapTotal = mem.ramUsed, mem.swapUsed, mem.swapTotal
		load := loadAvg()
		snap.cpu, snap.ram, snap.swap, snap.cpuT = cpu, ram, swap, temp
		snap.gpu, snap.gpuT, snap.vram, snap.load = gpu.util, gpu.temp, gpu.vram, load
		en.sample(cpu, gpu.util, temp, gpu.temp)
		snap.dock, snap.top, snap.latency, snap.latFails = collectors.get()
		if err := send(statsFrame(cpu, ram, swap, temp, gpu.util, gpu.temp, gpu.vram, down, up,
			uint32(uptime), now.Hour(), now.Minute(), load, snap.ncpu, gpu.watts, gpu.limit)); err != nil {
			return err
		}
		if n%4 == 0 {
			eng.eval(snap, now)
		}
		if n%120 == 8 { // the screensaver summary, refreshed every 30 s
			if err := send(mkSum()); err != nil {
				return err
			}
		}
		for _, f := range pan.tick(now, snap, eng) {
			if err := send(f); err != nil {
				return err
			}
		}
		latest.Store(pan.doc(snap, eng, down, up, uint32(uptime), now))
		if n%4 == 0 {
			boardCheck()
		}
	}
}

// unit is this daemon as a systemd user service (install / uninstall).
var unit = service.Unit{Name: "tft-monitor.service", Description: "Arduino TFT PC status monitor"}

func main() {
	portName := flag.String("port", "/dev/ttyACM0", "serial port of the Arduino")
	hexPath := flag.String("hex", "", "flash: the firmware .hex to write (default: the firmware of this release)")
	fwSince := flag.String("firmware-since", "", "compat: the oldest release with this firmware")
	espSince := flag.String("esp-since", "", "compat: the oldest release with this ESP32 firmware")
	autoUpd := flag.Bool("auto-update", true, "keep a released build on the latest release (also off with "+selfupdate.OptOutEnv+"=1)")
	shared := flag.Bool("shared", true, "also take notices from other users of this machine (abstract socket "+notify.SharedSocket+")")
	cmd := ""
	if len(os.Args) > 1 && !strings.HasPrefix(os.Args[1], "-") {
		cmd = os.Args[1]
		os.Args = append(os.Args[:1:1], os.Args[2:]...)
	}
	flag.Parse()
	if cmd == "" && flag.NArg() > 0 { // flags first: tft-monitor -port X flash
		cmd = flag.Arg(0)
	}
	switch cmd {
	case "install":
		if err := unit.Install("-port", *portName); err != nil {
			log.Fatal(err)
		}
		return
	case "uninstall":
		if err := unit.Uninstall(); err != nil {
			log.Fatal(err)
		}
		return
	case "notify":
		log.Fatal("notifications moved to tft-notify: tft-notify -l warn \"build finished\" (tft-notify --help)")
	case "version":
		fmt.Println("tft-monitor", version.Get(), "- firmware protocols", version.MinProto, "to", version.Proto, "- api", version.API)
		return
	case "compat": // what the release pipeline publishes as compat.json
		b, _ := json.Marshal(selfupdate.Compat{Proto: version.Proto, MinProto: version.MinProto, API: version.API, FirmwareSince: strings.TrimPrefix(*fwSince, "v"),
			ESPProto: version.ESPProto, ESPSince: strings.TrimPrefix(*espSince, "v")})
		fmt.Println(string(b))
		return
	case "flash":
		if err := cmdFlash(*portName, *hexPath); err != nil {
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
		fmt.Println("updated to", to, "- restart the service to run it: systemctl --user restart tft-monitor")
		return
	case "":
	default:
		log.Fatalf("unknown command %q (use: install, uninstall, version, self-update, flash)", cmd)
	}
	closeInheritedTTYs()
	cpuT := cpuTempFile()
	collectors, eng, pan, gpus = startCollectors(), newEngine(), newPanel(), startGPU()
	loadCfg()
	listenCtl(eng, *shared)
	autoUpdate(*autoUpd)
	sigCh := make(chan os.Signal, 1)
	signal.Notify(sigCh, syscall.SIGTERM, syscall.SIGINT)
	go func() {
		<-sigCh
		if f, ok := byeFn.Load().(func()); ok {
			f()
		}
		os.Exit(0)
	}()
	bw := bufio.NewWriter(os.Stderr)
	defer bw.Flush()
	for {
		p, err := serial.Open(*portName, &serial.Mode{BaudRate: 115200})
		if err == nil {
			time.Sleep(2500 * time.Millisecond) // the board resets when the port opens
			err = run(p, cpuT)
			p.Close()
		}
		disconnected()
		if runFlash(*portName) {
			continue
		}
		log.Printf("serial error: %v - retrying", err)
		time.Sleep(2 * time.Second)
	}
}
