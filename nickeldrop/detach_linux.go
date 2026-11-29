package main

import (
	"os/exec"
	"syscall"
)

// detach starts the command in its own session, so it isn't stopped when the poll that started it ends.
func detach(cmd *exec.Cmd) {
	cmd.SysProcAttr = &syscall.SysProcAttr{Setsid: true}
}
