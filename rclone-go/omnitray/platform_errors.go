// Shared platform helper errors such as missing terminals.

package omnitray

import "errors"

var ErrNoTerminalFound = errors.New("no terminal emulator found")
