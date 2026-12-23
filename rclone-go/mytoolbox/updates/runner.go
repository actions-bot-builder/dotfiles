// Builds terminal install scripts for package updates.

package updates

import (
	"fmt"
	"strings"

	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
)

// buildTerminalScript creates a bash script executed inside foot that:
//   - optionally hashes ChangeCheckPath before/after InstallCmd,
//   - pauses for Enter if InstallCmd or PostInstallCmd fails,
//   - runs PostInstallCmd only when ChangeCheckPath changed (or is unset),
//   - execs FollowLogsCmd to keep foot open streaming logs until Ctrl+C,
//   - otherwise exits 0 so foot closes automatically.
func buildTerminalScript(item config.UpdateItem, installedVer, latestVer string) string {
	var b strings.Builder

	if installedVer != "" && latestVer != "" {
		fmt.Fprintf(&b, "printf '=== Updating %%s (%%s -> %%s) ===\\n' %s %s %s; ",
			omnitray.ShellQuote(item.Name),
			omnitray.ShellQuote(installedVer),
			omnitray.ShellQuote(latestVer))
	} else {
		fmt.Fprintf(&b, "printf '=== Updating %%s ===\\n' %s; ", omnitray.ShellQuote(item.Name))
	}

	changePath := strings.TrimSpace(item.ChangeCheckPath)
	hasPostStep := strings.TrimSpace(item.PostInstallCmd) != "" || strings.TrimSpace(item.FollowLogsCmd) != ""
	checkChange := changePath != "" && hasPostStep
	if checkChange {
		fmt.Fprintf(&b, "_upd_path=%s; _upd_before=''; ", omnitray.ShellQuote(changePath))
		b.WriteString("if [[ -e \"$_upd_path\" ]]; then _upd_before=\"$(sha256sum \"$_upd_path\" | awk '{print $1}')\"; fi; ")
	}

	fmt.Fprintf(&b, "( %s ); _upd_rc=$?; ", item.InstallCmd)
	b.WriteString("if [[ $_upd_rc -ne 0 ]]; then echo; printf 'Update failed with exit code %s\n' \"$_upd_rc\"; read -r -p 'Press Enter to close terminal...' _; exit $_upd_rc; fi; ")

	if checkChange {
		b.WriteString("_upd_after=''; if [[ -e \"$_upd_path\" ]]; then _upd_after=\"$(sha256sum \"$_upd_path\" | awk '{print $1}')\"; fi; ")
		b.WriteString("if [[ \"$_upd_before\" != \"$_upd_after\" ]]; then ")
		appendPostInstallAndFollow(&b, item)
		b.WriteString("else echo 'Target binary unchanged; skipping post-install.'; fi")
	} else {
		appendPostInstallAndFollow(&b, item)
	}

	return b.String()
}

func appendPostInstallAndFollow(b *strings.Builder, item config.UpdateItem) {
	postCmd := strings.TrimSpace(item.PostInstallCmd)
	followCmd := strings.TrimSpace(item.FollowLogsCmd)

	if postCmd != "" {
		b.WriteString("echo; echo '=== Running post-install ==='; ")
		fmt.Fprintf(b, "( %s ); _upd_post_rc=$?; ", postCmd)
		b.WriteString("if [[ $_upd_post_rc -ne 0 ]]; then echo; printf 'Post-install failed with exit code %s\n' \"$_upd_post_rc\"; read -r -p 'Press Enter to close terminal...' _; exit $_upd_post_rc; fi; ")
	}

	if followCmd != "" {
		b.WriteString("echo; echo '=== Following logs (Ctrl+C to close) ==='; ")
		fmt.Fprintf(b, "exec bash -c %s; ", omnitray.ShellQuote(followCmd))
	}
}
