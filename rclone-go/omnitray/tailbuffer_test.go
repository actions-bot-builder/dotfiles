package omnitray

import (
	"bytes"
	"sync"
	"testing"
)

func TestTailBuffer(t *testing.T) {
	t.Parallel()
	tests := []struct {
		name     string
		capacity int
		writes   [][]byte
		want     string
	}{
		{"basic", 100, [][]byte{[]byte("hello")}, "hello"},
		{"overflow", 10, [][]byte{[]byte("0123456789ABCDEF")}, "6789ABCDEF"},
		{"multiple overflow", 10, [][]byte{[]byte("hello"), []byte("world!!!!")}, "oworld!!!!"},
		{"exact capacity", 5, [][]byte{[]byte("12345"), []byte("6")}, "23456"},
		{"larger than capacity", 5, [][]byte{[]byte("abcdefghij")}, "fghij"},
		{"empty", 10, [][]byte{{}}, ""},
	}

	for _, tc := range tests {
		tc := tc
		t.Run(tc.name, func(t *testing.T) {
			t.Parallel()
			buf := NewTailBuffer(tc.capacity)
			for _, w := range tc.writes {
				_, _ = buf.Write(w)
			}
			if buf.String() != tc.want {
				t.Errorf("got %q, want %q", buf.String(), tc.want)
			}
		})
	}
}

func TestTailBufferReset(t *testing.T) {
	t.Parallel()
	buf := NewTailBuffer(10)
	_, _ = buf.Write([]byte("hello world"))
	buf.Reset()
	if len(buf.Bytes()) != 0 {
		t.Fatalf("expected 0 bytes after Reset, got %d", len(buf.Bytes()))
	}
	_, _ = buf.Write([]byte("new"))
	if buf.String() != "new" {
		t.Fatalf("expected 'new' after Reset+Write, got %q", buf.String())
	}
}

func TestTailBufferThreadSafety(t *testing.T) {
	t.Parallel()
	buf := NewTailBuffer(1000)
	var wg sync.WaitGroup
	for i := 0; i < 10; i++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			data := []byte("thread-data\n")
			for j := 0; j < 100; j++ {
				_, _ = buf.Write(data)
			}
		}()
	}
	wg.Wait()
	if len(buf.Bytes()) > 1000 {
		t.Errorf("expected at most 1000 bytes, got %d", len(buf.Bytes()))
	}
}

func BenchmarkTailBufferWrite1KiB(b *testing.B) {
	b.ReportAllocs()
	buf := NewTailBuffer(64 * 1024)
	payload := bytes.Repeat([]byte("x"), 1024)
	b.ResetTimer()
	for index := 0; index < b.N; index++ {
		_, _ = buf.Write(payload)
	}
}
