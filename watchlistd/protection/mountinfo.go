// Linux mountinfo inspection and unmount helpers.
package protection

import (
	"bufio"
	"context"
	"errors"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strconv"
	"strings"
	"time"
)

// Mount is one /proc/self/mountinfo entry.
type Mount struct {
	ID         int
	MountPoint string
	FSType     string
	Source     string
}

func unescapeMountInfo(value string) string {
	replacer := strings.NewReplacer(
		`\040`, " ",
		`\011`, "\t",
		`\012`, "\n",
		`\134`, `\`,
	)
	return replacer.Replace(value)
}

func parseMountInfo(data string) []Mount {
	var mounts []Mount
	scanner := bufio.NewScanner(strings.NewReader(data))
	for scanner.Scan() {
		line := scanner.Text()
		left, right, ok := strings.Cut(line, " - ")
		if !ok {
			continue
		}
		leftFields := strings.Fields(left)
		rightFields := strings.Fields(right)
		if len(leftFields) < 5 || len(rightFields) < 2 {
			continue
		}
		id, _ := strconv.Atoi(leftFields[0])
		mounts = append(mounts, Mount{
			ID:         id,
			MountPoint: unescapeMountInfo(leftFields[4]),
			FSType:     unescapeMountInfo(rightFields[0]),
			Source:     unescapeMountInfo(rightFields[1]),
		})
	}
	return mounts
}

func ReadMounts() ([]Mount, error) {
	data, err := os.ReadFile("/proc/self/mountinfo")
	if err != nil {
		return nil, fmt.Errorf("read /proc/self/mountinfo: %w", err)
	}
	return parseMountInfo(string(data)), nil
}

func pathWithin(root, candidate string) bool {
	root = filepath.Clean(root)
	candidate = filepath.Clean(candidate)
	if candidate == root {
		return true
	}
	if root == string(filepath.Separator) {
		return strings.HasPrefix(candidate, root)
	}
	return strings.HasPrefix(candidate, root+string(filepath.Separator))
}

func mountAt(mounts []Mount, mountpoint string) (Mount, bool) {
	mountpoint = filepath.Clean(mountpoint)
	for _, mount := range mounts {
		if mount.MountPoint == mountpoint {
			return mount, true
		}
	}
	return Mount{}, false
}

func mountsUnder(mounts []Mount, root string) []Mount {
	root = filepath.Clean(root)
	var nested []Mount
	for _, mount := range mounts {
		if mount.MountPoint == root {
			continue
		}
		if pathWithin(root, mount.MountPoint) {
			nested = append(nested, mount)
		}
	}
	return nested
}

func filesystemForPath(mounts []Mount, target string) (Mount, bool) {
	target = filepath.Clean(target)
	best := Mount{}
	found := false
	for _, mount := range mounts {
		if !pathWithin(mount.MountPoint, target) {
			continue
		}
		if !found || len(mount.MountPoint) > len(best.MountPoint) {
			best = mount
			found = true
		}
	}
	return best, found
}

func filesystemUUID(device string) string {
	if !strings.HasPrefix(device, "/dev/") {
		return ""
	}
	entries, err := os.ReadDir("/dev/disk/by-uuid")
	if err != nil {
		return ""
	}
	for _, entry := range entries {
		target, err := os.Readlink(filepath.Join("/dev/disk/by-uuid", entry.Name()))
		if err != nil {
			continue
		}
		if !filepath.IsAbs(target) {
			target = filepath.Join("/dev/disk/by-uuid", target)
		}
		if filepath.Clean(target) == filepath.Clean(device) {
			return entry.Name()
		}
	}
	return ""
}

func isProtectedMount(mount Mount, mountpoint, fsName string) bool {
	return filepath.Clean(mount.MountPoint) == filepath.Clean(mountpoint) &&
		mount.Source == fsName &&
		strings.HasPrefix(mount.FSType, "fuse")
}

func verifyProtectedMount(mountpoint, fsName string) bool {
	mounts, err := ReadMounts()
	if err != nil {
		return false
	}
	mount, ok := mountAt(mounts, mountpoint)
	return ok && isProtectedMount(mount, mountpoint, fsName)
}

func fusermountBinary() (string, error) {
	for _, name := range []string{"fusermount3", "fusermount"} {
		if path, err := exec.LookPath(name); err == nil {
			return path, nil
		}
		if path, err := exec.LookPath(filepath.Join("/bin", name)); err == nil {
			return path, nil
		}
	}
	return "", errors.New("fusermount3/fusermount not found")
}

func unmountPath(ctx context.Context, mountpoint string) error {
	mounts, err := ReadMounts()
	if err != nil {
		return err
	}
	if _, mounted := mountAt(mounts, mountpoint); !mounted {
		return nil
	}
	bin, err := fusermountBinary()
	if err != nil {
		return err
	}
	unmountCtx, cancel := context.WithTimeout(ctx, 10*time.Second)
	defer cancel()
	output, err := exec.CommandContext(unmountCtx, bin, "-u", mountpoint).CombinedOutput()
	if err == nil {
		return nil
	}
	// A crashed FUSE connection still has a mount table entry and may not
	// answer a normal unmount. A lazy unmount is safe here because the backing
	// directory remains hidden and the path is about to be remounted.
	lazyOutput, lazyErr := exec.CommandContext(unmountCtx, bin, "-uz", mountpoint).CombinedOutput()
	if lazyErr == nil {
		return nil
	}
	return fmt.Errorf("unmount %s: %w (%s); lazy unmount: %w (%s)", mountpoint, err, strings.TrimSpace(string(output)), lazyErr, strings.TrimSpace(string(lazyOutput)))
}
