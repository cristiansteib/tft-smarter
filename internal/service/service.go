// Package service installs a daemon of this repository (tft-monitor, tft-esp) as a systemd user service.
package service

import (
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
)

// Unit is one daemon's systemd user unit.
type Unit struct {
	Name        string // tft-monitor.service
	Description string
}

func (u Unit) path() string {
	dir, _ := os.UserConfigDir()
	return filepath.Join(dir, "systemd", "user", u.Name)
}

func systemctl(args ...string) error {
	cmd := exec.Command("systemctl", append([]string{"--user"}, args...)...)
	cmd.Stdout, cmd.Stderr = os.Stdout, os.Stderr
	return cmd.Run()
}

// Install writes the unit for the running binary, started with args, and starts it (re-run after upgrading).
func (u Unit) Install(args ...string) error {
	exe, err := os.Executable()
	if err != nil {
		return err
	}
	if exe, err = filepath.EvalSymlinks(exe); err != nil {
		return err
	}
	unit := fmt.Sprintf(`[Unit]
Description=%s

[Service]
ExecStart=%s
Restart=always
RestartSec=3

[Install]
WantedBy=default.target
`, u.Description, strings.Join(append([]string{exe}, args...), " "))
	if err := os.MkdirAll(filepath.Dir(u.path()), 0o755); err != nil {
		return err
	}
	if err := os.WriteFile(u.path(), []byte(unit), 0o644); err != nil {
		return err
	}
	if err := systemctl("daemon-reload"); err != nil {
		return err
	}
	if err := systemctl("enable", "--now", u.Name); err != nil {
		return err
	}
	// optional: keep it running without an open login session / start at boot
	if err := exec.Command("loginctl", "enable-linger").Run(); err != nil {
		fmt.Println("note: could not enable lingering; the service starts at your first login instead")
	}
	fmt.Println("installed", u.path())
	return nil
}

// Uninstall stops the service and removes its unit.
func (u Unit) Uninstall() error {
	_ = systemctl("disable", "--now", u.Name)
	if err := os.Remove(u.path()); err != nil && !os.IsNotExist(err) {
		return err
	}
	_ = systemctl("daemon-reload")
	fmt.Println("removed", u.Name)
	return nil
}
