// Package domain holds the gallery's data and the rules that decide what a
// page may ask for. It has no Wails dependency: the services bind these values,
// and a future GPU front end can call the same methods.
package domain

import "fmt"

// MediaRow is one row of the style debugger's widget table: the same five
// columns the Qt gallery uses, so a screenshot compares like with like.
type MediaRow struct {
	ID       string `json:"id"`
	Title    string `json:"title"`
	Artist   string `json:"artist"`
	Album    string `json:"album"`
	Rating   int    `json:"rating"`
	Status   string `json:"status"`
	Duration string `json:"duration"`
}

// TreeNode is a folder or a track in the views page's tree.
type TreeNode struct {
	ID       string     `json:"id"`
	Name     string     `json:"name"`
	Kind     string     `json:"kind"`
	Children []TreeNode `json:"children,omitempty"`
}

// Page is one window of the row set. Large tables stay in Go; the frontend asks
// for ranges instead of receiving the whole library as JSON.
type Page struct {
	Rows  []MediaRow `json:"rows"`
	Total int        `json:"total"`
}

// Stats is the footer's count line.
type Stats struct {
	Rows    int `json:"rows"`
	Folders int `json:"folders"`
	Tracks  int `json:"tracks"`
}

// MaxPageSize bounds a single range request. A caller that asks for more is
// clamped instead of being allowed to pull the whole table into the webview.
const MaxPageSize = 500

// DefaultPageSize is what an unspecified limit resolves to.
const DefaultPageSize = 200

var artists = []string{
	"Example Artist A",
	"Example Artist B",
	"Example Artist C",
	"Example Artist D",
	"Four Tet",
	"Jon Hopkins",
	"Massive Attack",
	"Portishead",
}

var albums = []string{
	"Example Album A",
	"Example Album B",
	"Example Album C",
	"Example Album D",
	"There Is Love in You",
	"Immunity",
	"Mezzanine",
	"Dummy",
}

var statuses = []string{"Ready", "Synced", "Missing", "New"}

// SampleRow builds one deterministic row by index without allocating the full
// backing table in memory.
func SampleRow(index int) MediaRow {
	artist := artists[index%len(artists)]
	album := albums[index%len(albums)]
	return MediaRow{
		ID:       rowID(index),
		Title:    titleFor(index),
		Artist:   artist,
		Album:    album,
		Rating:   index%10 + 1,
		Status:   statuses[index%len(statuses)],
		Duration: durationFor(index),
	}
}

// SampleRows builds `count` rows without a random source, so a test can pin a
// row by index and a screenshot stays stable between runs.
func SampleRows(count int) []MediaRow {
	if count < 0 {
		count = 0
	}
	rows := make([]MediaRow, 0, count)
	for index := range count {
		rows = append(rows, SampleRow(index))
	}
	return rows
}

// SampleRowsRange materializes only the requested [offset, offset+limit) window
// from a virtual dataset of `total` rows, avoiding 10k-row idle heap allocation.
func SampleRowsRange(total, offset, limit int) Page {
	if total < 0 {
		total = 0
	}
	if offset < 0 {
		offset = 0
	}
	if limit <= 0 {
		limit = DefaultPageSize
	}
	if limit > MaxPageSize {
		limit = MaxPageSize
	}
	if offset >= total {
		return Page{Rows: []MediaRow{}, Total: total}
	}
	end := offset + limit
	if end > total {
		end = total
	}
	page := make([]MediaRow, 0, end-offset)
	for idx := offset; idx < end; idx++ {
		page = append(page, SampleRow(idx))
	}
	return Page{Rows: page, Total: total}
}

func rowID(index int) string {
	return "row-" + pad(index+1, 5)
}

func titleFor(index int) string {
	return "Track " + pad(index+1, 2) + " — " + albums[index%len(albums)]
}

func durationFor(index int) string {
	seconds := 95 + (index*7)%260
	return pad(seconds/60, 2) + ":" + pad(seconds%60, 2)
}

func pad(value, width int) string {
	return fmt.Sprintf("%0*d", width, value)
}

// SampleTree is the views page's folder tree, with the counts the C++ gallery
// prints beside each branch.
func SampleTree() []TreeNode {
	return []TreeNode{
		{
			ID:   "library",
			Name: "Music Library",
			Kind: "1240 tracks",
			Children: []TreeNode{
				{
					ID:   "library/electronic",
					Name: "Electronic",
					Kind: "412 tracks",
					Children: []TreeNode{
						{ID: "library/electronic/ambient", Name: "Ambient", Kind: "168 tracks"},
						{ID: "library/electronic/idm", Name: "IDM", Kind: "244 tracks"},
					},
				},
				{
					ID:   "library/trip-hop",
					Name: "Trip Hop",
					Kind: "286 tracks",
					Children: []TreeNode{
						{ID: "library/trip-hop/bristol", Name: "Bristol", Kind: "154 tracks"},
						{ID: "library/trip-hop/downtempo", Name: "Downtempo", Kind: "132 tracks"},
					},
				},
				{
					ID:   "library/playlists",
					Name: "Playlists",
					Kind: "18 lists",
					Children: []TreeNode{
						{ID: "library/playlists/focus", Name: "Focus.xspf", Kind: "XSPF"},
						{ID: "library/playlists/late-night", Name: "Late Night.xspf", Kind: "XSPF"},
					},
				},
			},
		},
	}
}

// Paginate returns the requested window and the model's total size. A negative
// offset is treated as the start, and a limit outside the bound is clamped, so
// the frontend cannot make the service allocate an arbitrary slice.
func Paginate(rows []MediaRow, offset, limit int) Page {
	if offset < 0 {
		offset = 0
	}
	if limit <= 0 {
		limit = DefaultPageSize
	}
	if limit > MaxPageSize {
		limit = MaxPageSize
	}
	total := len(rows)
	if offset >= total {
		return Page{Rows: []MediaRow{}, Total: total}
	}
	end := offset + limit
	if end > total {
		end = total
	}
	page := make([]MediaRow, end-offset)
	copy(page, rows[offset:end])
	return Page{Rows: page, Total: total}
}

// Summarise counts the tree the footer reports.
func Summarise(rows []MediaRow, tree []TreeNode) Stats {
	return SummariseCount(len(rows), tree)
}

// SummariseCount counts the tree alongside an explicit row total.
func SummariseCount(rowCount int, tree []TreeNode) Stats {
	stats := Stats{Rows: rowCount}
	var walk func(nodes []TreeNode)
	walk = func(nodes []TreeNode) {
		for _, node := range nodes {
			if len(node.Children) == 0 {
				stats.Tracks++
				continue
			}
			stats.Folders++
			walk(node.Children)
		}
	}
	walk(tree)
	return stats
}
