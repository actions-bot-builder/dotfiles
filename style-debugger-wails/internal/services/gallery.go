// Package services exposes the app's Go behaviour to the frontend. Wails binds
// the exported methods; nothing here imports a frontend type.
package services

import "github.com/actions-bot-builder/dotfiles/style-debugger-wails/internal/domain"

// GalleryService answers range requests for the table and the tree.
// Rows are materialized on demand per requested window instead of keeping
// 10,000 strings pinned on the heap.
type GalleryService struct {
	rowCount int
	tree     []domain.TreeNode
}

// NewGalleryService builds the sample library the gallery presents.
func NewGalleryService() *GalleryService {
	return &GalleryService{
		rowCount: 10000,
		tree:     domain.SampleTree(),
	}
}

// Rows returns one window of the table plus the model's total size, so the
// frontend can size its scrollbar without holding every record.
func (g *GalleryService) Rows(offset, limit int) domain.Page {
	return domain.SampleRowsRange(g.rowCount, offset, limit)
}

// Tree returns the views page's folder tree.
func (g *GalleryService) Tree() []domain.TreeNode {
	return g.tree
}

// Stats is the footer's count line.
func (g *GalleryService) Stats() domain.Stats {
	return domain.SummariseCount(g.rowCount, g.tree)
}
