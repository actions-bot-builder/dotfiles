// Launches kdialog to display the daily Hacker News digest.

package hackernews

import (
	"context"
	"fmt"
	"os"
	"os/exec"
)

const dialogTitle = "Hacker News Daily Digest"

func showKDialog(ctx context.Context, text string) error {
	file, err := os.CreateTemp("", "hackernews-digest-*.txt")
	if err != nil {
		return err
	}
	path := file.Name()
	defer func() {
		_ = os.Remove(path)
	}()
	if _, err := file.WriteString(text); err != nil {
		_ = file.Close()
		return err
	}
	if err := file.Close(); err != nil {
		return err
	}
	cmd := exec.CommandContext(ctx, "kdialog", "--title", dialogTitle, "--textbox", path, "900", "600")
	if err := cmd.Run(); err != nil {
		return fmt.Errorf("kdialog: %w", err)
	}
	return nil
}
