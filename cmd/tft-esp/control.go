package main

import (
	"bufio"
	"encoding/json"
	"log"
	"net"
	"os"
	"strconv"
	"time"

	"github.com/cristiansteib/tft-smarter/internal/notify"
	"github.com/cristiansteib/tft-smarter/internal/version"
)

// ---- control socket: the tft-monitor contract, plus pages and wait ----

type ctlResp struct {
	OK    bool   `json:"ok"`
	Error string `json:"error,omitempty"`
	Data  any    `json:"data,omitempty"`
}

// sharedCmds is what other users of the machine may do: show, read, answer and dismiss notices and pages.
var sharedCmds = map[string]bool{"notify": true, "notices": true, "notice": true, "dismiss": true, "version": true,
	"page": true, "unpage": true, "pages": true, "wait": true}

// espSockets are this daemon's control sockets: its own, and the one shared with the machine's other users.
func espSockets() (string, string) {
	for _, d := range notify.AllDaemons() { // not Daemons: TFT_DAEMON picks a screen for clients, not for this daemon
		if d.Name == "tft-esp" {
			return d.Socket, d.Shared
		}
	}
	return "", ""
}

func listen(sharedOn bool) {
	path, shared := espSockets()
	os.Remove(path)
	if l, err := net.Listen("unix", path); err == nil {
		os.Chmod(path, 0o600)
		go serve(l, nil)
	} else {
		log.Printf("control socket: %v", err)
	}
	if sharedOn {
		if l, err := net.Listen("unix", shared); err == nil {
			go serve(l, sharedCmds)
		}
	}
}

func serve(l net.Listener, only map[string]bool) {
	for {
		c, err := l.Accept()
		if err != nil {
			return
		}
		go func(c net.Conn) {
			defer c.Close()
			sc := bufio.NewScanner(c)
			sc.Buffer(make([]byte, 256<<10), 256<<10)
			enc := json.NewEncoder(c)
			for sc.Scan() {
				var r notify.Request
				if err := json.Unmarshal(sc.Bytes(), &r); err != nil {
					enc.Encode(ctlResp{Error: "bad json"})
					continue
				}
				if only != nil && !only[r.Cmd] {
					enc.Encode(ctlResp{Error: "not allowed from another user: " + strconv.Quote(r.Cmd)})
					continue
				}
				enc.Encode(handle(r))
			}
		}(c)
	}
}

func handle(r notify.Request) ctlResp {
	now := time.Now()
	if data, err, ok := inbox.Serve(r, now); ok { // notify, notices, notice, dismiss, wait: as tft-monitor does
		if err != nil {
			return ctlResp{Error: err.Error()}
		}
		return ctlResp{OK: true, Data: data}
	}
	switch r.Cmd {
	case "page":
		if r.Screen == nil {
			return ctlResp{Error: "no page"}
		}
		p, err := pages.put(*r.Screen, now)
		if err != nil {
			return ctlResp{Error: err.Error()}
		}
		return ctlResp{OK: true, Data: p.Page}
	case "unpage":
		if r.ID == "" && !r.All {
			return ctlResp{Error: "give an id or all"}
		}
		return ctlResp{OK: true, Data: map[string]any{"removed": pages.remove(r.ID, r.All)}}
	case "pages":
		ps, _ := pages.list(now)
		out := []notify.Page{}
		for _, p := range ps {
			out = append(out, p.Page)
		}
		return ctlResp{OK: true, Data: out}
	case "screen":
		if !toBoard(map[string]string{"t": "go", "to": r.ID}) {
			return ctlResp{Error: "the board is not connected"}
		}
		return ctlResp{OK: true}
	case "bright":
		n, err := strconv.Atoi(r.ID)
		if err != nil || n < 10 || n > 100 {
			return ctlResp{Error: "brightness is 10 to 100 (%)"}
		}
		if !toBoard(map[string]any{"t": "cfg", "bright": n}) {
			return ctlResp{Error: "the board is not connected"}
		}
		return ctlResp{OK: true}
	case "shot":
		if r.Path == "" {
			return ctlResp{Error: "give a path for the PNG"}
		}
		d, err := takeShot(r.Path)
		if err != nil {
			return ctlResp{Error: shotErr(err).Error()}
		}
		return ctlResp{OK: true, Data: d}
	case "state":
		return ctlResp{OK: true, Data: map[string]any{"board": boardNow(), "agent": version.Get()}}
	case "version":
		return ctlResp{OK: true, Data: map[string]any{"daemon": "tft-esp", "monitor": version.Get(), "version": version.Get(), "protocol": boardProto, "api": version.API}}
	}
	return ctlResp{Error: "unknown cmd"}
}
