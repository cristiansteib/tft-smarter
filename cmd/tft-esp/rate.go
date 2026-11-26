package main

import "time"

// rateWindow is a byte counter's rate over the last second, like rate(x[1s]): updated every tick, but always measured
// across a whole second of counter readings, so a burst that falls into one 100 ms tick does not make the line jump.
type rateWindow struct {
	span time.Duration
	at   []time.Time
	v    []uint64
}

// add records a reading and returns the rate in units per second over the window (0 until there are two readings).
// A counter that went backwards (a network card went away) starts the window again.
func (w *rateWindow) add(t time.Time, v uint64) float64 {
	if n := len(w.v); n > 0 && v < w.v[n-1] {
		w.at, w.v = w.at[:0], w.v[:0]
	}
	w.at, w.v = append(w.at, t), append(w.v, v)
	// keep the newest reading that is at least span old as the window's start
	for len(w.at) > 2 && t.Sub(w.at[1]) >= w.span {
		w.at, w.v = w.at[1:], w.v[1:]
	}
	if len(w.v) < 2 {
		return 0
	}
	// over at least the whole span: in the first second there is less history, and dividing by it would make a spike
	dt := max(t.Sub(w.at[0]).Seconds(), w.span.Seconds())
	return float64(w.v[len(w.v)-1]-w.v[0]) / dt
}
