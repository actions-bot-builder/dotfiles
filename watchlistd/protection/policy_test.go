package protection

import (
	"syscall"
	"testing"

	"github.com/stretchr/testify/require"
	"golang.org/x/sys/unix"
)

func regularMode() *syscall.Stat_t {
	return &syscall.Stat_t{Mode: syscall.S_IFREG | 0o644}
}

func TestPolicyUnlink(t *testing.T) {
	policy := NewPolicy("")
	cases := []struct {
		name      string
		parent    string
		entry     string
		mode      uint32
		wantAllow bool
	}{
		{"completed movie", "", "Movie.mkv", syscall.S_IFREG | 0o644, false},
		{"subtitle", "", "Movie.srt", syscall.S_IFREG | 0o644, false},
		{"temporary incomplete file", "", "Movie.mkv.!qB", syscall.S_IFREG | 0o644, true},
		{"lowercase suffix is case-sensitive", "", "Movie.mkv.!qb", syscall.S_IFREG | 0o644, false},
		{"symlink ending in suffix", "", "Movie.mkv.!qB", syscall.S_IFLNK | 0o777, false},
		{"directory ending in suffix", "", "folder.!qB", syscall.S_IFDIR | 0o755, false},
		{"parent traversal", "../outside", "Movie.mkv.!qB", syscall.S_IFREG | 0o644, false},
		{"dotdot name", "", "..", syscall.S_IFREG | 0o644, false},
		{"nested temp file", "sub/dir", "Movie.mkv.!qB", syscall.S_IFREG | 0o644, true},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			st := &syscall.Stat_t{Mode: tc.mode}
			err := policy.AllowUnlink(tc.parent, tc.entry, st)
			if tc.wantAllow {
				require.NoError(t, err)
			} else {
				require.ErrorIs(t, err, ErrOperationDenied)
			}
		})
	}
	require.ErrorIs(t, policy.AllowUnlink("", "Movie.mkv.!qB", nil), ErrOperationDenied)

	custom := NewPolicy(".!PART")
	require.NoError(t, custom.AllowUnlink("", "Movie.mkv.!PART", regularMode()))
	require.ErrorIs(t, custom.AllowUnlink("", "Movie.mkv.!qB", regularMode()), ErrOperationDenied)
}

func TestPolicyRmdirAndLink(t *testing.T) {
	policy := NewPolicy(".!qB")
	require.NoError(t, policy.AllowRmdir("", "empty"))
	require.NoError(t, policy.AllowRmdir("sub", "empty"))
	require.ErrorIs(t, policy.AllowRmdir("", ".."), ErrOperationDenied)
	require.ErrorIs(t, policy.AllowRmdir("../escape", "empty"), ErrOperationDenied)
	require.ErrorIs(t, policy.AllowLink("", "hard"), ErrOperationDenied)
	require.ErrorIs(t, policy.AllowLink("../escape", "hard"), ErrOperationDenied)
}

func TestPolicyRename(t *testing.T) {
	policy := NewPolicy("")
	regular := regularMode()
	directory := &syscall.Stat_t{Mode: syscall.S_IFDIR | 0o755}
	symlink := &syscall.Stat_t{Mode: syscall.S_IFLNK | 0o777}

	require.NoError(t, policy.AllowRename("", "Movie.mkv.!qB", "", "Movie.mkv", regular, false, 0))
	require.NoError(t, policy.AllowRename("", "Movie.mkv.!qB", "", "Movie.mkv", regular, false, uint32(unix.RENAME_NOREPLACE)))
	require.NoError(t, policy.AllowRename("sub", "Movie.mkv.!qB", "other", "Movie.mkv", regular, false, 0))

	denied := []struct {
		name       string
		oldParent  string
		oldName    string
		newParent  string
		newName    string
		src        *syscall.Stat_t
		destExists bool
		flags      uint32
	}{
		{"ordinary movie rename", "", "Movie.mkv", "", "Other.mkv", regular, false, 0},
		{"temp over existing destination", "", "Movie.mkv.!qB", "", "Movie.mkv", regular, true, 0},
		{"directory rename", "", "folder", "", "renamed", directory, false, 0},
		{"directory with suffix", "", "folder.!qB", "", "renamed", directory, false, 0},
		{"symlink rename", "", "link.mkv.!qB", "", "link.mkv", symlink, false, 0},
		{"exchange", "", "Movie.mkv.!qB", "", "Movie.mkv", regular, false, unix.RENAME_EXCHANGE},
		{"whiteout", "", "Movie.mkv.!qB", "", "Movie.mkv", regular, false, unix.RENAME_WHITEOUT},
		{"unknown flag", "", "Movie.mkv.!qB", "", "Movie.mkv", regular, false, unix.RENAME_NOREPLACE | unix.RENAME_EXCHANGE},
		{"traversal", "../escape", "Movie.mkv.!qB", "", "Movie.mkv", regular, false, 0},
		{"invalid new name", "", "Movie.mkv.!qB", "", "..", regular, false, 0},
	}
	for _, tc := range denied {
		t.Run(tc.name, func(t *testing.T) {
			err := policy.AllowRename(tc.oldParent, tc.oldName, tc.newParent, tc.newName, tc.src, tc.destExists, tc.flags)
			require.ErrorIs(t, err, ErrOperationDenied)
		})
	}
	require.ErrorIs(t, policy.AllowRename("", "Movie.mkv.!qB", "", "Movie.mkv", nil, false, 0), ErrOperationDenied)
}
