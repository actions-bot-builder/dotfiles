// go-fuse loopback filesystem with the protected-folder deletion policy.
package protection

import (
	"context"
	"errors"
	"fmt"
	"log/slog"
	"path/filepath"
	"syscall"
	"time"

	"github.com/hanwen/go-fuse/v2/fs"
	"github.com/hanwen/go-fuse/v2/fuse"
	"golang.org/x/sys/unix"
)

// BlockedOperation is an audit record for a mutation refused by the policy.
type BlockedOperation struct {
	Operation string `json:"operation"`
	Path      string `json:"path"`
	UID       uint32 `json:"uid"`
	PID       uint32 `json:"pid"`
	Err       error  `json:"-"`
}

type protectedFS struct {
	fsName    string
	policy    Policy
	logger    *slog.Logger
	onBlocked func(BlockedOperation)
}

type protectedNode struct {
	*fs.LoopbackNode
	fsys *protectedFS
}

const protectionFSTypeName = "omnitray-protect"

func protectedFSName(folderID string) string {
	return protectionFSTypeName + ":" + folderID
}

func newProtectedRoot(fsys *protectedFS, backing string) (fs.InodeEmbedder, error) {
	var st syscall.Stat_t
	if err := syscall.Lstat(backing, &st); err != nil {
		return nil, fmt.Errorf("stat protected backing directory: %w", err)
	}
	rootData := &fs.LoopbackRoot{
		Path: backing,
		Dev:  st.Dev,
	}
	root := &protectedNode{
		LoopbackNode: &fs.LoopbackNode{RootData: rootData},
		fsys:         fsys,
	}
	rootData.RootNode = root
	return root, nil
}

var _ fs.NodeWrapChilder = (*protectedNode)(nil)

// WrapChild gives every loopback child node the protection policy callbacks.
func (n *protectedNode) WrapChild(_ context.Context, ops fs.InodeEmbedder) fs.InodeEmbedder {
	inner, ok := ops.(*fs.LoopbackNode)
	if !ok {
		return ops
	}
	return &protectedNode{
		LoopbackNode: inner,
		fsys:         n.fsys,
	}
}

func rootRelativeDir(rel string) string {
	if rel == "." || rel == "/" {
		return ""
	}
	return rel
}

func (n *protectedNode) relDir() string {
	root := n.RootData.RootNode.EmbeddedInode()
	return rootRelativeDir(n.Path(root))
}

func (n *protectedNode) backingChild(name string) string {
	return filepath.Join(n.RootData.Path, n.relDir(), name)
}

func (n *protectedNode) childRel(name string) string {
	rel := n.relDir()
	if rel == "" {
		return name
	}
	return filepath.ToSlash(filepath.Join(rel, name))
}

func (n *protectedNode) blocked(ctx context.Context, operation, childRel string, err error) {
	record := BlockedOperation{Operation: operation, Path: childRel, Err: err}
	if caller, ok := fuse.FromContext(ctx); ok {
		record.UID = caller.Uid
		record.PID = caller.Pid
	}
	if n.fsys.logger != nil {
		n.fsys.logger.Warn("protected folder blocked operation",
			"operation", operation, "path", childRel, "uid", record.UID, "pid", record.PID, "error", err)
	}
	if n.fsys.onBlocked != nil {
		n.fsys.onBlocked(record)
	}
}

var _ = (fs.NodeUnlinker)((*protectedNode)(nil))

func (n *protectedNode) Unlink(ctx context.Context, name string) syscall.Errno {
	path := n.backingChild(name)
	var st syscall.Stat_t
	if err := syscall.Lstat(path, &st); err != nil {
		return fs.ToErrno(err)
	}
	if err := n.fsys.policy.AllowUnlink(n.relDir(), name, &st); err != nil {
		n.blocked(ctx, "unlink", n.childRel(name), err)
		return syscall.EPERM
	}
	return n.LoopbackNode.Unlink(ctx, name)
}

var _ = (fs.NodeRmdirer)((*protectedNode)(nil))

func (n *protectedNode) Rmdir(ctx context.Context, name string) syscall.Errno {
	if err := n.fsys.policy.AllowRmdir(n.relDir(), name); err != nil {
		n.blocked(ctx, "rmdir", n.childRel(name), err)
		return syscall.EPERM
	}
	return n.LoopbackNode.Rmdir(ctx, name)
}

var _ = (fs.NodeRenamer)((*protectedNode)(nil))

