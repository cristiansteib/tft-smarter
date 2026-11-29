// Package sysstat reads what the PC is doing: CPU, memory, temperatures, GPU, network, disks, processes, Docker and
// Claude Code usage. Both board agents (tft-monitor for the Mega, tft-esp for the ESP32) collect through it.
package sysstat

import (
	"bufio"
	"os"
	"os/exec"
	"path/filepath"
	"sort"
	"strconv"
	"strings"
	"sync"
	"syscall"
	"time"
)

func ReadFile(p string) string { b, _ := os.ReadFile(p); return string(b) }

func CPUTimes() (idle, total uint64) {
	line, _, _ := strings.Cut(ReadFile("/proc/stat"), "\n")
	for i, f := range strings.Fields(line)[1:] {
		v, _ := strconv.ParseUint(f, 10, 64)
		total += v
		if i == 3 || i == 4 {
			idle += v
		}
	}
	return
}

type Mem struct {
	RAM, Swap                    int     // percent in use
	RAMUsed, SwapUsed, SwapTotal float64 // bytes
}

// ReadMem reads /proc/meminfo once: RAM and swap in use, in percent and in bytes.
func ReadMem() (m Mem) {
	var total, avail, swTotal, swFree float64
	for _, l := range strings.Split(ReadFile("/proc/meminfo"), "\n") {
		k, rest, _ := strings.Cut(l, ":")
		var dst *float64
		switch k {
		case "MemTotal":
			dst = &total
		case "MemAvailable":
			dst = &avail
		case "SwapTotal":
			dst = &swTotal
		case "SwapFree":
			dst = &swFree
		default:
			continue
		}
		if f := strings.Fields(rest); len(f) > 0 {
			*dst, _ = strconv.ParseFloat(f[0], 64)
		}
	}
	if total > 0 {
		m.RAM = int(100*(total-avail)/total + 0.5)
	}
	if swTotal > 0 {
		m.Swap = int(100*(swTotal-swFree)/swTotal + 0.5)
	}
	m.RAMUsed, m.SwapUsed, m.SwapTotal = (total-avail)*1024, (swTotal-swFree)*1024, swTotal*1024
	return m
}

// LoadAvg returns the 1/5/15 minute load averages times 100.
func LoadAvg() (l [3]int) {
	f := strings.Fields(ReadFile("/proc/loadavg"))
	for i := 0; i < 3 && i < len(f); i++ {
		v, _ := strconv.ParseFloat(f[i], 64)
		l[i] = int(v*100 + 0.5)
	}
	return
}

// physicalNIC reports whether an interface is a real network card (it has a backing device). Loopback, bridges,
// veth pairs, tunnels and VPN interfaces do not, and counting them would double-count traffic that also crosses a card.
var nicCache = map[string]bool{}

func physicalNIC(name string) bool {
	if v, ok := nicCache[name]; ok {
		return v
	}
	_, err := os.Stat("/sys/class/net/" + name + "/device")
	v := err == nil
	if _, e2 := os.Stat("/sys/class/net"); e2 != nil { // no sysfs: fall back to a name filter
		v = !(name == "lo" || strings.HasPrefix(name, "br-") || strings.HasPrefix(name, "veth") || strings.HasPrefix(name, "docker") ||
			strings.HasPrefix(name, "zcc") || strings.HasPrefix(name, "tun") || strings.HasPrefix(name, "wg") || strings.HasPrefix(name, "tailscale"))
	}
	nicCache[name] = v
	return v
}

func NetBytes() (rx, tx uint64) {
	lines := strings.Split(ReadFile("/proc/net/dev"), "\n")
	for _, l := range lines[min(2, len(lines)):] {
		name, data, ok := strings.Cut(l, ":")
		name = strings.TrimSpace(name)
		if !ok || !physicalNIC(name) {
			continue
		}
		f := strings.Fields(data)
		if len(f) < 9 {
			continue
		}
		r, _ := strconv.ParseUint(f[0], 10, 64)
		t, _ := strconv.ParseUint(f[8], 10, 64)
		rx += r
		tx += t
	}
	return
}

func CPUTempFile() string {
	hs, _ := filepath.Glob("/sys/class/hwmon/hwmon*")
	for _, h := range hs {
		if strings.TrimSpace(ReadFile(h+"/name")) == "coretemp" {
			return h + "/temp1_input"
		}
	}
	return ""
}

type Disk struct {
	Name string
	Pct  int
}

