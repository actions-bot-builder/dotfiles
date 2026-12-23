//go:build !unix

package versioncheck

import "os/exec"

func detachProcess(*exec.Cmd) {}
