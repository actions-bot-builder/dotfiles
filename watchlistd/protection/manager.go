// Reconciliation, mount lifecycle, recovery, and authorized deletion for
// protected media folders.
package protection

import (
	"context"
	"errors"
	"fmt"
	"log/slog"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"sync"
	"sync/atomic"
	"syscall"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	"github.com/fsnotify/fsnotify"
)

const backingDirName = ".omnitray-protected"

var (
	ErrFolderNotFound   = errors.New("protected folder not found")
	ErrNotProtectedPath = errors.New("path is not inside a protected folder")
	ErrConfirmRequired  = errors.New("deletion requires explicit confirmation")
)

// Options configures a Manager. Empty fields take production defaults.
type Options struct {
	StateDir           string
	MarkerFiles        []string
	TempSuffix         string
	ReconcileInterval  time.Duration
	DisableMarkerWatch bool
}

// Manager owns all protected-folder mounts in this daemon.
type Manager struct {
	opts         Options
	policy       Policy
	registryPath string
	logger       *slog.Logger

	mu       sync.Mutex
	registry *Registry
	mounts   map[string]*mountInstance
	lastSave error

	blockedCount atomic.Uint64
	blockedMu    sync.Mutex
	lastBlocked  *BlockedOperation

	kick      chan struct{}
	closeOnce sync.Once
}

func NewManager(opts Options) *Manager {
	if opts.TempSuffix == "" {
		opts.TempSuffix = DefaultTempSuffix
	}
	if opts.ReconcileInterval <= 0 {
		opts.ReconcileInterval = 30 * time.Second
	}
	if opts.MarkerFiles == nil {
		opts.MarkerFiles = DefaultMarkerFiles()
	}
	registryPath := RegistryPath(opts.StateDir)
	manager := &Manager{
		opts:         opts,
		policy:       NewPolicy(opts.TempSuffix),
		registryPath: registryPath,
		logger:       slog.Default(),
		registry:     LoadRegistry(registryPath),
		mounts:       map[string]*mountInstance{},
		kick:         make(chan struct{}, 1),
	}
	if manager.registry.LoadError != nil {
		manager.logger.Error("protected folders: registry unavailable",
			"path", registryPath, "error", manager.registry.LoadError)
	}
	return manager
}

func (m *Manager) Kick() {
	select {
	case m.kick <- struct{}{}:
	default:
	}
}

// Run watches marker files and reconciles protection until ctx is cancelled.
func (m *Manager) Run(ctx context.Context) {
	var watcherDone sync.WaitGroup
	if !m.opts.DisableMarkerWatch {
		watcherDone.Go(func() {
			m.watchMarkers(ctx)
		})
	}
	if err := m.Reconcile(ctx); err != nil {
		m.logger.Warn("protected folders: startup reconciliation failed", "error", err)
	}
	ticker := time.NewTicker(m.opts.ReconcileInterval)
	defer ticker.Stop()
	for {
		select {
		case <-ctx.Done():
			m.CloseContext(ctx)
			watcherDone.Wait()
			return
		case <-ticker.C:
			if err := m.Reconcile(ctx); err != nil {
				m.logger.Warn("protected folders: periodic reconciliation failed", "error", err)
			}
		case <-m.kick:
			if err := m.Reconcile(ctx); err != nil {
				m.logger.Warn("protected folders: marker reconciliation failed", "error", err)
			}
		}
	}
}

// Close unmounts active FUSE servers but deliberately leaves the backing
// directories hidden. Protection remains fail-closed across a service stop or
// crash until an explicit Unprotect restores the folder.
func (m *Manager) Close() {
	m.CloseContext(context.Background())
}

// CloseContext unmounts active FUSE servers with a bounded shutdown context.
func (m *Manager) CloseContext(ctx context.Context) {
	m.closeOnce.Do(func() {
		m.mu.Lock()
		defer m.mu.Unlock()
		shutdownCtx, cancel := context.WithTimeout(context.WithoutCancel(ctx), 15*time.Second)
		defer cancel()
		ctx = shutdownCtx
		for id, instance := range m.mounts {
			if err := instance.unmount(ctx); err != nil {
				m.logger.Error("protected folders: unmount on shutdown failed",
					"folder_id", id, "error", err)
				continue
			}
			delete(m.mounts, id)
		}
	})
}

func markerRelevant(path string, files []string) bool {
	clean := filepath.Clean(path)
	for _, file := range files {
		if clean == filepath.Clean(file) || filepath.Dir(clean) == filepath.Dir(file) {
			return true
		}
	}
	return false
}

func addWatch(watcher *fsnotify.Watcher, watched map[string]struct{}, target string) {
	target = filepath.Clean(target)
	if _, ok := watched[target]; ok {
		return
	}
	if err := watcher.Add(target); err == nil {
		watched[target] = struct{}{}
	}
}

func (m *Manager) refreshMarkerWatches(watcher *fsnotify.Watcher, watched map[string]struct{}) {
	for _, file := range m.opts.MarkerFiles {
		addWatch(watcher, watched, filepath.Dir(file))
		addWatch(watcher, watched, file)
		if resolved, err := filepath.EvalSymlinks(file); err == nil {
			addWatch(watcher, watched, resolved)
			addWatch(watcher, watched, filepath.Dir(resolved))
		}
	}
}

