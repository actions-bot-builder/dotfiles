//go:build !linux

package dotfiles

func lockWatchlistFiles(string) (func(), error) {
	return func() {}, nil
}
