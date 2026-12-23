package watcher

import (
	"os"
	"testing"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/internal/testenv"
)

func TestMain(m *testing.M) {
	cleanup := testenv.Sandbox()
	code := m.Run()
	cleanup()
	os.Exit(code)
}