func (m *Manager) watchMarkers(ctx context.Context) {
	watcher, err := fsnotify.NewWatcher()
	if err != nil {
		m.logger.Warn("protected folders: marker watcher unavailable", "error", err)
		return
	}
	defer func() { _ = watcher.Close() }()
	watched := map[string]struct{}{}
	m.refreshMarkerWatches(watcher, watched)
	for {
		select {
		case <-ctx.Done():
			return
		case event, ok := <-watcher.Events:
			if !ok {
				return
			}
			m.refreshMarkerWatches(watcher, watched)
			if markerRelevant(event.Name, m.opts.MarkerFiles) {
				m.Kick()
			}
		case _, ok := <-watcher.Errors:
			if !ok {
				return
			}
		}
	}
}

func (m *Manager) saveLocked() error {
	if err := m.registry.Save(m.registryPath); err != nil {
		m.lastSave = err
		m.logger.Error("protected folders: save registry failed", "path", m.registryPath, "error", err)
		return err
	}
	m.lastSave = nil
	return nil
}

func utcNow() time.Time {
	return time.Now().UTC()
}

func isDirectory(path string) bool {
	info, err := os.Lstat(path)
	return err == nil && info.IsDir() && info.Mode()&os.ModeSymlink == 0
}

func directoryEmpty(path string) (bool, error) {
	entries, err := os.ReadDir(path)
	if err != nil {
		return false, err
	}
	return len(entries) == 0, nil
}

func canonicalPath(path string) (string, error) {
	clean := filepath.Clean(omnitray.ExpandPath(strings.TrimSpace(path)))
	if clean == "" || !filepath.IsAbs(clean) {
		return "", fmt.Errorf("path must be absolute: %q", path)
	}
	resolved, err := filepath.EvalSymlinks(clean)
	if err != nil {
		return "", err
	}
	return filepath.Clean(resolved), nil
}

func resolveParentTarget(path string) (string, error) {
	clean := filepath.Clean(omnitray.ExpandPath(strings.TrimSpace(path)))
	if clean == "" || !filepath.IsAbs(clean) || clean == string(filepath.Separator) {
		return "", fmt.Errorf("invalid path: %q", path)
	}
	parent, err := filepath.EvalSymlinks(filepath.Dir(clean))
	if err != nil {
		return "", err
	}
	return filepath.Join(parent, filepath.Base(clean)), nil
}

func (m *Manager) findFolderByCanonicalLocked(canonical string) (string, Folder, bool) {
	for id, folder := range m.registry.Folders {
		if folder.CanonicalPath == canonical || folder.MountPoint == canonical || folder.Path == canonical {
			return id, folder, true
		}
	}
	return "", Folder{}, false
}

func (m *Manager) markerCanonicalMap() map[string]string {
	result := map[string]string{}
	for _, marker := range LoadMarkers(m.opts.MarkerFiles) {
		resolved, err := canonicalPath(marker)
		if err != nil || !isDirectory(resolved) {
			// Missing or non-directory marker entries are ignored until they
			// exist as ordinary directories.
			continue
		}
		result[resolved] = marker
	}
	return result
}

func sortedFolderIDs(folders map[string]Folder) []string {
	ids := make([]string, 0, len(folders))
	for id := range folders {
		ids = append(ids, id)
	}
	slices.SortFunc(ids, func(a, b string) int {
		pa, pb := folders[a].CanonicalPath, folders[b].CanonicalPath
		if len(pa) != len(pb) {
			if len(pa) < len(pb) {
				return -1
			}
			return 1
		}
		return strings.Compare(a, b)
	})
	return ids
}

func (m *Manager) currentMarkerSet() (map[string]string, error) {
	if m.registry.ReadOnly {
		if m.registry.LoadError != nil {
			return nil, fmt.Errorf("protected-folder registry unavailable: %w", m.registry.LoadError)
		}
		return nil, ErrRegistryReadOnly
	}
	return m.markerCanonicalMap(), nil
}

// Reconcile drives desired state from markers/manual entries into real mounts.
func (m *Manager) Reconcile(ctx context.Context) error {
	m.mu.Lock()
	defer m.mu.Unlock()
	return m.reconcileLocked(ctx)
}

