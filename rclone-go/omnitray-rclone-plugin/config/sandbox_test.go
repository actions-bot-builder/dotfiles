package config

import (
	"os"
	"testing"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/internal/testenv"
)

// TestDefaultDirs and the XDG path tests check that directories exist: without
// this they would create them in the developer's real home.
func TestMain(m *testing.M) {
	cleanup := testenv.Sandbox()
	code := m.Run()
	cleanup()
	os.Exit(code)
}
