package main

import (
	"bufio"
	"encoding/json"
	"fmt"
	"log"
	"net"
	"os"
	"strconv"
	"strings"
	"time"

	"github.com/cristiansteib/tft-smarter/internal/notify"
	"github.com/cristiansteib/tft-smarter/internal/sysstat"
	"github.com/cristiansteib/tft-smarter/internal/version"
)

// ---- control socket: the tft-monitor contract, plus pages and wait ----

type ctlResp struct {
	OK    bool   `json:"ok"`
	Error string `json:"error,omitempty"`
	Data  any    `json:"data,omitempty"`
}

// sharedCmds is what other users of the machine may do: show, read, answer and dismiss notices and pages.
var sharedCmds = map[string]bool{"feed": true, "agent": true, "notify": true, "notices": true, "notice": true, "dismiss": true, "version": true,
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
			uid := peerUID(c)
			sc := bufio.NewScanner(c)
			sc.Buffer(make([]byte, 256<<10), 256<<10)
			enc := json.NewEncoder(c)
			for sc.Scan() {
				var r espRequest
				if err := json.Unmarshal(sc.Bytes(), &r); err != nil {
					enc.Encode(ctlResp{Error: "bad json"})
					continue
				}
				if only != nil && !only[r.Cmd] {
					enc.Encode(ctlResp{Error: "not allowed from another user: " + strconv.Quote(r.Cmd)})
					continue
				}
				if r.Cmd == "agent" { // an agent's hook: whose it is comes from the socket
					if err := takeAgent(uid, r.Agent, time.Now()); err != nil {
						enc.Encode(ctlResp{Error: err.Error()})
					} else {
						enc.Encode(ctlResp{OK: true})
					}
					continue
				}
				if r.Cmd == "feed" { // another account's context: whose it is comes from the socket
					if err := takeFeed(uid, r.Feed); err != nil {
						enc.Encode(ctlResp{Error: err.Error()})
					} else {
						enc.Encode(ctlResp{OK: true})
					}
					continue
				}
				enc.Encode(handle(r))
			}
		}(c)
	}
}

// espRequest is the control socket's request: the shared contract, plus what only tft-esp does.
type espRequest struct {
	notify.Request
	Video *videoOpts           `json:"video,omitempty"`
	Feed  *sysstat.UserContext `json:"feed,omitempty"` // feed: what another account knows (tft-esp feed)
}

func handle(r espRequest) ctlResp {
	now := time.Now()
	if data, err, ok := inbox.Serve(r.Request, now); ok { // notify, notices, notice, dismiss, wait: as tft-monitor does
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
	case "video":
		if r.Video == nil {
			return ctlResp{Error: "no video"}
		}
		if !boardNow().Connected {
			return ctlResp{Error: "the board is not connected"}
		}
		j := &videoJob{opts: *r.Video, res: make(chan videoResult, 1)}
		videoReq <- j
		res := <-j.res
		if res.err != nil {
			return ctlResp{Error: res.err.Error()}
		}
		return ctlResp{OK: true, Data: res.stats}
	case "touch":
		m, err := touchMsg(strings.Fields(r.ID))
		if err != nil {
			return ctlResp{Error: err.Error()}
		}
		if !toBoard(m) {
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
	case "flash": // Path: an image ("" = this release's firmware), ID "full": the bootloader and partitions too
		if err := flashFile(r.Path, r.ID == "full"); err != nil {
			return ctlResp{Error: err.Error()}
		}
		return ctlResp{OK: true}
	case "update": // look for a release now; a newer one is installed and run
		to, err := updateSelf()
		if err != nil {
			return ctlResp{Error: err.Error()}
		}
		if to != "" {
			go func() { time.Sleep(300 * time.Millisecond); restart() }() // after this reply is out
		}
		return ctlResp{OK: true, Data: map[string]any{"updated": to, "status": updateState().Status}}
	case "state":
		return ctlResp{OK: true, Data: map[string]any{"board": boardNow(), "agent": version.Get(), "hooked": hookedNow(), "update": updateState(), "flashing": flashProgress()}}
	case "version":
		return ctlResp{OK: true, Data: map[string]any{"daemon": "tft-esp", "monitor": version.Get(), "version": version.Get(), "protocol": boardProto, "api": version.API}}
	}
	return ctlResp{Error: "unknown cmd"}
}

// touchMsg turns "tap X Y", "long X Y" or "swipe X Y DX DY" into the board's virtual-finger message.
func touchMsg(f []string) (map[string]any, error) {
	usage := fmt.Errorf("touch: tap X Y | long X Y | swipe X Y DX DY (screen pixels, 480 x 320)")
	if len(f) < 3 {
		return nil, usage
	}
	n := make([]int, len(f)-1)
	for i, v := range f[1:] {
		var err error
		if n[i], err = strconv.Atoi(v); err != nil {
			return nil, usage
		}
	}
	m := map[string]any{"t": "touch", "x": n[0], "y": n[1]}
	switch {
	case f[0] == "tap" && len(n) == 2:
		m["ms"] = 80
	case f[0] == "long" && len(n) == 2:
		m["ms"] = 900
	case f[0] == "swipe" && len(n) == 4:
		m["dx"], m["dy"], m["ms"] = n[2], n[3], 250
	default:
		return nil, usage
	}
	return m, nil
}