func (m *Manager) reconcileLocked(ctx context.Context) error {
	markers, err := m.currentMarkerSet()
	if err != nil {
		return err
	}
	changed := false
	now := utcNow()

	// Discover newly marked folders. Marker removal never removes protection:
	// existing records are sticky until explicit unprotect.
	for canonical, marker := range markers {
		if _, _, ok := m.findFolderByCanonicalLocked(canonical); ok {
			continue
		}
		id, idErr := newFolderID()
		if idErr != nil {
			return idErr
		}
		var st syscall.Stat_t
		var mode uint32
		var uid, gid uint32
		if err := syscall.Lstat(canonical, &st); err == nil {
			mode = st.Mode & 0o7777
			uid, gid = st.Uid, st.Gid
		}
		m.registry.Folders[id] = Folder{
			ID:            id,
			Path:          marker,
			CanonicalPath: canonical,
			MountPoint:    canonical,
			UID:           uid,
			GID:           gid,
			Mode:          mode,
			Source:        SourceMPV,
			State:         StateDiscovered,
			CreatedAt:     now,
			UpdatedAt:     now,
		}
		changed = true
	}

	// Drop expired unprotect suppressions once the marker is gone.
	for id, folder := range m.registry.Folders {
		if folder.Suppressed {
			if _, stillMarked := markers[folder.CanonicalPath]; !stillMarked {
				if instance, mounted := m.mounts[id]; mounted {
					_ = instance.unmount(ctx)
					delete(m.mounts, id)
				}
				delete(m.registry.Folders, id)
				changed = true
			}
		}
	}

	// Finish an interrupted unprotect before handling desired mounts.
	for _, id := range sortedFolderIDs(m.registry.Folders) {
		folder := m.registry.Folders[id]
		if !folder.Suppressed {
			continue
		}
		if folder.State == StateUnprotecting || folder.BackingPath != "" || m.mounts[id] != nil {
			if err := m.restoreLocked(ctx, id); err != nil {
				folder = m.registry.Folders[id]
				folder.State = StateFailed
				folder.LastError = err.Error()
				folder.UpdatedAt = utcNow()
				m.registry.Folders[id] = folder
				m.logger.Error("protected folders: recovery of unprotect failed", "path", folder.Path, "error", err)
				changed = true
				continue
			}
			folder = m.registry.Folders[id]
			folder.State = StateUnprotected
			folder.LastError = ""
			folder.UpdatedAt = utcNow()
			m.registry.Folders[id] = folder
			changed = true
			if _, stillMarked := markers[folder.CanonicalPath]; !stillMarked {
				delete(m.registry.Folders, id)
			}
		}
	}

	// If a desired parent now covers an already-protected child, restore the
	// child first so the parent has no nested FUSE mount inside its tree.
	desiredIDs := make([]string, 0, len(m.registry.Folders))
	for _, id := range sortedFolderIDs(m.registry.Folders) {
		if !m.registry.Folders[id].Suppressed {
			desiredIDs = append(desiredIDs, id)
		}
	}
	for index, parentID := range desiredIDs {
		parent := m.registry.Folders[parentID]
		for _, childID := range desiredIDs[index+1:] {
			child := m.registry.Folders[childID]
			if child.CanonicalPath == parent.CanonicalPath || !pathWithin(parent.CanonicalPath, child.CanonicalPath) {
				continue
			}
			if child.BackingPath != "" || m.mounts[childID] != nil {
				if err := m.restoreLocked(ctx, childID); err != nil {
					m.logger.Warn("protected folders: could not flatten nested protected folder",
						"parent", parent.CanonicalPath, "child", child.CanonicalPath, "error", err)
					continue
				}
				child = m.registry.Folders[childID]
				child.State = StateInherited
				child.LastError = ""
				child.UpdatedAt = utcNow()
				m.registry.Folders[childID] = child
				changed = true
			}
		}
	}

	// Activate parent entries before descendants; descendants under a
	// successfully protected ancestor are reported as inherited.
	for _, id := range sortedFolderIDs(m.registry.Folders) {
		if ctx.Err() != nil {
			break
		}
		folder := m.registry.Folders[id]
		if folder.Suppressed {
			continue
		}
		inherited := false
		inheritedFrom := ""
		for otherID, other := range m.registry.Folders {
			if otherID == id || other.Suppressed {
				continue
			}
			if other.CanonicalPath == folder.CanonicalPath || !pathWithin(other.CanonicalPath, folder.CanonicalPath) {
				continue
			}
			if other.State == StateProtected || other.State == StateInherited {
				if other.State == StateInherited {
					// An inherited ancestor is only truly protected when its own
					// ancestor mount exists; effectiveProtection verifies that.
					if !m.effectiveProtectedLocked(otherID) {
						continue
					}
				} else if !m.folderVerifiedLocked(other) {
					continue
				}
				inherited = true
				inheritedFrom = other.CanonicalPath
				break
			}
		}
		if inherited {
			if folder.State != StateInherited || folder.BackingPath != "" || folder.LastError == "" {
				folder.State = StateInherited
				folder.BackingPath = ""
				folder.LastError = "covered by protected parent " + inheritedFrom
				folder.UpdatedAt = utcNow()
				m.registry.Folders[id] = folder
				changed = true
			}
			continue
		}
		if folder.State == StateInherited {
			folder.State = StateDiscovered
			folder.LastError = ""
			m.registry.Folders[id] = folder
			changed = true
		}
		before := m.folderSnapshot(id)
		if err := m.ensureProtectedLocked(ctx, id); err != nil {
			m.logger.Warn("protected folders: ensure protection failed", "path", folder.CanonicalPath, "error", err)
		}
		after := m.folderSnapshot(id)
		if before != after {
			changed = true
		}
	}
	if changed {
		if err := m.saveLocked(); err != nil {
			return err
		}
	}
	return nil
}

