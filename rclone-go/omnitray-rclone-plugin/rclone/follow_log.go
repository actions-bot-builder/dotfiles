// Live rclone log preparation and terminal follow helpers.

package rclone

import (
	"fmt"
	"os"
	"path/filepath"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
)

// FollowLog creates the remote's live log if needed and opens a terminal that
// follows it with tail -F.
func FollowLog(logDir, localPath string, terminal TerminalRunner) error {
	logFile := config.RcloneLogPath(logDir, localPath)
	if err := os.MkdirAll(filepath.Dir(logFile), 0o750); err == nil {
		if _, err := os.Stat(logFile); os.IsNotExist(err) {
			_ = os.WriteFile(logFile, []byte{}, 0o600)
		}
	}
	cmd := fmt.Sprintf("tail -n 50 -F %s", omnitray.ShellQuote(logFile))
	return terminal.Run(cmd)
}
