// Package httputil provides the HTTP helpers shared by mytoolbox plugins:
// request options, GET/JSON helpers that always close the response body, and
// non-2xx StatusErrors carrying a bounded body snippet.
package httputil

import (
	"context"
	"encoding/json/v2"
	"errors"
	"fmt"
	"io"
	"log/slog"
	"net/http"
	"strings"
)

// maxErrorBody caps the non-2xx body snippet kept for errors.
const maxErrorBody = 2048

// StatusError is a non-2xx HTTP response with a bounded body snippet.
type StatusError struct {
	StatusCode int
	Body       []byte
}

func (e *StatusError) Error() string {
	if body := strings.TrimSpace(string(e.Body)); body != "" {
		return fmt.Sprintf("HTTP %d: %s", e.StatusCode, body)
	}
	return fmt.Sprintf("HTTP %d", e.StatusCode)
}

// Option mutates an outgoing request.
type Option func(*http.Request)

func Header(key, value string) Option {
	return func(req *http.Request) { req.Header.Set(key, value) }
}

func BearerAuth(token string) Option {
	return Header("Authorization", "Bearer "+token)
}

// Get returns a 2xx response body; non-2xx yields a *StatusError and the code.
func Get(ctx context.Context, client *http.Client, url string, opts ...Option) ([]byte, int, error) {
	req, err := http.NewRequestWithContext(ctx, http.MethodGet, url, http.NoBody)
	if err != nil {
		return nil, 0, err
	}
	return Do(client, req, opts...)
}

// GetJSON is Get plus JSON decoding into out.
func GetJSON(ctx context.Context, client *http.Client, url string, out any, opts ...Option) (int, error) {
	req, err := http.NewRequestWithContext(ctx, http.MethodGet, url, http.NoBody)
	if err != nil {
		return 0, err
	}
	return DoJSON(client, req, out, opts...)
}

// Do executes req and returns the 2xx body, always closing the response;
// non-2xx yields a *StatusError.
func Do(client *http.Client, req *http.Request, opts ...Option) ([]byte, int, error) {
	for _, opt := range opts {
		opt(req)
	}
	resp, err := client.Do(req) // #nosec G704 -- generic helper: the caller chooses the URL
	if err != nil {
		return nil, 0, err
	}
	if resp == nil {
		// http.Client does not return (nil, nil), but the RoundTripper contract
		// permits it and tests inject stub transports, so assert the invariant
		// this function relies on before reading resp.Body.
		return nil, 0, errors.New("httputil: client returned a nil response")
	}
	defer Close(resp.Body, "httputil: failed to close response body")
	body, err := io.ReadAll(resp.Body)
	if err != nil {
		return nil, resp.StatusCode, err
	}
	if resp.StatusCode < 200 || resp.StatusCode >= 300 {
		snippet := body
		if len(snippet) > maxErrorBody {
			snippet = snippet[:maxErrorBody]
		}
		return nil, resp.StatusCode, &StatusError{StatusCode: resp.StatusCode, Body: snippet}
	}
	return body, resp.StatusCode, nil
}

// DoJSON executes req, decoding the 2xx JSON body into out (nil = status only).
func DoJSON(client *http.Client, req *http.Request, out any, opts ...Option) (int, error) {
	body, status, err := Do(client, req, opts...)
	if err != nil {
		return status, err
	}
	if out == nil {
		return status, nil
	}
	return status, json.Unmarshal(body, out)
}

// Close closes closer, logging msg as a warning on failure.
func Close(closer io.Closer, msg string, attrs ...any) {
	if err := closer.Close(); err != nil {
		slog.Warn(msg, append(attrs, "error", err)...)
	}
}
