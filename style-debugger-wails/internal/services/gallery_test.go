package services

import "testing"

func TestGalleryServesAWindowAndTheTotal(t *testing.T) {
	gallery := NewGalleryService()

	page := gallery.Rows(0, 50)
	if page.Total != 10000 {
		t.Fatalf("expected a 10000-row model, got %d", page.Total)
	}
	if len(page.Rows) != 50 {
		t.Fatalf("expected 50 rows, got %d", len(page.Rows))
	}
	if page.Rows[0].ID != "row-00001" {
		t.Fatalf("unexpected first row: %+v", page.Rows[0])
	}

	next := gallery.Rows(50, 50)
	if next.Rows[0].ID != "row-00051" {
		t.Fatalf("expected the second window, got %+v", next.Rows[0])
	}
}

func TestGalleryTreeIsStable(t *testing.T) {
	gallery := NewGalleryService()

	first := gallery.Tree()
	second := gallery.Tree()
	if len(first) != 1 || len(second) != 1 {
		t.Fatalf("expected one library root, got %d and %d", len(first), len(second))
	}
	if first[0].Children[0].ID != second[0].Children[0].ID {
		t.Fatal("the tree changed between reads")
	}
}

func TestGalleryStatsMatchTheModel(t *testing.T) {
	stats := NewGalleryService().Stats()

	if stats.Rows != 10000 {
		t.Fatalf("expected 10000 rows, got %d", stats.Rows)
	}
	if stats.Folders != 4 || stats.Tracks != 6 {
		t.Fatalf("unexpected tree counts: %+v", stats)
	}
}