func (m *Manager) folderSnapshot(id string) string {
	folder, ok := m.registry.Folders[id]
	if !ok {
		return ""
	}
	return strings.Join([]string{
		folder.State, folder.BackingPath, folder.MountPoint, folder.LastError,
		fmt.Sprint(folder.UpdatedAt.UnixNano()),
	}, "|")
}

func (m *Manager) folderVerifiedLocked(folder Folder) bool {
	if folder.State != StateProtected {
		return false
	}
	return verifyProtectedMount(folder.MountPoint, protectedFSName(folder.ID))
}

func (m *Manager) effectiveProtectedLocked(id string) bool {
	folder, ok := m.registry.Folders[id]
	if !ok || folder.Suppressed {
		return false
	}
	if folder.State == StateProtected {
		return m.folderVerifiedLocked(folder)
	}
	if folder.State != StateInherited {
		return false
	}
	for otherID, other := range m.registry.Folders {
		if otherID == id || other.Suppressed {
			continue
		}
		if other.CanonicalPath != folder.CanonicalPath && pathWithin(other.CanonicalPath, folder.CanonicalPath) {
			if m.effectiveProtectedLocked(otherID) {
				return true
			}
		}
	}
	return false
}

func (m *Manager) failFolderLocked(id string, cause error) error {
	folder := m.registry.Folders[id]
	folder.State = StateFailed
	folder.LastError = cause.Error()
	folder.UpdatedAt = utcNow()
	m.registry.Folders[id] = folder
	if err := m.saveLocked(); err != nil {
		return errors.Join(cause, err)
	}
	return cause
}

