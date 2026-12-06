package sysstat

import (
	"fmt"
	"os"
	"testing"
	"time"
)

func usageFile(t *testing.T, sessionReset time.Time, pct int, fetched time.Time) {
	t.Helper()
	dir := t.TempDir()
	t.Setenv("XDG_RUNTIME_DIR", dir)
	t.Setenv("HOME", dir)
	js := fmt.Sprintf(`{"session_pct":%d,"session_reset":%q,"weekly_pct":30,"weekly_reset":%q,"has_usage":true,"fetched_at":%d,"forecast":{"ready":true,"proj_weekly":62.4}}`,
		pct, sessionReset.Format(time.RFC3339), time.Now().Add(72*time.Hour).Format(time.RFC3339), fetched.Unix())
	if err := os.WriteFile(dir+"/claude-usage.json", []byte(js), 0o600); err != nil {
		t.Fatal(err)
	}
}

func TestUsageWindowOpen(t *testing.T) {
	usageFile(t, time.Now().Add(130*time.Minute), 40, time.Now().Add(-4*time.Minute))
	c := ClaudeStats()
	if c.S5h != 40 || c.S5hResetMin < 128 || c.S5hResetMin > 130 || c.WkProj != 62 || c.UsageAge != 4 {
		t.Fatalf("%+v", c)
	}
}

// A zero reset time means no 5-hour window is open: it must not read as "resets in 0 minutes".
func TestUsageNoWindow(t *testing.T) {
	usageFile(t, time.Time{}, 0, time.Now())
	if c := ClaudeStats(); c.S5hResetMin != -1 || c.S5h != 0 {
		t.Fatalf("%+v", c)
	}
}

// A reset time already past means the percentage is from the window that ended.
func TestUsageWindowEnded(t *testing.T) {
	usageFile(t, time.Now().Add(-20*time.Minute), 88, time.Now().Add(-40*time.Minute))
	c := ClaudeStats()
	if c.S5hResetMin != -1 || c.S5h != 0 || c.UsageAge < 39 {
		t.Fatalf("%+v", c)
	}
}

func TestCtxWindow(t *testing.T) {
	cases := []struct {
		model string
		peak  int
		want  int
	}{
		{"claude-sonnet-5-5", 169_000, 200_000},   // nothing says 1M until it holds more than 200k
		{"claude-sonnet-5-5", 969_000, 1_000_000}, // then it is the 1M variant
		{"claude-haiku-4-5", 300_000, 200_000},    // models that never had it
	}
	for _, c := range cases {
		if got := ctxWindow(c.model, c.peak); got != c.want {
			t.Errorf("ctxWindow(%s, %d) = %d, want %d", c.model, c.peak, got, c.want)
		}
	}
}
