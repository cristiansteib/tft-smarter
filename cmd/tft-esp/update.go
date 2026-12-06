package main

import (
	"context"
	"fmt"
	"log"
	"os"
	"strconv"
	"strings"
	"sync"
	"syscall"
	"time"

	"github.com/cristiansteib/tft-smarter/internal/selfupdate"
	"github.com/cristiansteib/tft-smarter/internal/version"
)

// ---- updating itself: a released tft-esp keeps itself on the latest release ----
//
// Same as tft-monitor: look a couple of minutes after the start, then every 6 h; replace this binary (checked
// against the release's checksums) and run the new one in place. The new daemon then flashes the board's firmware
// when its release changed it (autoFlash, once the board says hello).

var (
	updateKick = make(chan struct{}, 1)
	updates    struct {
		sync.Mutex
		on     bool
		last   selfupdate.Record
		status string // what the last attempt did
	}
)

type updateDoc struct {
	Auto      bool       `json:"auto"`
	Latest    string     `json:"latest,omitempty"`
	CheckedAt *time.Time `json:"checkedAt,omitempty"`
	Status    string     `json:"status,omitempty"`
}

func updateState() updateDoc {
	updates.Lock()
	defer updates.Unlock()
	d := updateDoc{Auto: updates.on, Latest: updates.last.Latest, Status: updates.status}
	if t := updates.last.CheckedAt; !t.IsZero() {
		d.CheckedAt = &t
	}
	return d
}

// autoUpdate looks for a release a couple of minutes after start, then every few hours (or when kicked), and
// replaces this binary and restarts in place when one is out.
func autoUpdate(on bool) {
	if !on || !selfupdate.Enabled() {
		return
	}
	updates.Lock()
	updates.on = true
	updates.Unlock()
	go func() {
		t := time.NewTimer(2 * time.Minute)
		for {
			select {
			case <-t.C:
			case <-updateKick:
				t.Stop()
			}
			if to, err := updateSelf(); err != nil {
				log.Printf("self-update: %v", err)
			} else if to != "" {
				restart()
			}
			t.Reset(selfupdate.Every)
		}
	}()
}

// updateSelf installs the latest release over this binary when it is newer. It returns the version installed
// ("" when nothing was), and does not restart.
func updateSelf() (string, error) {
	ctx, cancel := context.WithTimeout(context.Background(), 3*time.Minute)
	defer cancel()
	say := func(s string) {
		updates.Lock()
		updates.status = s
		updates.Unlock()
	}
	rel, err := selfupdate.Latest(ctx)
	rec := selfupdate.Record{CheckedAt: time.Now(), Latest: rel.Version}
	if err != nil {
		rec = selfupdate.Load()
		rec.CheckedAt = time.Now()
	}
	selfupdate.Save(rec)
	updates.Lock()
	updates.last = rec
	updates.Unlock()
	if err != nil {
		say(err.Error())
		return "", err
	}
	cur := version.Get()
	if !version.Newer(rel.Version, cur) {
		say("up to date")
		return "", nil
	}
	exe, err := selfupdate.Exe()
	if err != nil {
		return "", err
	}
	if selfupdate.ByMise(exe) {
		say("v" + rel.Version + " is out; this binary is mise's: mise upgrade " + selfupdate.MiseTool)
		return "", nil
	}
	// the new daemon flashes its own firmware over a released one, never over a build from source somebody is
	// working on: a board on one of those would stop being driven
	b := boardNow()
	if c, ok := selfupdate.Compatibility(ctx, rel); ok && b.Connected && c.ESPProto != 0 && b.Proto != 0 && b.Proto < c.ESPProto && !version.Released(b.FW) {
		say(fmt.Sprintf("v%s speaks board protocol %d and the board (%s) %d: flash it, then it updates", rel.Version, c.ESPProto, b.FW, b.Proto))
		return "", nil
	}
	sums, err := selfupdate.Sums(ctx, rel)
	if err != nil {
		say(err.Error())
		return "", err
	}
	if err := selfupdate.Install(ctx, rel, sums, "tft-esp", exe); err != nil {
		say(err.Error())
		return "", err
	}
	say("updated " + cur + " -> " + rel.Version)
	log.Printf("self-update: installed v%s over v%s at %s", rel.Version, cur, exe)
	return rel.Version, nil
}

// restart runs the new binary in this process (same pid, so systemd sees nothing but a short reconnect). Nothing
// open may survive into it: the serial library opens the port exclusively and without close-on-exec, and the new
// process would find it busy, held by itself.
func restart() {
	exe, err := selfupdate.Exe()
	if err == nil {
		forEachFD(func(fd int, _ string) { syscall.CloseOnExec(fd) })
		err = syscall.Exec(exe, os.Args, os.Environ())
	}
	log.Printf("restart after the update failed (%v): exiting so the service restarts", err)
	os.Exit(0)
}

// forEachFD calls f with every open descriptor above stderr and what it points at.
func forEachFD(f func(fd int, target string)) {
	ents, err := os.ReadDir("/proc/self/fd")
	if err != nil {
		return
	}
	for _, e := range ents {
		fd, err := strconv.Atoi(e.Name())
		if err != nil || fd <= 2 {
			continue
		}
		t, _ := os.Readlink("/proc/self/fd/" + e.Name())
		f(fd, t)
	}
}

// closeInheritedTTYs closes serial ports an older build left open across its restart: this process opened none
// yet, so any it holds would only keep the board busy.
func closeInheritedTTYs() {
	forEachFD(func(fd int, t string) {
		if strings.HasPrefix(t, "/dev/tty") {
			syscall.Close(fd)
		}
	})
}
