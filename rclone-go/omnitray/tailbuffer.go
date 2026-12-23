// Thread-safe bounded tail buffer for log lines.

package omnitray

import (
	"sync"
)

type TailBuffer struct {
	mu  sync.Mutex
	buf []byte
	max int
}

func NewTailBuffer(maxSize int) *TailBuffer {
	return &TailBuffer{buf: make([]byte, 0, maxSize), max: maxSize}
}

// Write appends p and truncates the buffer to the newest maxSize bytes.
func (tb *TailBuffer) Write(p []byte) (int, error) {
	n := len(p)
	if n == 0 || tb.max == 0 {
		return n, nil
	}
	tb.mu.Lock()
	defer tb.mu.Unlock()

	if n >= tb.max {
		tb.buf = append(tb.buf[:0], p[n-tb.max:]...)
		return n, nil
	}

	tb.buf = append(tb.buf, p...)
	if overflow := len(tb.buf) - tb.max; overflow > 0 {
		copy(tb.buf, tb.buf[overflow:])
		tb.buf = tb.buf[:tb.max]
	}
	return n, nil
}

func (tb *TailBuffer) Reset() {
	tb.mu.Lock()
	defer tb.mu.Unlock()
	tb.buf = tb.buf[:0]
}

func (tb *TailBuffer) Bytes() []byte {
	tb.mu.Lock()
	defer tb.mu.Unlock()
	if len(tb.buf) == 0 {
		return nil
	}
	out := make([]byte, len(tb.buf))
	copy(out, tb.buf)
	return out
}

func (tb *TailBuffer) String() string {
	return string(tb.Bytes())
}