// Disks returns the real disk filesystems (like df's Use%), fullest first, at most 8.
func Disks() []Disk {
	real := map[string]bool{"ext2": true, "ext3": true, "ext4": true, "xfs": true, "btrfs": true, "f2fs": true,
		"ntfs": true, "ntfs3": true, "fuseblk": true, "exfat": true, "zfs": true}
	seen := map[string]bool{}
	var out []Disk
	for _, l := range strings.Split(ReadFile("/proc/mounts"), "\n") {
		f := strings.Fields(l)
		if len(f) < 3 || !real[f[2]] || seen[f[0]] || f[1] == "/boot" || strings.HasPrefix(f[1], "/boot/") {
			continue
		}
		seen[f[0]] = true
		var s syscall.Statfs_t
		if syscall.Statfs(f[1], &s) != nil || s.Blocks == 0 {
			continue
		}
		used := s.Blocks - s.Bfree
		if used+s.Bavail == 0 {
			continue
		}
		name := "root"
		if f[1] != "/" {
			name = filepath.Base(f[1])
			if parts := strings.Split(strings.Trim(f[1], "/"), "/"); len(parts) == 2 && parts[0] != "mnt" && parts[0] != "media" {
				name = parts[0] + "/" + parts[1] // e.g. var/lib
			}
		}
		if len(name) > 9 {
			name = name[:9]
		}
		out = append(out, Disk{strings.ReplaceAll(name, ",", "_"), int((100*used + used + s.Bavail - 1) / (used + s.Bavail))})
	}
	sort.SliceStable(out, func(i, j int) bool { return out[i].Pct > out[j].Pct })
	return out[:min(len(out), 8)]
}

type GPU struct{ Util, Temp, VRAM, Watts, Limit, UsedMB, TotalMB int } // VRAM: % used

// ParseGPU reads one line of nvidia-smi --query-gpu=utilization.gpu,temperature.gpu,memory.used,memory.total,
// power.draw,enforced.power.limit --format=csv,noheader,nounits.
func ParseGPU(line string) GPU {
	f := strings.Split(strings.TrimSpace(line), ",")
	if len(f) < 6 {
		return GPU{}
	}
	var n [6]float64
	for i := range n {
		n[i], _ = strconv.ParseFloat(strings.TrimSpace(f[i]), 64)
	}
	if n[3] == 0 {
		return GPU{}
	}
	return GPU{int(n[0]), int(n[1]), int(100*n[2]/n[3] + 0.5), int(n[4] + 0.5), int(n[5] + 0.5), int(n[2]), int(n[3])}
}

// GPUReader keeps one nvidia-smi running that prints a sample every second (-lms), instead of starting a new one
// every second: starting nvidia-smi costs ~30-50 ms of CPU and blocked the run loop while it ran.
type GPUReader struct {
	mu   sync.Mutex
	last GPU
	at   time.Time
}

func StartGPU() *GPUReader {
	g := &GPUReader{}
	go func() {
		for {
			g.watch()
			time.Sleep(5 * time.Second) // not installed, or it died: try again later
		}
	}()
	return g
}

func (g *GPUReader) watch() {
	cmd := exec.Command("nvidia-smi", "--id=0", "--query-gpu=utilization.gpu,temperature.gpu,memory.used,memory.total,power.draw,enforced.power.limit",
		"--format=csv,noheader,nounits", "-lms", "1000")
	cmd.SysProcAttr = &syscall.SysProcAttr{Pdeathsig: syscall.SIGKILL} // never outlive the daemon
	out, err := cmd.StdoutPipe()
	if err != nil || cmd.Start() != nil {
		return
	}
	stall := time.AfterFunc(10*time.Second, func() { cmd.Process.Kill() }) // a hung nvidia-smi is restarted
	sc := bufio.NewScanner(out)
	for sc.Scan() {
		stall.Reset(10 * time.Second)
		gi := ParseGPU(sc.Text())
		g.mu.Lock()
		g.last, g.at = gi, time.Now()
		g.mu.Unlock()
	}
	stall.Stop()
	cmd.Wait()
}

// Get returns the newest sample (zero when there is none from the last few seconds, as with no GPU).
func (g *GPUReader) Get() GPU {
	g.mu.Lock()
	defer g.mu.Unlock()
	if time.Since(g.at) > 3*time.Second {
		return GPU{}
	}
	return g.last
}

func MemTotalBytes() float64 {
	for _, l := range strings.Split(ReadFile("/proc/meminfo"), "\n") {
		if f := strings.Fields(l); len(f) >= 2 && f[0] == "MemTotal:" {
			v, _ := strconv.ParseFloat(f[1], 64)
			return v * 1024
		}
	}
	return 1
}

// Kbps is the rate between two byte counters read dt seconds apart, in kbit/s (SI: 1 kbit = 1000 bit). A counter that
// went backwards (a network card went away, or its driver was reloaded) counts as no traffic, not as a wrapped uint64.
func Kbps(cur, prev uint64, dt float64) int {
	if cur < prev {
		return 0
	}
	return int(float64(cur-prev) * 8 / 1000 / dt)
}

// CoreTimes returns idle and total jiffies per CPU core (the cpuN lines of /proc/stat), for per-core load.
func CoreTimes() (idle, total []uint64) {
	for _, line := range strings.Split(ReadFile("/proc/stat"), "\n") {
		if !strings.HasPrefix(line, "cpu") || strings.HasPrefix(line, "cpu ") {
			continue
		}
		var id, tot uint64
		for i, f := range strings.Fields(line)[1:] {
			v, _ := strconv.ParseUint(f, 10, 64)
			tot += v
			if i == 3 || i == 4 {
				id += v
			}
		}
		idle, total = append(idle, id), append(total, tot)
	}
	return
}

// Busy is the percentage of time not idle between two readings of the same counters (0 when they did not move).
func Busy(idle0, total0, idle1, total1 uint64) float64 {
	if total1 <= total0 || idle1 < idle0 {
		return 0
	}
	return 100 * (1 - float64(idle1-idle0)/float64(total1-total0))
}
