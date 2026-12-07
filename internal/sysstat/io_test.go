package sysstat

import "testing"

func TestUnitName(t *testing.T) {
	docker := map[string]string{"ba6dd6540bed": "ollama"}
	for in, want := range map[string]string{
		"system.slice/docker-ba6dd6540bed4a0b45d1d487f427a9a58cdf57a1d8286ff4f965d087017a4067.scope": "ollama",
		"system.slice/docker-ffffffffffff4a0b45d1d487f427a9a58cdf57a1d8286ff4f965d087017a4067.scope": "docker ffffff",
		"system.slice/ollama.service":                "ollama",
		"init.scope":                                 "systemd",
		"user.slice/user-1000.slice/session-2.scope": "login 2",
		"user.slice/user-1000.slice/user@1000.service/app.slice/app-gnome-google\\x2dchrome-4242.scope": "google-chrome",
		"user.slice/user-1000.slice/user@1000.service/app.slice/app-org.gnome.Terminal-5.scope":         "terminal",
		"user.slice/user-1000.slice/user@1000.service/app.slice/vte-spawn-1234-abcd.scope":              "terminal",
	} {
		if got := UnitName(in, docker); got != want {
			t.Errorf("UnitName(%q) = %q, want %q", in, got, want)
		}
	}
}

func TestUnitKind(t *testing.T) {
	for in, want := range map[string]string{
		"system.slice/docker-ba6dd6540bed4a0b45d1d487f427a9a58cdf57a1d8286ff4f965d087017a4067.scope": KindDocker,
		"system.slice/ollama.service":                KindService,
		"init.scope":                                 KindService,
		"user.slice/user-1000.slice/session-2.scope": KindProc,
		"user.slice/user-1000.slice/user@1000.service/app.slice/app-gnome-google\\x2dchrome-4242.scope": KindProc,
		"user.slice/user-1000.slice/user@1000.service/app.slice/vte-spawn-1234-abcd.scope":              KindProc,
	} {
		if got := UnitKind(in); got != want {
			t.Errorf("UnitKind(%q) = %q, want %q", in, got, want)
		}
	}
}
