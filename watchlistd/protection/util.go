// Small random and errors helpers for protected-folder state.
package protection

import (
	"crypto/rand"
	"io"
)

func randomRead(buffer []byte) error {
	_, err := io.ReadFull(rand.Reader, buffer)
	return err
}