func (m *Manager) ensureProtectedLocked(ctx context.Context, id string) error {
	folder, ok := m.registry.Folders[id]
	if !ok {
		return ErrFolderNotFound
	}
	fsName := protectedFSName(folder.ID)
	if folder.MountPoint == "" {
		folder.MountPoint = folder.CanonicalPath
	}
	if folder.CanonicalPath == "" {
		folder.CanonicalPath = folder.MountPoint
	}
	if folder.Path == "" {
		folder.Path = folder.CanonicalPath
	}
	m.registry.Folders[id] = folder

	if instance, mounted := m.mounts[id]; mounted {
		if instance.alive() {
			if folder.State != StateProtected || folder.LastError != "" {
				folder.State = StateProtected
				folder.LastError = ""
				folder.UpdatedAt = utcNow()
				m.registry.Folders[id] = folder
			}
			return nil
		}
		_ = instance.unmount(ctx)
		delete(m.mounts, id)
	}

	mounts, err := ReadMounts()
	if err != nil {
		return m.failFolderLocked(id, err)
	}
	if current, mounted := mountAt(mounts, folder.MountPoint); mounted {
		if current.Source == fsName {
			if unmountErr := unmountPath(ctx, folder.MountPoint); unmountErr != nil {
				return m.failFolderLocked(id, unmountErr)
			}
			mounts, err = ReadMounts()
			if err != nil {
				return m.failFolderLocked(id, err)
			}
		} else {
			return m.failFolderLocked(id, fmt.Errorf("another filesystem is mounted at %s (%s)", folder.MountPoint, current.Source))
		}
	}

	if folder.BackingPath != "" {
		if info, backingErr := os.Lstat(folder.BackingPath); backingErr == nil && info.IsDir() {
			return m.mountExistingBackingLocked(ctx, id)
		}
		// A previous lifecycle may have restored the folder without updating
		// the registry. Only re-adopt it when the public path has real content;
		// an empty folder with a missing backing is a failed protection state.
		if info, mountErr := os.Lstat(folder.MountPoint); mountErr == nil && info.IsDir() {
			if empty, readErr := directoryEmpty(folder.MountPoint); readErr == nil && !empty {
				folder.BackingPath = ""
				m.registry.Folders[id] = folder
			} else {
				return m.failFolderLocked(id, errors.New("protected backing directory is missing"))
			}
		} else if mountErr != nil && errors.Is(mountErr, os.ErrNotExist) {
			return m.failFolderLocked(id, errors.New("protected folder and backing directory are missing"))
		} else {
			return m.failFolderLocked(id, fmt.Errorf("inspect protected folder: %w", mountErr))
		}
	}

	info, err := os.Lstat(folder.MountPoint)
	if err != nil {
		return m.failFolderLocked(id, fmt.Errorf("inspect protected folder %s: %w", folder.MountPoint, err))
	}
	if info.Mode()&os.ModeSymlink != 0 || !info.IsDir() {
		return m.failFolderLocked(id, fmt.Errorf("protected folder %s is not an ordinary directory", folder.MountPoint))
	}
	if current, mounted := mountAt(mounts, folder.MountPoint); mounted {
		return m.failFolderLocked(id, fmt.Errorf("protected folder %s is itself a mountpoint (%s)", folder.MountPoint, current.Source))
	}
	if nested := mountsUnder(mounts, folder.MountPoint); len(nested) > 0 {
		return m.failFolderLocked(id, fmt.Errorf("protected folder %s contains nested mountpoint %s", folder.MountPoint, nested[0].MountPoint))
	}
	uses := ActiveHandlesUnder(folder.MountPoint, os.Getpid())
	if len(uses) > 0 {
		folder.State = StateRecoveryPending
		folder.LastError = fmt.Sprintf("waiting for open handle from pid %d at %s", uses[0].PID, uses[0].Path)
		folder.UpdatedAt = utcNow()
		m.registry.Folders[id] = folder
		_ = m.saveLocked()
		return errors.New(folder.LastError)
	}

	var st syscall.Stat_t
	if err := syscall.Lstat(folder.MountPoint, &st); err != nil {
		return m.failFolderLocked(id, err)
	}
	fsMount, ok := filesystemForPath(mounts, folder.MountPoint)
	if !ok {
		return m.failFolderLocked(id, fmt.Errorf("resolve filesystem for %s", folder.MountPoint))
	}
	parent := filepath.Dir(folder.MountPoint)
	backingRoot := filepath.Join(parent, backingDirName)
	if err := os.MkdirAll(backingRoot, 0o700); err != nil {
		return m.failFolderLocked(id, fmt.Errorf("create protected backing root: %w", err))
	}
	// Btrfs subvolumes report a distinct anonymous st_dev from their parent
	// directories even though they live on the same mounted filesystem, so
	// compare mountinfo identity rather than st_dev when checking that the
	// hidden backing tree is on the protected folder's filesystem.
	backingMount, ok := filesystemForPath(mounts, backingRoot)
	if !ok || backingMount.ID != fsMount.ID {
		return m.failFolderLocked(id, fmt.Errorf("backing root %s is on a different filesystem than %s", backingRoot, folder.MountPoint))
	}
	if folder.ID == "" {
		newID, idErr := newFolderID()
		if idErr != nil {
			return m.failFolderLocked(id, idErr)
		}
		folder.ID = newID
	}
	backingParent := filepath.Join(backingRoot, folder.ID)
	if err := os.MkdirAll(backingParent, 0o700); err != nil {
		return m.failFolderLocked(id, fmt.Errorf("create protected backing parent: %w", err))
	}
	backingPath := filepath.Join(backingParent, "backing")
	if _, err := os.Lstat(backingPath); err == nil {
		return m.failFolderLocked(id, fmt.Errorf("backing path %s already exists", backingPath))
	} else if !errors.Is(err, os.ErrNotExist) {
		return m.failFolderLocked(id, err)
	}

	folder.CanonicalPath = filepath.Clean(folder.MountPoint)
	folder.BackingPath = backingPath
	folder.FSType = fsMount.FSType
	folder.FSUUID = filesystemUUID(fsMount.Source)
	folder.Dev = st.Dev
	folder.Ino = st.Ino
	folder.UID = st.Uid
	folder.GID = st.Gid
	folder.Mode = st.Mode & 0o7777
	if folder.Source == "" {
		folder.Source = SourceMPV
	}
	folder.State = StatePreparing
	folder.LastError = ""
	folder.UpdatedAt = utcNow()
	m.registry.Folders[id] = folder
	if err := m.saveLocked(); err != nil {
		return fmt.Errorf("persist protection activation: %w", err)
	}
	if err := os.Rename(folder.MountPoint, backingPath); err != nil {
		return m.failFolderLocked(id, fmt.Errorf("move folder to protected backing: %w", err))
	}
	folder = m.registry.Folders[id]
	folder.State = StateBackingReady
	folder.UpdatedAt = utcNow()
	m.registry.Folders[id] = folder
	_ = m.saveLocked()
	if err := os.Mkdir(folder.MountPoint, 0o700); err != nil {
		return m.failFolderLocked(id, fmt.Errorf("create protected mountpoint: %w", err))
	}
	folder = m.registry.Folders[id]
	folder.State = StateMounting
	folder.UpdatedAt = utcNow()
	m.registry.Folders[id] = folder
	_ = m.saveLocked()
	return m.mountBackingLocked(ctx, id)
}

func (m *Manager) mountExistingBackingLocked(ctx context.Context, id string) error {
	folder := m.registry.Folders[id]
	info, err := os.Lstat(folder.MountPoint)
	if errors.Is(err, os.ErrNotExist) {
		if mkErr := os.Mkdir(folder.MountPoint, 0o700); mkErr != nil {
			return m.failFolderLocked(id, fmt.Errorf("recreate protected mountpoint: %w", mkErr))
		}
	} else if err != nil {
		return m.failFolderLocked(id, err)
	} else if info.Mode()&os.ModeSymlink != 0 || !info.IsDir() {
		return m.failFolderLocked(id, fmt.Errorf("protected mountpoint %s is not a directory", folder.MountPoint))
	} else if empty, readErr := directoryEmpty(folder.MountPoint); readErr != nil {
		return m.failFolderLocked(id, readErr)
	} else if !empty {
		return m.failFolderLocked(id, fmt.Errorf("protected mountpoint %s is not empty", folder.MountPoint))
	}
	mounts, err := ReadMounts()
	if err != nil {
		return m.failFolderLocked(id, err)
	}
	if nested := mountsUnder(mounts, folder.MountPoint); len(nested) > 0 {
		return m.failFolderLocked(id, fmt.Errorf("protected mountpoint %s has nested mount %s", folder.MountPoint, nested[0].MountPoint))
	}
	folder.State = StateMounting
	folder.LastError = ""
	folder.UpdatedAt = utcNow()
	m.registry.Folders[id] = folder
	_ = m.saveLocked()
	return m.mountBackingLocked(ctx, id)
}

