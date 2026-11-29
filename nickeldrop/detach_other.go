//go:build !linux

package main

import "os/exec"

// detach: only the Kobo (Linux) needs a session of its own; elsewhere this is for testing.
func detach(cmd *exec.Cmd) {}
