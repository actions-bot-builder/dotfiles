// Trace logging helper for OmniTray plugins.

package omnitray

import (
	"context"
	"log/slog"
)

const traceLevel = slog.Level(-8)

func logTrace(msg string, args ...any) {
	if slog.Default().Enabled(context.Background(), traceLevel) {
		slog.Log(context.Background(), traceLevel, msg, args...)
	}
}
