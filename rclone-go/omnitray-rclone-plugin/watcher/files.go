// File existence, exclusion and sorting helpers for watched trees.

package watcher

import (
	"os"
	"slices"
	"strings"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/types"
	"github.com/samber/lo"
)

func FileExists(path string) bool {
	return fileExists(path)
}

func fileExists(path string) bool {
	_, err := os.Stat(path)
	return err == nil
}

func filterExcludeArgs(args []string) []string {
	var out []string
	for i := 0; i < len(args); i++ {
		if strings.HasPrefix(args[i], rcloneFlagExclude+"=") ||
			strings.HasPrefix(args[i], rcloneFlagExcludeFrom+"=") ||
			strings.HasPrefix(args[i], rcloneFlagExcludeIfPresent+"=") {
			out = append(out, args[i])
			continue
		}
		if (args[i] == rcloneFlagExclude || args[i] == rcloneFlagExcludeFrom || args[i] == rcloneFlagExcludeIfPresent) && i+1 < len(args) {
			out = append(out, args[i], args[i+1])
			i++
		}
	}
	return out
}

func shellJoin(args []string) string {
	return strings.Join(lo.Map(args, func(arg string, _ int) string { return omnitray.ShellQuote(arg) }), " ")
}

func sortFilesByModTime(files []types.FileChange) {
	// Sort by modification time descending (most recent first);
	// entries without a timestamp sort last. Equal keys (including two
	// timestamp-less entries) break by path so the order is deterministic and
	// the comparator stays a valid strict weak ordering.
	slices.SortFunc(files, func(left, right types.FileChange) int {
		switch {
		case left.ModifiedTime == nil && right.ModifiedTime == nil:
			return strings.Compare(left.Path, right.Path)
		case left.ModifiedTime == nil:
			return 1
		case right.ModifiedTime == nil:
			return -1
		default:
			if compared := right.ModifiedTime.Compare(*left.ModifiedTime); compared != 0 {
				return compared
			}
			return strings.Compare(left.Path, right.Path)
		}
	})
}
