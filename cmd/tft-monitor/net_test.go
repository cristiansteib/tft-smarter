package main

import (
	"testing"
	"time"
)

func TestNetHistHour(t *testing.T) {
	var h netHist
	t0 := time.Date(2026, 11, 11, 10, 0, 0, 0, time.UTC)
	if rx, tx := h.hour(100, 100); rx != 0 || tx != 0 {
		t.Fatal("no history: no transfer")
	}
	rx, tx := uint64(1000), uint64(500)
	for m := 0; m <= 90; m++ { // 90 minutes, 4 ticks a minute is enough: one sample per minute is kept
		for k := 0; k < 4; k++ {
			h.update(t0.Add(time.Duration(m)*time.Minute+time.Duration(k)*15*time.Second), rx, tx)
			rx, tx = rx+250, tx+25
		}
	}
	// the oldest kept sample is from minute 30 (61 per-minute samples: 30..90); since then 61 minutes of
	// 1000 rx / 100 tx bytes a minute went by, counting the minute still running
	if dRx, dTx := h.hour(rx, tx); dRx != 61_000 || dTx != 6_100 {
		t.Fatalf("last hour: rx %d tx %d, want 61000 / 6100", dRx, dTx)
	}
}