func (m *Manager) mountBackingLocked(ctx context.Context, id string) error {
	folder := m.registry.Folders[id]
	if _, exists := m.mounts[id]; exists {
		return nil
	}
	instance, err := mountProtectedFolder(folder.ID, folder.BackingPath, folder.MountPoint, m.policy, m.logger, m.recordBlocked)
	if err != nil {
		return m.failFolderLocked(id, err)
	}
	if !verifyProtectedMount(folder.MountPoint, protectedFSName(folder.ID)) {
		_ = instance.unmount(ctx)
		return m.failFolderLocked(id, fmt.Errorf("mount verification failed for %s", folder.MountPoint))
	}
	m.mounts[id] = instance
	folder = m.registry.Folders[id]
	folder.State = StateProtected
	folder.LastError = ""
	folder.UpdatedAt = utcNow()
	m.registry.Folders[id] = folder
	if err := m.saveLocked(); err != nil {
		m.logger.Error("protected folders: mount succeeded but registry save failed",
			"path", folder.Path, "error", err)
	}
	m.logger.Info("protected folders: folder protected", "path", folder.Path, "mountpoint", folder.MountPoint)
	return nil
}

func (m *Manager) recordBlocked(record BlockedOperation) {
	m.blockedCount.Add(1)
	m.blockedMu.Lock()
	copyRecord := record
	m.lastBlocked = &copyRecord
	m.blockedMu.Unlock()
}

// restoreLocked removes the FUSE mount and moves backing data back. It leaves
// final registry state updates to the caller.
func (m *Manager) restoreLocked(ctx context.Context, id string) error {
	folder, ok := m.registry.Folders[id]
	if !ok {
		return ErrFolderNotFound
	}
	if instance, mounted := m.mounts[id]; mounted {
		if err := instance.unmount(ctx); err != nil {
			return err
		}
		delete(m.mounts, id)
	}
	if verifyProtectedMount(folder.MountPoint, protectedFSName(folder.ID)) {
		if err := unmountPath(ctx, folder.MountPoint); err != nil {
			return err
		}
	}
	if folder.BackingPath == "" {
		return nil
	}
	backingInfo, err := os.Lstat(folder.BackingPath)
	if errors.Is(err, os.ErrNotExist) {
		folder.BackingPath = ""
		m.registry.Folders[id] = folder
		return nil
	}
	if err != nil {
		return err
	}
	if !backingInfo.IsDir() {
		return fmt.Errorf("protected backing %s is not a directory", folder.BackingPath)
	}
	if info, statErr := os.Lstat(folder.MountPoint); statErr == nil {
		if info.Mode()&os.ModeSymlink != 0 || !info.IsDir() {
			return fmt.Errorf("protected mountpoint %s is not a directory", folder.MountPoint)
		}
		empty, readErr := directoryEmpty(folder.MountPoint)
		if readErr != nil {
			return readErr
		}
		if !empty {
			return fmt.Errorf("protected mountpoint %s contains unexpected entries", folder.MountPoint)
		}
		if err := os.Remove(folder.MountPoint); err != nil {
			return fmt.Errorf("remove protected mountpoint: %w", err)
		}
	} else if !errors.Is(statErr, os.ErrNotExist) {
		return statErr
	}
	if err := os.Rename(folder.BackingPath, folder.MountPoint); err != nil {
		// Put the mountpoint back so recovery can remount the backing.
		_ = os.Mkdir(folder.MountPoint, 0o700)
		return fmt.Errorf("restore protected folder: %w", err)
	}
	backingParent := filepath.Dir(folder.BackingPath)
	_ = os.RemoveAll(backingParent)
	_ = os.Remove(filepath.Dir(backingParent))
	folder.BackingPath = ""
	folder.LastError = ""
	folder.UpdatedAt = utcNow()
	m.registry.Folders[id] = folder
	return nil
}

