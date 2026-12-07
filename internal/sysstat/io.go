package sysstat

// Disk I/O: what each block device does, and who does it. /proc/<pid>/io is readable only for one's own processes,
// so the "who" comes from the cgroup tree instead: io.stat of every control group is world-readable and names the
// unit (a Docker container, a systemd service, an application) without needing root.

import (
	"os"
	"regexp"
	"sort"
	"strconv"
	"strings"
	"sync"
	"time"
)

// Dev is one physical block device's counters (cumulative since boot).
type Dev struct {
	Name            string
	Major, Minor    int
	RBytes, WBytes  uint64
	Reads, Writes   uint64
	RMs, WMs, Ticks uint64 // time spent reading, writing, and doing anything (ms)
}

var physDev = regexp.MustCompile(`^(sd[a-z]+|vd[a-z]+|xvd[a-z]+|nvme\d+n\d+|mmcblk\d+)$`)

// ReadDevs lists the physical block devices (not partitions, loops or device-mapper) with their counters.
func ReadDevs() []Dev {
	var out []Dev
	for _, l := range strings.Split(ReadFile("/proc/diskstats"), "\n") {
		f := strings.Fields(l)
		if len(f) < 13 || !physDev.MatchString(f[2]) {
			continue
		}
		n := func(i int) uint64 { v, _ := strconv.ParseUint(f[i], 10, 64); return v }
		d := Dev{Name: f[2], RBytes: n(5) * 512, WBytes: n(9) * 512, Reads: n(3), Writes: n(7), RMs: n(6), WMs: n(10), Ticks: n(12)}
		d.Major, d.Minor = int(n(0)), int(n(1))
		out = append(out, d)
	}
	return out
}

// DevRate is a device over an interval.
type DevRate struct {
	Name                string
	Busy                float64 // % of the time it had a request in flight
	AwaitMs             float64 // average time a request took (queue + service)
	Read, Write         float64 // bytes/s
	ReadIOPS, WriteIOPS float64
}

// The kinds of unit behind disk traffic.
const (
	KindProc    = "proc"    // a process of this account, or a desktop application
	KindDocker  = "docker"  // a container
	KindService = "service" // a systemd service (or another system group)
	KindKernel  = "kernel"  // the kernel's own work: writeback, swap, journals
	KindUsers   = "users"   // the desktop of the accounts this daemon cannot read
)

// WhoIO is a unit's disk traffic: bytes/s.
type WhoIO struct {
	Name        string
	Kind        string // KindProc, KindDocker...
	Read, Write float64
}

// IOStat is what IOWatcher knows.
type IOStat struct {
	Who         []WhoIO   // the heaviest units, by read+write
	Other       float64   // bytes/s the devices moved that no unit owns (the kernel's own writeback, swap, journals)
	Dev         []DevRate // busiest first
	Read, Write float64
}

// IOWatcher samples devices and control groups every two seconds.
type IOWatcher struct {
	mu  sync.RWMutex
	cur IOStat
}

func (w *IOWatcher) Get() IOStat {
	w.mu.RLock()
	defer w.mu.RUnlock()
	return w.cur
}

