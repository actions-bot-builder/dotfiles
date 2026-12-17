//go:build !linux || !cgo

package main

import "runtime/debug"

func configurePlatformMemory() {
	debug.SetGCPercent(50)
}

func trimPlatformMemory() {
	debug.FreeOSMemory()
}
