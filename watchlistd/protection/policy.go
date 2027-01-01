// Deletion policy for protected media folders.
package protection

import (
	"errors"
	"path"
	"strings"
	"syscall"

	"golang.org/x/sys/unix"
)

// DefaultTempSuffix matches qBittorrent's incomplete-file suffix. The suffix is
// case-sensitive, as Linux filenames are.
const DefaultTempSuffix = ".!qB"

// ErrOperationDenied is returned when the protected-folder policy refuses a
// filesystem mutation.
var ErrOperationDenied = errors.New("operation denied by protected folder policy")

// Policy decides which filesystem mutations are allowed inside a protected
// folder. It is deliberately independent of FUSE so it can be unit tested.
type Policy struct {
	TempSuffix string
}

func NewPolicy(tempSuffix string) Policy {
	if tempSuffix == "" {
		tempSuffix = DefaultTempSuffix
	}
	return Policy{TempSuffix: tempSuffix}
}

func validRelativeName(name string) bool {
	return name != "" && name != "." && name != ".." && !strings.ContainsRune(name, '/')
}

func validRelativeDir(rel string) bool {
	if rel == "" || rel == "." {
		return true
	}
	if strings.HasPrefix(rel, "/") || strings.ContainsRune(rel, 0) {
		return false
	}
	cleaned := path.Clean(rel)
	return cleaned == rel && cleaned != ".." && !strings.HasPrefix(cleaned, "../")
}

func (p Policy) isTempName(name string) bool {
	return p.TempSuffix != "" && strings.HasSuffix(name, p.TempSuffix)
}

func isRegularFile(mode uint32) bool {
	return mode&unix.S_IFMT == unix.S_IFREG
}

// AllowUnlink permits deleting only a regular temporary file whose name ends
// with the configured suffix. Directories, symlinks and completed media stay
// protected.
func (p Policy) AllowUnlink(parentRel, name string, st *syscall.Stat_t) error {
	if !validRelativeDir(parentRel) || !validRelativeName(name) || st == nil {
		return ErrOperationDenied
	}
	if !isRegularFile(st.Mode) || !p.isTempName(name) {
		return ErrOperationDenied
	}
	return nil
}

// AllowRmdir permits removing an empty child directory. Emptiness is enforced
// by the underlying rmdir operation; the protected root itself is never a
// child of a node inside the mount.
func (p Policy) AllowRmdir(parentRel, name string) error {
	if !validRelativeDir(parentRel) || !validRelativeName(name) {
		return ErrOperationDenied
	}
	return nil
}

// AllowRename permits only a qBittorrent completion rename: a regular temporary
// file renamed to a destination that does not exist, with no exchange or
// whiteout flags.
func (p Policy) AllowRename(oldParentRel, oldName, newParentRel, newName string, src *syscall.Stat_t, destExists bool, flags uint32) error {
	if !validRelativeDir(oldParentRel) || !validRelativeDir(newParentRel) ||
		!validRelativeName(oldName) || !validRelativeName(newName) || src == nil {
		return ErrOperationDenied
	}
	if flags&unix.RENAME_EXCHANGE != 0 || flags&unix.RENAME_WHITEOUT != 0 {
		return ErrOperationDenied
	}
	if flags&^uint32(unix.RENAME_NOREPLACE) != 0 {
		return ErrOperationDenied
	}
	if destExists || !isRegularFile(src.Mode) || !p.isTempName(oldName) {
		return ErrOperationDenied
	}
	return nil
}

// AllowLink denies creating new hard links inside a protected folder.
func (p Policy) AllowLink(parentRel, name string) error {
	if !validRelativeDir(parentRel) || !validRelativeName(name) {
		return ErrOperationDenied
	}
	return ErrOperationDenied
}
