package omnitray

import (
	"context"
	"errors"
	"io"
	"strings"
	"testing"
)

func TestScanFIFOLinesReadsCompletedLines(t *testing.T) {
	ctx := context.Background()
	var lines []string
	err := scanFIFOLines(ctx, strings.NewReader("one\n\n two\n"), func(line string) bool {
		lines = append(lines, line)
		return true
	})
	if err != nil {
		t.Fatalf("scanFIFOLines() returned error: %v", err)
	}
	if len(lines) != 3 {
		t.Fatalf("expected 3 lines, got %d", len(lines))
	}
	if lines[0] != "one" || lines[1] != "" || lines[2] != " two" {
		t.Fatalf("unexpected scanned lines: %#v", lines)
	}
}

func TestScanFIFOLinesAcceptsLinesLongerThanFourKilobytes(t *testing.T) {
	line := strings.Repeat("x", 4097)
	var lines []string
	err := scanFIFOLines(context.Background(), strings.NewReader(line+"\n"), func(got string) bool {
		lines = append(lines, got)
		return true
	})
	if err != nil {
		t.Fatalf("scanFIFOLines() returned error for long line: %v", err)
	}
	if len(lines) != 1 || lines[0] != line {
		t.Fatalf("expected one intact long line, got %d lines", len(lines))
	}
}

func TestScanFIFOLinesReturnsCanceledWhenReaderClosesAfterCancel(t *testing.T) {
	reader, writer := io.Pipe()
	ctx, cancel := context.WithCancel(context.Background())
	errCh := make(chan error, 1)

	go func() {
		errCh <- scanFIFOLines(ctx, reader, func(string) bool { return true })
	}()

	cancel()
	if err := writer.Close(); err != nil {
		t.Fatalf("writer.Close() failed: %v", err)
	}

	if err := <-errCh; !errors.Is(err, context.Canceled) {
		t.Fatalf("expected context.Canceled, got %v", err)
	}
}
