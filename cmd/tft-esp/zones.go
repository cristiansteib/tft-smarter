package main

import (
	"os"
	"path/filepath"
	"strings"
	"time"
)

// The Clock screen's world page: a few time zones, each with its country's flag. The board computes their times from
// the local time it already shows; the PC only says how far each zone is from it (offsets change with DST, so they
// are sent again every two seconds with the rest of the slow data).

type zoneMsg struct {
	City string `json:"city"`
	CC   string `json:"cc"`  // country code, for the flag: es, ar...
	Off  int    `json:"off"` // seconds ahead of local time (negative: behind)
}

// countryOf knows the country of the common zones (for the flag); anything else gets a plain one.
var countryOf = map[string]string{
	"Europe/Madrid": "es", "Atlantic/Canary": "es", "Europe/London": "gb", "Europe/Paris": "fr", "Europe/Berlin": "de",
	"Europe/Rome": "it", "Europe/Lisbon": "pt", "Europe/Amsterdam": "nl", "America/New_York": "us", "America/Chicago": "us",
	"America/Denver": "us", "America/Los_Angeles": "us", "America/Sao_Paulo": "br", "America/Mexico_City": "mx",
	"America/Santiago": "cl", "America/Montevideo": "uy", "America/Bogota": "co", "Asia/Tokyo": "jp", "UTC": "",
}

// localZone is the name of this machine's time zone (TZ, else the /etc/localtime link).
func localZone() string {
	if tz := os.Getenv("TZ"); tz != "" {
		return strings.TrimPrefix(tz, ":")
	}
	if p, err := filepath.EvalSymlinks("/etc/localtime"); err == nil {
		if _, after, ok := strings.Cut(p, "zoneinfo/"); ok {
			return after
		}
	}
	return "Local"
}

func cityOf(zone string) string {
	return strings.ReplaceAll(zone[strings.LastIndex(zone, "/")+1:], "_", " ")
}

func ccOf(zone string) string {
	if cc, ok := countryOf[zone]; ok {
		return cc
	}
	if strings.HasPrefix(zone, "America/Argentina/") || zone == "America/Buenos_Aires" {
		return "ar"
	}
	return ""
}

// zonesAt resolves the -zones list ("local" is this machine's) at time t; unknown names are skipped.
func zonesAt(list string, t time.Time) []zoneMsg {
	_, localOff := t.Zone()
	out := []zoneMsg{}
	for _, name := range strings.Split(list, ",") {
		name = strings.TrimSpace(name)
		if name == "" {
			continue
		}
		loc := time.Local
		if name == "local" {
			name = localZone()
		} else if l, err := time.LoadLocation(name); err == nil {
			loc = l
		} else {
			continue
		}
		_, off := t.In(loc).Zone()
		out = append(out, zoneMsg{City: cityOf(name), CC: ccOf(name), Off: off - localOff})
		if len(out) == 4 {
			break
		}
	}
	return out
}
