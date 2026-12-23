//go:build !linux

package main

import "time"

// Use elapsed wall time on platforms without Linux's suspend-aware boot clock.
func bootTime() (time.Duration, error) {
	return time.Duration(time.Now().UnixNano()), nil
}
