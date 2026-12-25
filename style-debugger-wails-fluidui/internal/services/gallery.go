// Package services exposes gallery data and session persistence to FluidUI.
package services

import "github.com/actions-bot-builder/dotfiles/style-debugger-wails-fluidui/internal/domain"

// GalleryService answers range requests for the table and the tree.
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

// Rows returns one window of the table plus the model's total size.
func (g *GalleryService) Rows(offset, limit int) domain.Page {
	return domain.SampleRowsRange(g.rowCount, offset, limit)
}

// Tree returns the views page's folder tree.
func (g *GalleryService) Tree() []domain.TreeNode {
	return g.tree
}

// Stats returns the footer's count line.
func (g *GalleryService) Stats() domain.Stats {
	return domain.SummariseCount(g.rowCount, g.tree)
}