// StartIO starts the sampling. dockerNames maps a container's short id to its name (nil: "docker abc123").
func StartIO(dockerNames func() map[string]string) *IOWatcher {
	w := &IOWatcher{}
	go func() {
		prevDev, prevT := ReadDevs(), time.Now()
		prevCg, prevPr := readCgroups(nil), readProcIO()
		for {
			time.Sleep(2 * time.Second)
			now := time.Now()
			dt := now.Sub(prevT).Seconds()
			var names map[string]string
			if dockerNames != nil {
				names = dockerNames()
			}
			devs, cg, pr := ReadDevs(), readCgroups(names), readProcIO()
			st := IOStat{}
			byName := map[string]Dev{}
			for _, d := range prevDev {
				byName[d.Name] = d
			}
			for _, d := range devs {
				p, ok := byName[d.Name]
				if !ok || d.Ticks < p.Ticks {
					continue
				}
				r := DevRate{Name: d.Name, Busy: min(100, float64(d.Ticks-p.Ticks)/(dt*10)),
					Read: float64(d.RBytes-p.RBytes) / dt, Write: float64(d.WBytes-p.WBytes) / dt,
					ReadIOPS: float64(d.Reads-p.Reads) / dt, WriteIOPS: float64(d.Writes-p.Writes) / dt}
				if n := (d.Reads - p.Reads) + (d.Writes - p.Writes); n > 0 {
					r.AwaitMs = float64((d.RMs-p.RMs)+(d.WMs-p.WMs)) / float64(n)
				}
				st.Dev = append(st.Dev, r)
				st.Read += r.Read
				st.Write += r.Write
			}
			sort.Slice(st.Dev, func(i, j int) bool { return st.Dev[i].Busy > st.Dev[j].Busy })
			// the user session's traffic, minus what this account's own processes did (told apart by /proc), is the
			// other accounts' desktop: this daemon cannot read their /proc/<pid>/io
			delta := func(c, p [2]uint64) (r, wr float64) {
				if c[0] >= p[0] { // a unit that ended takes its counters with it: that interval counts as nothing
					r = float64(c[0]-p[0]) / dt
				}
				if c[1] >= p[1] {
					wr = float64(c[1]-p[1]) / dt
				}
				return
			}
			var procR, procW float64
			for name, c := range pr {
				if p, ok := prevPr[name]; ok {
					r, wr := delta(c, p)
					procR += r
					procW += wr
					if r+wr >= 1024 {
						st.Who = append(st.Who, WhoIO{Name: name, Kind: KindProc, Read: r, Write: wr})
					}
				}
			}
			for name, c := range cg {
				p, ok := prevCg[name]
				if !ok {
					continue
				}
				x := WhoIO{Name: name, Kind: c.kind}
				x.Read, x.Write = delta(c.b, p.b)
				if name == "user" { // the whole desktop: what is left once this account's processes are taken out
					x.Name, x.Kind = "other users", KindUsers
					x.Read, x.Write = max(0, x.Read-procR), max(0, x.Write-procW)
				}
				if x.Read+x.Write >= 1024 {
					st.Who = append(st.Who, x)
				}
			}
			sort.Slice(st.Who, func(i, j int) bool { return st.Who[i].Read+st.Who[i].Write > st.Who[j].Read+st.Who[j].Write })
			w.mu.Lock()
			w.cur = st
			w.mu.Unlock()
			prevDev, prevT, prevCg, prevPr = devs, now, cg, pr
		}
	}()
	return w
}

// readCgroups gives each unit's own disk traffic (read, written bytes on physical devices). A group's io.stat counts
// its descendants too, so what a group did itself is its stat minus its children's. The io controller is off below
// user.slice on most systems: there, one group holds every desktop app of every account.
type cgUse struct {
	b    [2]uint64 // read, written
	kind string
}

func readCgroups(docker map[string]string) map[string]cgUse {
	phys := map[string]bool{}
	for _, d := range ReadDevs() {
		phys[strconv.Itoa(d.Major)+":"+strconv.Itoa(d.Minor)] = true
	}
	out := map[string]cgUse{}
	const root = "/sys/fs/cgroup"
	var walk func(dir string, depth int) (tot [2]uint64, has bool)
	walk = func(dir string, depth int) (tot [2]uint64, has bool) {
		stat := ReadFile(dir + "/io.stat")
		for _, l := range strings.Split(stat, "\n") {
			f := strings.Fields(l)
			if len(f) < 2 || !phys[f[0]] {
				continue
			}
			for _, kv := range f[1:] {
				switch {
				case strings.HasPrefix(kv, "rbytes="):
					v, _ := strconv.ParseUint(kv[7:], 10, 64)
					tot[0] += v
				case strings.HasPrefix(kv, "wbytes="):
					v, _ := strconv.ParseUint(kv[7:], 10, 64)
					tot[1] += v
				}
			}
		}
		if _, err := os.Stat(dir + "/io.stat"); err != nil {
			return tot, false
		}
		own := tot
		if depth < 8 {
			ents, _ := os.ReadDir(dir)
			for _, e := range ents {
				if !e.IsDir() {
					continue
				}
				if c, ok := walk(dir+"/"+e.Name(), depth+1); ok {
					for i := range own {
						own[i] -= min(own[i], c[i])
					}
				}
			}
		}
		n, k := "kernel", KindKernel
		if dir != root {
			n, k = UnitName(dir[len(root)+1:], docker), UnitKind(dir[len(root)+1:])
		}
		c := out[n]
		out[n] = cgUse{[2]uint64{c.b[0] + own[0], c.b[1] + own[1]}, k}
		return tot, true
	}
	walk(root, 0)
	return out
}