// Unprotect explicitly restores a protected folder. A marked folder stays
// suppressed until its marker disappears; an unmarked folder is removed from
// the registry.
func (m *Manager) Unprotect(ctx context.Context, path string) error {
	m.mu.Lock()
	defer m.mu.Unlock()
	if m.registry.ReadOnly {
		if m.registry.LoadError != nil {
			return m.registry.LoadError
		}
		return ErrRegistryReadOnly
	}
	canonical, err := canonicalPath(path)
	if err != nil {
		canonical = filepath.Clean(omnitray.ExpandPath(strings.TrimSpace(path)))
	}
	id, folder, ok := m.findFolderByCanonicalLocked(canonical)
	if !ok {
		clean := filepath.Clean(omnitray.ExpandPath(strings.TrimSpace(path)))
		id, folder, ok = m.findFolderByCanonicalLocked(clean)
	}
	if !ok {
		return ErrFolderNotFound
	}
	originalSuppressed, originalState, originalError := folder.Suppressed, folder.State, folder.LastError
	folder.Suppressed = true
	folder.State = StateUnprotecting
	folder.UpdatedAt = utcNow()
	m.registry.Folders[id] = folder
	if err := m.saveLocked(); err != nil {
		folder.Suppressed, folder.State, folder.LastError = originalSuppressed, originalState, originalError
		m.registry.Folders[id] = folder
		return err
	}
	if err := m.restoreLocked(ctx, id); err != nil {
		// Retain protection when restoration cannot complete safely.
		folder = m.registry.Folders[id]
		if folder.BackingPath != "" {
			folder.Suppressed = false
			folder.State = StateFailed
			folder.LastError = err.Error()
			folder.UpdatedAt = utcNow()
			m.registry.Folders[id] = folder
			_ = m.saveLocked()
			_ = m.ensureProtectedLocked(ctx, id)
		} else {
			folder.State = StateFailed
			folder.LastError = err.Error()
			folder.UpdatedAt = utcNow()
			m.registry.Folders[id] = folder
			_ = m.saveLocked()
		}
		return err
	}
	folder = m.registry.Folders[id]
	markers := m.markerCanonicalMap()
	if _, marked := markers[folder.CanonicalPath]; marked {
		folder.Suppressed = true
		folder.State = StateUnprotected
		folder.LastError = ""
		folder.UpdatedAt = utcNow()
		m.registry.Folders[id] = folder
		return m.saveLocked()
	}
	delete(m.registry.Folders, id)
	m.logger.Info("protected folders: folder unprotected", "path", folder.Path)
	return m.saveLocked()
}

// Protect manually adds or re-enables protection for one directory.
func (m *Manager) Protect(ctx context.Context, path string) error {
	clean := filepath.Clean(omnitray.ExpandPath(strings.TrimSpace(path)))
	canonical, err := canonicalPath(clean)
	if err != nil {
		return err
	}
	info, err := os.Lstat(canonical)
	if err != nil {
		return err
	}
	if !info.IsDir() || info.Mode()&os.ModeSymlink != 0 {
		return fmt.Errorf("%s is not an ordinary directory", clean)
	}
	m.mu.Lock()
	defer m.mu.Unlock()
	if m.registry.ReadOnly {
		if m.registry.LoadError != nil {
			return m.registry.LoadError
		}
		return ErrRegistryReadOnly
	}
	now := utcNow()
	if id, folder, ok := m.findFolderByCanonicalLocked(canonical); ok {
		folder.Suppressed = false
		folder.Source = SourceManual
		if folder.State == StateUnprotected {
			folder.State = StateDiscovered
		}
		folder.LastError = ""
		folder.UpdatedAt = now
		m.registry.Folders[id] = folder
	} else {
		id, idErr := newFolderID()
		if idErr != nil {
			return idErr
		}
		m.registry.Folders[id] = Folder{
			ID:            id,
			Path:          clean,
			CanonicalPath: canonical,
			MountPoint:    canonical,
			Source:        SourceManual,
			State:         StateDiscovered,
			CreatedAt:     now,
			UpdatedAt:     now,
		}
	}
	if saveErr := m.saveLocked(); saveErr != nil {
		return saveErr
	}
	return m.reconcileLocked(ctx)
}

// Recover forces one reconciliation pass.
func (m *Manager) Recover(ctx context.Context) error {
	return m.Reconcile(ctx)
}

// DeleteAuthorized removes explicitly confirmed selections through the
// protected backing directory. All paths are validated before anything is
// deleted; normal FUSE deletion remains blocked for every other caller.
func (m *Manager) DeleteAuthorized(paths []string, confirmed bool) error {
	if !confirmed {
		return ErrConfirmRequired
	}
	if len(paths) == 0 {
		return errors.New("no paths selected")
	}
	m.mu.Lock()
	defer m.mu.Unlock()
	if m.registry.ReadOnly {
		if m.registry.LoadError != nil {
			return m.registry.LoadError
		}
		return ErrRegistryReadOnly
	}
	type deletion struct {
		requested string
		backing   string
	}
	deletions := make([]deletion, 0, len(paths))
	for _, requested := range paths {
		target, err := resolveParentTarget(requested)
		if err != nil {
			return fmt.Errorf("%s: %w", requested, err)
		}
		if _, statErr := os.Lstat(target); statErr != nil {
			return fmt.Errorf("%s: %w", requested, statErr)
		}
		var owner *Folder
		for id := range m.registry.Folders {
			folder := m.registry.Folders[id]
			if folder.Suppressed || !pathWithin(folder.CanonicalPath, target) || target == folder.CanonicalPath {
				continue
			}
			if !m.effectiveProtectedLocked(id) {
				continue
			}
			backingOwner := folder
			// Resolve an inherited entry to the mount/backing of its ancestor.
			if folder.State == StateInherited || folder.BackingPath == "" {
				for otherID, other := range m.registry.Folders {
					if otherID == id || other.Suppressed || other.BackingPath == "" {
						continue
					}
					if other.CanonicalPath != folder.CanonicalPath &&
						pathWithin(other.CanonicalPath, folder.CanonicalPath) &&
						pathWithin(other.CanonicalPath, target) &&
						m.effectiveProtectedLocked(otherID) {
						backingOwner = other
						break
					}
				}
			}
			if owner == nil || len(backingOwner.CanonicalPath) > len(owner.CanonicalPath) {
				selected := backingOwner
				owner = &selected
			}
		}
		if owner == nil || owner.BackingPath == "" {
			return fmt.Errorf("%s: %w", requested, ErrNotProtectedPath)
		}
		rel, err := filepath.Rel(owner.CanonicalPath, target)
		if err != nil || rel == "." || strings.HasPrefix(rel, ".."+string(filepath.Separator)) || rel == ".." {
			return fmt.Errorf("%s: %w", requested, ErrNotProtectedPath)
		}
		backingTarget := filepath.Join(owner.BackingPath, rel)
		if !pathWithin(owner.BackingPath, backingTarget) || backingTarget == owner.BackingPath {
			return fmt.Errorf("%s: %w", requested, ErrNotProtectedPath)
		}
		deletions = append(deletions, deletion{requested: requested, backing: backingTarget})
	}
	for _, item := range deletions {
		if err := os.RemoveAll(item.backing); err != nil {
			return fmt.Errorf("delete %s: %w", item.requested, err)
		}
		m.logger.Warn("protected folders: authorized deletion", "path", item.requested)
	}
	return nil
}