func (n *protectedNode) Rename(ctx context.Context, name string, newParent fs.InodeEmbedder, newName string, flags uint32) syscall.Errno {
	newNode, ok := newParent.(*protectedNode)
	if !ok || newNode.fsys != n.fsys || newNode.RootData != n.RootData {
		return syscall.EXDEV
	}
	oldPath := n.backingChild(name)
	var st syscall.Stat_t
	if err := syscall.Lstat(oldPath, &st); err != nil {
		return fs.ToErrno(err)
	}
	destPath := newNode.backingChild(newName)
	destExists := false
	var destStat syscall.Stat_t
	if err := syscall.Lstat(destPath, &destStat); err != nil {
		if !errors.Is(err, syscall.ENOENT) {
			return fs.ToErrno(err)
		}
	} else {
		destExists = true
	}
	if err := n.fsys.policy.AllowRename(n.relDir(), name, newNode.relDir(), newName, &st, destExists, flags); err != nil {
		n.blocked(ctx, "rename", n.childRel(name)+" -> "+newNode.childRel(newName), err)
		return syscall.EPERM
	}
	// Always use NOREPLACE at the syscall layer so a completion rename cannot
	// destroy a destination created between the policy check and the rename.
	return n.LoopbackNode.Rename(ctx, name, newParent, newName, unix.RENAME_NOREPLACE)
}

var _ = (fs.NodeLinker)((*protectedNode)(nil))

func (n *protectedNode) Link(ctx context.Context, _ fs.InodeEmbedder, name string, _ *fuse.EntryOut) (*fs.Inode, syscall.Errno) {
	err := n.fsys.policy.AllowLink(n.relDir(), name)
	n.blocked(ctx, "link", n.childRel(name), err)
	return nil, syscall.EPERM
}

// mountInstance owns one FUSE server and its wait-completion channel.
type mountInstance struct {
	folderID   string
	fsName     string
	mountpoint string
	server     *fuse.Server
	done       chan struct{}
}

func mountProtectedFolder(id, backing, mountpoint string, policy Policy, logger *slog.Logger, onBlocked func(BlockedOperation)) (*mountInstance, error) {
	fsys := &protectedFS{
		fsName:    protectedFSName(id),
		policy:    policy,
		logger:    logger,
		onBlocked: onBlocked,
	}
	root, err := newProtectedRoot(fsys, backing)
	if err != nil {
		return nil, err
	}
	options := &fs.Options{
		FsName:       fsys.fsName,
		Name:         protectionFSTypeName,
		Options:      []string{"nosuid", "nodev", "default_permissions"},
		MaxWrite:     1 << 20,
		MaxReadAhead: 128 * 1024,
	}
	server, err := fs.Mount(mountpoint, root, options)
	if err != nil {
		return nil, fmt.Errorf("mount protected folder %s: %w", mountpoint, err)
	}
	instance := &mountInstance{
		folderID:   id,
		fsName:     fsys.fsName,
		mountpoint: mountpoint,
		server:     server,
		done:       make(chan struct{}),
	}
	go func() {
		defer close(instance.done)
		server.Wait()
	}()
	if !verifyProtectedMount(mountpoint, fsys.fsName) {
		_ = server.Unmount()
		select {
		case <-instance.done:
		case <-time.After(5 * time.Second):
		}
		return nil, fmt.Errorf("FUSE mount verification failed for %s", mountpoint)
	}
	return instance, nil
}

func (i *mountInstance) unmount(ctx context.Context) error {
	if verifyProtectedMount(i.mountpoint, i.fsName) {
		if err := i.server.Unmount(); err != nil {
			if fallbackErr := unmountPath(ctx, i.mountpoint); fallbackErr != nil {
				return fmt.Errorf("unmount protected folder %s: %w", i.mountpoint, err)
			}
		}
	}
	waitCtx, cancel := context.WithTimeout(ctx, 5*time.Second)
	defer cancel()
	select {
	case <-i.done:
	case <-waitCtx.Done():
		return fmt.Errorf("timed out waiting for protected folder %s to unmount", i.mountpoint)
	}
	if verifyProtectedMount(i.mountpoint, i.fsName) {
		return fmt.Errorf("protected folder %s is still mounted", i.mountpoint)
	}
	return nil
}

func (i *mountInstance) alive() bool {
	if !verifyProtectedMount(i.mountpoint, i.fsName) {
		return false
	}
	select {
	case <-i.done:
		return false
	default:
		return true
	}
}
