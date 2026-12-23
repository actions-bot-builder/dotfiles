package watcher

import (
	"bytes"
	"testing"

	"github.com/stretchr/testify/require"
)

func TestLineWriterSplitsProgressUpdates(t *testing.T) {
	var lines []string
	writer := &lineWriter{emit: func(line string) { lines = append(lines, line) }}

	_, err := writer.Write([]byte("10%\r20%\r30%\r"))
	require.NoError(t, err)

	require.Equal(t, []string{"10%", "20%", "30%"}, lines)
	require.Zero(t, len(writer.buf), "a progress update must not stay buffered")
}

func TestLineWriterEmitsNewlineSeparatedLines(t *testing.T) {
	var lines []string
	writer := &lineWriter{emit: func(line string) { lines = append(lines, line) }}

	_, err := writer.Write([]byte(`{"Path":"a"}`))
	require.NoError(t, err)
	require.Empty(t, lines, "an incomplete line must wait for its terminator")

	_, err = writer.Write([]byte("\r\n{\"Path\":\"b\"}\r\n"))
	require.NoError(t, err)

	require.Equal(t, []string{`{"Path":"a"}`, `{"Path":"b"}`}, lines)
	require.Zero(t, len(writer.buf))
}

// A stream that writes megabytes without a line break used to pin them in the
// writer for as long as the process ran.
func TestLineWriterBoundsAStreamWithoutLineBreaks(t *testing.T) {
	writer := &lineWriter{emit: func(string) {}, maxPending: 64}
	chunk := bytes.Repeat([]byte("x"), 32)

	for i := 0; i < 100; i++ {
		_, err := writer.Write(chunk)
		require.NoError(t, err)
		require.LessOrEqual(t, len(writer.buf), writer.pendingLimit())
	}
}

func TestLineWriterFlushEmitsTheTrailingLine(t *testing.T) {
	var lines []string
	writer := &lineWriter{emit: func(line string) { lines = append(lines, line) }}

	_, err := writer.Write([]byte("tail without newline"))
	require.NoError(t, err)
	writer.Flush()

	require.Equal(t, []string{"tail without newline"}, lines)
	require.Zero(t, len(writer.buf))
}