// FolderView is the API-facing protected folder record.
type FolderView struct {
	ID            string    `json:"id"`
	Path          string    `json:"path"`
	CanonicalPath string    `json:"canonical_path"`
	MountPoint    string    `json:"mount_point"`
	Source        string    `json:"source"`
	State         string    `json:"state"`
	Protected     bool      `json:"protected"`
	LastError     string    `json:"last_error,omitempty"`
	UpdatedAt     time.Time `json:"updated_at"`
}

// Status is the protection health document.
type Status struct {
	Available         bool              `json:"available"`
	TempSuffix        string            `json:"temp_suffix"`
	ProtectedCount    int               `json:"protected_count"`
	Degraded          bool              `json:"degraded"`
	RegistryReadOnly  bool              `json:"registry_read_only,omitempty"`
	RegistryError     string            `json:"registry_error,omitempty"`
	SaveError         string            `json:"save_error,omitempty"`
	BlockedOperations uint64            `json:"blocked_operations"`
	LastBlocked       *BlockedOperation `json:"last_blocked,omitempty"`
	Folders           []FolderView      `json:"folders"`
}

func (m *Manager) folderViewsLocked() []FolderView {
	views := make([]FolderView, 0, len(m.registry.Folders))
	for _, id := range sortedFolderIDs(m.registry.Folders) {
		folder := m.registry.Folders[id]
		views = append(views, FolderView{
			ID:            folder.ID,
			Path:          folder.Path,
			CanonicalPath: folder.CanonicalPath,
			MountPoint:    folder.MountPoint,
			Source:        folder.Source,
			State:         folder.State,
			Protected:     m.effectiveProtectedLocked(id),
			LastError:     folder.LastError,
			UpdatedAt:     folder.UpdatedAt,
		})
	}
	return views
}

// Status reports registry and verified mount health.
func (m *Manager) Status() Status {
	m.mu.Lock()
	defer m.mu.Unlock()
	status := Status{
		Available:         true,
		TempSuffix:        m.policy.TempSuffix,
		RegistryReadOnly:  m.registry.ReadOnly,
		BlockedOperations: m.blockedCount.Load(),
		Folders:           m.folderViewsLocked(),
	}
	if m.registry.LoadError != nil {
		status.RegistryError = m.registry.LoadError.Error()
		status.Degraded = true
	}
	if m.lastSave != nil {
		status.SaveError = m.lastSave.Error()
		status.Degraded = true
	}
	for _, view := range status.Folders {
		if view.Protected {
			status.ProtectedCount++
			continue
		}
		if view.State != StateUnprotected {
			status.Degraded = true
		}
	}
	m.blockedMu.Lock()
	if m.lastBlocked != nil {
		record := *m.lastBlocked
		status.LastBlocked = &record
	}
	m.blockedMu.Unlock()
	return status
}

// List returns the folder views.
func (m *Manager) List() []FolderView {
	m.mu.Lock()
	defer m.mu.Unlock()
	return m.folderViewsLocked()
}

// CheckPath reports whether path is the protected root or inside one.
func (m *Manager) CheckPath(path string) (bool, *FolderView) {
	target, err := resolveParentTarget(path)
	if err != nil {
		clean := filepath.Clean(omnitray.ExpandPath(strings.TrimSpace(path)))
		if clean == "" || !filepath.IsAbs(clean) {
			return false, nil
		}
		target = clean
	}
	if resolved, err := filepath.EvalSymlinks(target); err == nil {
		target = resolved
	}
	m.mu.Lock()
	defer m.mu.Unlock()
	var best *FolderView
	views := m.folderViewsLocked()
	for index := range views {
		view := views[index]
		if !view.Protected || !pathWithin(view.CanonicalPath, target) {
			continue
		}
		if best == nil || len(view.CanonicalPath) > len(best.CanonicalPath) {
			copyView := view
			best = &copyView
		}
	}
	return best != nil, best
}
