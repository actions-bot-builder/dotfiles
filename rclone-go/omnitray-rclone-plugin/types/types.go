// Shared file status and file change types for the rclone plugin.

package types

import "time"

type FileStatus byte

const (
	StatusAdded    FileStatus = 'A'
	StatusDeleted  FileStatus = 'D'
	StatusModified FileStatus = 'M'
)

type FileChange struct {
	Path         string     `json:"path"`
	Status       FileStatus `json:"status"`
	ModifiedTime *time.Time `json:"modified_time,omitempty"`
}
