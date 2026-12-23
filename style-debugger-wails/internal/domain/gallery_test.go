package domain

import "testing"

func TestSampleRowsAreDeterministic(t *testing.T) {
	first := SampleRows(4)
	second := SampleRows(4)

	if len(first) != 4 {
		t.Fatalf("expected 4 rows, got %d", len(first))
	}
	for index := range first {
		if first[index] != second[index] {
			t.Fatalf("row %d is not deterministic: %+v vs %+v", index, first[index], second[index])
		}
	}
	if first[0].ID != "row-00001" || first[0].Title != "Track 01 — Example Album A" {
		t.Fatalf("unexpected first row: %+v", first[0])
	}
	if first[0].Rating != 1 {
		t.Fatalf("rating band is not 1..10: %+v", first)
	}
	tenth := SampleRows(10)[9]
	if tenth.Rating != 10 {
		t.Fatalf("rating band does not reach 10: %+v", tenth)
	}
}

func TestPaginateClampsTheRequest(t *testing.T) {
	rows := SampleRows(10)

	page := Paginate(rows, -5, 0)
	if page.Total != 10 || len(page.Rows) != 10 {
		t.Fatalf("expected the whole model for a negative offset and no limit, got %+v", page)
	}

	page = Paginate(rows, 8, 100)
	if len(page.Rows) != 2 || page.Total != 10 || page.Rows[0].ID != "row-00009" {
		t.Fatalf("expected the tail window, got %+v", page)
	}

	page = Paginate(rows, 10, 5)
	if len(page.Rows) != 0 || page.Total != 10 {
		t.Fatalf("expected an empty window past the end, got %+v", page)
	}

	page = Paginate(SampleRows(2000), 0, 100000)
	if len(page.Rows) != MaxPageSize {
		t.Fatalf("expected the limit to clamp to %d, got %d", MaxPageSize, len(page.Rows))
	}
}

func TestPaginateCopiesTheWindow(t *testing.T) {
	rows := SampleRows(5)
	page := Paginate(rows, 1, 2)

	page.Rows[0].Title = "mutated"
	if rows[1].Title == "mutated" {
		t.Fatal("the page aliases the model's backing array")
	}
}

func TestSummariseCountsFoldersAndTracks(t *testing.T) {
	stats := Summarise(SampleRows(12), SampleTree())

	if stats.Rows != 12 {
		t.Fatalf("expected 12 rows, got %d", stats.Rows)
	}
	// Four folders with children (library, electronic, trip-hop, playlists) and
	// two leaves under each of the three inner folders.
	if stats.Folders != 4 || stats.Tracks != 6 {
		t.Fatalf("unexpected tree counts: %+v", stats)
	}
}

func TestSampleRowsRangeMatchesPaginate(t *testing.T) {
	rows := SampleRows(100)
	expected := Paginate(rows, 15, 25)
	actual := SampleRowsRange(100, 15, 25)
	if actual.Total != expected.Total || len(actual.Rows) != len(expected.Rows) {
		t.Fatalf("range mismatch: got %+v, want %+v", actual, expected)
	}
	for i := range expected.Rows {
		if actual.Rows[i] != expected.Rows[i] {
			t.Fatalf("row %d mismatch: got %+v, want %+v", i, actual.Rows[i], expected.Rows[i])
		}
	}
}
