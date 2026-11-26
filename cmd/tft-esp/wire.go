package main

import (
	"encoding/binary"
	"errors"
	"fmt"
	"io"
	"net"
	"path/filepath"
	"strings"
	"time"

	"go.bug.st/serial"
)

// The board's name on the network (mDNS) and its port. Over USB the same protocol runs on the serial port.
const (
	boardBaud = 921600 // USB: 8x the Mega's link, room for video frames and quick screenshots
	boardHost = "tft-esp.local"
	boardPort = 7777
)

// wire is the byte stream to the board: a TCP connection over WiFi, or the USB serial port.
type wire interface {
	io.ReadWriteCloser
}

// tcpWire writes with a deadline and reads with one: the board says hello every 5 s, so 15 s of silence is a dead link.
type tcpWire struct{ net.Conn }

func (c tcpWire) Write(b []byte) (int, error) {
	c.SetWriteDeadline(time.Now().Add(3 * time.Second))
	return c.Conn.Write(b)
}

func (c tcpWire) Read(b []byte) (int, error) {
	c.SetReadDeadline(time.Now().Add(15 * time.Second))
	return c.Conn.Read(b)
}

// target is where -port points: "auto" (WiFi by name, then a USB board), "tcp://host[:port]", "host:port" or a device.
func target(port string) (kind, addr string) {
	switch {
	case port == "" || port == "auto":
		return "auto", ""
	case strings.HasPrefix(port, "tcp://"):
		a := strings.TrimPrefix(port, "tcp://")
		if _, _, err := net.SplitHostPort(a); err != nil {
			a = net.JoinHostPort(a, fmt.Sprint(boardPort))
		}
		return "tcp", a
	case strings.HasPrefix(port, "/") || strings.HasPrefix(port, "COM"):
		return "serial", port
	default:
		if _, _, err := net.SplitHostPort(port); err == nil {
			return "tcp", port
		}
		return "tcp", net.JoinHostPort(port, fmt.Sprint(boardPort))
	}
}

// open connects to the board, and says how (for the log and the state).
func open(port string) (wire, string, error) {
	kind, addr := target(port)
	if kind == "auto" {
		if ip, err := resolveMDNS(boardHost, 1500*time.Millisecond); err == nil {
			kind, addr = "tcp", net.JoinHostPort(ip.String(), fmt.Sprint(boardPort))
		} else if dev := usbBoard(); dev != "" {
			kind, addr = "serial", dev
		} else {
			return nil, "", fmt.Errorf("no board: %s does not answer on the network and no ESP32 is on USB", boardHost)
		}
	}
	if kind == "serial" {
		p, err := serial.Open(addr, &serial.Mode{BaudRate: boardBaud})
		if err != nil {
			return nil, "", err
		}
		return p, "usb " + addr, nil
	}
	host, prt, _ := net.SplitHostPort(addr)
	if strings.HasSuffix(host, ".local") { // the system resolver may not do mDNS
		if ip, err := resolveMDNS(host, 1500*time.Millisecond); err == nil {
			addr = net.JoinHostPort(ip.String(), prt)
		}
	}
	c, err := net.DialTimeout("tcp", addr, 5*time.Second)
	if err != nil {
		return nil, "", err
	}
	if t, ok := c.(*net.TCPConn); ok {
		t.SetNoDelay(true)
		t.SetKeepAlive(true)
		t.SetKeepAlivePeriod(5 * time.Second)
	}
	return tcpWire{c}, "wifi " + addr, nil
}

// usbBoard finds an ESP32 dev board on USB: its USB-serial bridge (CP210x or CH340), not the Mega's Arduino.
func usbBoard() string {
	for _, pat := range []string{"*Silicon_Labs_CP210*", "*CP2102*", "*1a86*", "*CH340*", "*wch.cn*"} {
		if m, _ := filepath.Glob("/dev/serial/by-id/" + pat); len(m) > 0 {
			return m[0]
		}
	}
	return ""
}

// ---- mDNS: the A record of a .local name, asked once on the multicast group ----

// mdnsQuery builds a DNS query for name's A record with the "unicast response" bit, so the answer comes straight back.
func mdnsQuery(name string) []byte {
	q := []byte{0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0} // id 0, flags 0, one question
	for _, label := range strings.Split(strings.TrimSuffix(name, "."), ".") {
		q = append(q, byte(len(label)))
		q = append(q, label...)
	}
	return append(q, 0, 0, 1, 0x80, 1) // type A, class IN with the QU bit
}

// skipName moves past a (possibly compressed) DNS name.
func skipName(b []byte, i int) (int, error) {
	for i < len(b) {
		switch l := int(b[i]); {
		case l == 0:
			return i + 1, nil
		case l&0xC0 == 0xC0:
			return i + 2, nil
		default:
			i += 1 + l
		}
	}
	return 0, errors.New("short name")
}

// mdnsAnswer finds the first A record in a DNS response.
func mdnsAnswer(b []byte) (net.IP, error) {
	if len(b) < 12 {
		return nil, errors.New("short packet")
	}
	qd, an := int(binary.BigEndian.Uint16(b[4:])), int(binary.BigEndian.Uint16(b[6:]))+int(binary.BigEndian.Uint16(b[10:]))
	i := 12
	var err error
	for ; qd > 0; qd-- {
		if i, err = skipName(b, i); err != nil {
			return nil, err
		}
		i += 4
	}
	for ; an > 0 && i < len(b); an-- {
		if i, err = skipName(b, i); err != nil || i+10 > len(b) {
			return nil, errors.New("bad record")
		}
		typ, n := binary.BigEndian.Uint16(b[i:]), int(binary.BigEndian.Uint16(b[i+8:]))
		i += 10
		if typ == 1 && n == 4 && i+4 <= len(b) {
			return net.IPv4(b[i], b[i+1], b[i+2], b[i+3]), nil
		}
		i += n
	}
	return nil, errors.New("no address in the answer")
}

func resolveMDNS(name string, timeout time.Duration) (net.IP, error) {
	c, err := net.ListenUDP("udp4", &net.UDPAddr{})
	if err != nil {
		return nil, err
	}
	defer c.Close()
	group := &net.UDPAddr{IP: net.IPv4(224, 0, 0, 251), Port: 5353}
	q := mdnsQuery(name)
	deadline := time.Now().Add(timeout)
	buf := make([]byte, 1500)
	for try := 0; time.Now().Before(deadline); try++ {
		if _, err := c.WriteToUDP(q, group); err != nil {
			return nil, err
		}
		next := time.Now().Add(400 * time.Millisecond)
		if next.After(deadline) {
			next = deadline
		}
		c.SetReadDeadline(next)
		for {
			n, _, err := c.ReadFromUDP(buf)
			if err != nil {
				break // timeout: ask again
			}
			if ip, err := mdnsAnswer(buf[:n]); err == nil {
				return ip, nil
			}
		}
	}
	return nil, fmt.Errorf("%s: no mDNS answer", name)
}
