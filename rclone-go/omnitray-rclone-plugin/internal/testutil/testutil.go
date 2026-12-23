// Package testutil provides shared test helpers for the omnitray-rclone-plugin module.
package testutil

import (
	"os"
	"testing"
	"time"

	"github.com/stretchr/testify/require"
)

// MustMkdirAll creates all directories in path or fails the test.
func MustMkdirAll(t testing.TB, path string) {
	t.Helper()
	require.NoError(t, os.MkdirAll(path, 0o750))
}

// MustWriteFile writes data to path, creating the file, or fails the test.
func MustWriteFile(t testing.TB, path string, data []byte) {
	t.Helper()
	require.NoError(t, os.WriteFile(path, data, 0o600))
}

// ReceiveEventually polls ch until a value is received or waitFor elapses.
func ReceiveEventually[T any](t testing.TB, ch <-chan T, waitFor time.Duration) T {
	t.Helper()
	var value T
	require.Eventually(t, func() bool {
		select {
		case value = <-ch:
			return true
		default:
			return false
		}
	}, waitFor, 25*time.Millisecond)
	return value
}

// NeverReceive asserts that no value is received on ch within waitFor.
func NeverReceive[T any](t testing.TB, ch <-chan T, waitFor time.Duration) {
	t.Helper()
	require.Never(t, func() bool {
		select {
		case <-ch:
			return true
		default:
			return false
		}
	}, waitFor, 25*time.Millisecond)
}