// readProcIO sums read_bytes / write_bytes by process name over the processes this account may read (its own) that
// live in a user session: the part of user.slice's traffic that can be told apart.
func readProcIO() map[string][2]uint64 {
	out := map[string][2]uint64{}
	d, err := os.Open("/proc")
	if err != nil {
		return out
	}
	pids, _ := d.Readdirnames(-1)
	d.Close()
	for _, pid := range pids {
		if pid[0] < '0' || pid[0] > '9' {
			continue
		}
		b, err := os.ReadFile("/proc/" + pid + "/io")
		if err != nil {
			continue // not ours
		}
		if !strings.HasPrefix(ReadFile("/proc/"+pid+"/cgroup"), "0::/user.slice") {
			continue
		}
		var r, w uint64
		for _, l := range strings.Split(string(b), "\n") {
			if v, ok := strings.CutPrefix(l, "read_bytes: "); ok {
				r, _ = strconv.ParseUint(v, 10, 64)
			} else if v, ok := strings.CutPrefix(l, "write_bytes: "); ok {
				w, _ = strconv.ParseUint(v, 10, 64)
			}
		}
		name := strings.ToLower(strings.TrimSpace(ReadFile("/proc/" + pid + "/comm")))
		c := out[name]
		out[name] = [2]uint64{c[0] + r, c[1] + w}
	}
	return out
}

var (
	hexID    = regexp.MustCompile(`^docker-([0-9a-f]{12})[0-9a-f]*\.scope$`)
	appUnit  = regexp.MustCompile(`^app-(?:gnome-|kde-|flatpak-|snap\.)?(.+?)(?:-\d+)?(?:\.scope|\.service)$`)
	tailNum  = regexp.MustCompile(`(-\d+)+$`)
	sessUnit = regexp.MustCompile(`^session-(\w+)\.scope$`)
)

// UnitKind says what kind of unit a control group's path is: a container, a desktop application or session (a
// process of someone's), or a service (everything else the system runs).
func UnitKind(path string) string {
	base := path[strings.LastIndexByte(path, '/')+1:]
	base = strings.NewReplacer(`\x2d`, "-", `\x2e`, ".").Replace(base)
	switch {
	case hexID.MatchString(base):
		return KindDocker
	case strings.HasPrefix(base, "vte-spawn"), sessUnit.MatchString(base), appUnit.MatchString(base):
		return KindProc
	}
	return KindService
}

// UnitName turns a control group's path into what a person calls it: the container's name, the service, the
// application.
func UnitName(path string, docker map[string]string) string {
	base := path[strings.LastIndexByte(path, '/')+1:]
	base = strings.NewReplacer(`\x2d`, "-", `\x2e`, ".").Replace(base)
	if m := hexID.FindStringSubmatch(base); m != nil {
		if n := docker[m[1]]; n != "" {
			return n
		}
		return "docker " + m[1][:6]
	}
	switch {
	case base == "init.scope":
		return "systemd"
	case strings.HasPrefix(base, "vte-spawn"):
		return "terminal"
	}
	if m := sessUnit.FindStringSubmatch(base); m != nil {
		return "login " + m[1]
	}
	if m := appUnit.FindStringSubmatch(base); m != nil {
		n := m[1]
		if i := strings.LastIndexByte(n, '.'); i >= 0 && i < len(n)-1 {
			n = n[i+1:] // org.gnome.Terminal -> Terminal
		}
		return strings.ToLower(n)
	}
	for _, suf := range []string{".service", ".scope", ".slice"} {
		base = strings.TrimSuffix(base, suf)
	}
	return tailNum.ReplaceAllString(base, "")
}
