// Resolves config and state paths for watched remotes.

package watcher

import "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"

// rcloneConfigPath returns a remote's per-remote rclone config path, resolving
// its symlinks only once. Status emissions and command builders ask for it
// constantly, and repeating filepath.EvalSymlinks there was a measurable share
// of the process's allocation and syscall churn. A config symlink re-pointed
// while the process runs is picked up on the next start.
func (w *Watcher) rcloneConfigPath(localPath string) string {
	w.configPathsMu.Lock()
	defer w.configPathsMu.Unlock()
	if path, ok := w.configPaths[localPath]; ok {
		return path
	}
	path := config.GetRcloneConfigPath(localPath)
	if w.configPaths == nil {
		w.configPaths = make(map[string]string)
	}
	w.configPaths[localPath] = path
	return path
}
