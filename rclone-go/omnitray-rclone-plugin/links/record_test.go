package links

import (
	"os"
	"path/filepath"
	"testing"

	"github.com/stretchr/testify/require"
)

func TestRecordsKeepsValidRecordsSortedAndSkipsBrokenOnes(t *testing.T) {
	dir := t.TempDir()
	write := func(name, body string) {
		t.Helper()
		require.NoError(t, os.WriteFile(filepath.Join(dir, name), []byte(body), 0o644))
	}
	write("b.json", `{"target":"b.txt","remote":"example-remote:sync","url":"https://example.com/b"}`)
	write("a.json", `{"target":"a.txt","remote":"example-remote:sync","url":"https://example.com/a"}`)
	// A link without a target or URL is not a share the widget can show, and a
	// half-written file must not hide its neighbours.
	write("broken.json", `{"target":"c.txt"}`)
	write("invalid.json", `{`)

	records := Records(dir)
	require.Equal(t, []Record{
		{Target: "a.txt", Remote: "example-remote:sync", URL: "https://example.com/a"},
		{Target: "b.txt", Remote: "example-remote:sync", URL: "https://example.com/b"},
	}, records)
}

func TestRecordsReturnsEmptySliceForMissingStore(t *testing.T) {
	records := Records(filepath.Join(t.TempDir(), "missing"))
	require.NotNil(t, records, "the widget needs a JSON array, not null")
	require.Empty(t, records)
}
