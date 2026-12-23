//go:build production

package main

import (
	"embed"
	"io/fs"
)

// The frontend is embedded only in production builds so `go test ./...` and
// `wails3 dev` work even when frontend/dist has been cleaned or not yet built.
//
//go:embed all:frontend/dist
var embeddedAssets embed.FS

var assets fs.FS = embeddedAssets
