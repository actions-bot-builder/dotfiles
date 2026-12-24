// Client-side pacer and transport for AniList's rate limits.

package watchorder

import (
	"bytes"
	"context"
	"fmt"
	"io"
	"math/rand"
	"net/http"
	"strconv"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
)

// AniList rate-limits by address (90/min, currently 30/min degraded) and has a
// burst limiter. Every call shares one pacer that follows the X-RateLimit-*
// headers and honours Retry-After on a 429.
var (
	// Default request interval until response headers report the rate-limit window.
	anilistRequestInterval = 2 * time.Second
	// Burst limiter: no two requests closer than this.
	anilistMinRequestInterval = time.Second
	anilistMaxRequestInterval = 3 * time.Second
	AnilistMaxRetries         = 4
	anilistMaxRetryDelay      = 90 * time.Second
	// Base exponential backoff delay for retries; mutable for tests.
	AnilistRetryBaseDelay = 5 * time.Second
)

// aniListPacer hands out request slots one at a time; a 429 pushes the queue back.
type AniListPacer struct {
	Mu       core.WatchlistMutex
	Interval time.Duration
	Next     time.Time
}

func NewAniListPacer(interval time.Duration) *AniListPacer {
	return &AniListPacer{Interval: interval}
}

func (p *AniListPacer) Wait(ctx context.Context) error {
	p.Mu.Lock()
	now := time.Now()
	if p.Next.Before(now) {
		p.Next = now
	}
	slot := p.Next
	p.Next = slot.Add(p.Interval)
	p.Mu.Unlock()

	delay := time.Until(slot)
	if delay <= 0 {
		return ctx.Err()
	}
	if ctx.Err() != nil {
		return ctx.Err()
	}
	omnitray.SleepContext(ctx, delay)
	return ctx.Err()
}

func (p *AniListPacer) pause(d time.Duration) {
	p.Mu.Lock()
	defer p.Mu.Unlock()
	p.pauseLocked(d)
}

func (p *AniListPacer) pauseLocked(d time.Duration) {
	if d <= 0 {
		return
	}
	if until := time.Now().Add(d); until.After(p.Next) {
		p.Next = until
	}
}

func (p *AniListPacer) Observe(header http.Header) {
	limit := aniListHeaderInt(header, "X-RateLimit-Limit")
	remaining := aniListHeaderInt(header, "X-RateLimit-Remaining")
	reset := aniListHeaderInt(header, "X-RateLimit-Reset")

	p.Mu.Lock()
	defer p.Mu.Unlock()
	if limit > 0 {
		p.Interval = AniListIntervalForLimit(limit)
	}
	if reset <= 0 {
		return
	}
	untilReset := time.Until(time.Unix(reset, 0))
	if remaining == 0 {
		p.pauseLocked(untilReset)
		return
	}
	if remaining > 0 && limit > 0 && remaining <= limit/4 {
		// Spend what is left over the rest of the window rather than blowing
		// through it and landing in a one-minute 429 timeout.
		if spread := untilReset / time.Duration(remaining); spread > p.Interval {
			p.Interval = spread
		}
	}
}

func aniListHeaderInt(header http.Header, name string) int64 {
	value, err := strconv.ParseInt(strings.TrimSpace(header.Get(name)), 10, 64)
	if err != nil {
		return 0
	}
	return value
}

func AniListIntervalForLimit(limit int64) time.Duration {
	if limit <= 0 {
		return anilistRequestInterval
	}
	interval := time.Minute / time.Duration(limit)
	return max(anilistMinRequestInterval, min(interval, anilistMaxRequestInterval))
}

type aniListTransport struct {
	base       http.RoundTripper
	pacer      *AniListPacer
	maxRetries int
}

// newAniListHTTPClient is how tests run a whole flow without the real spacing.
func NewAniListHTTPClient(interval time.Duration, maxRetries int) *http.Client {
	return &http.Client{
		Timeout: 60 * time.Second,
		Transport: &aniListTransport{
			base: &http.Transport{
				MaxIdleConns:        4,
				MaxIdleConnsPerHost: 2,
				IdleConnTimeout:     30 * time.Second,
			},
			pacer:      NewAniListPacer(interval),
			maxRetries: maxRetries,
		},
	}
}

var (
	AnilistSharedMu     core.WatchlistMutex
	AnilistSharedClient *http.Client
)

func sharedAniListHTTPClient() *http.Client {
	AnilistSharedMu.Lock()
	defer AnilistSharedMu.Unlock()
	if AnilistSharedClient == nil {
		AnilistSharedClient = NewAniListHTTPClient(anilistRequestInterval, AnilistMaxRetries)
	}
	return AnilistSharedClient
}

func CloseIdleAniListConnections() {
	AnilistSharedMu.Lock()
	client := AnilistSharedClient
	AnilistSharedMu.Unlock()
	if client != nil {
		client.CloseIdleConnections()
	}
}

func (t *aniListTransport) RoundTrip(req *http.Request) (*http.Response, error) {
	// The request is retried, so its body has to be replayable.
	var body []byte
	if req.Body != nil {
		var err error
		body, err = io.ReadAll(req.Body)
		if err != nil {
			_ = req.Body.Close()
			return nil, err
		}
		if err := req.Body.Close(); err != nil {
			return nil, err
		}
	}

	for attempt := 0; ; attempt++ {
		if err := t.pacer.Wait(req.Context()); err != nil {
			return nil, err
		}
		if body != nil {
			req.Body = io.NopCloser(bytes.NewReader(body))
		}
		resp, err := t.base.RoundTrip(req)
		if err != nil {
			return nil, err
		}
		t.pacer.Observe(resp.Header)
		if resp.StatusCode != http.StatusTooManyRequests {
			return resp, nil
		}

		delay := AniListRetryDelay(resp.Header, attempt)
		_, _ = io.Copy(io.Discard, io.LimitReader(resp.Body, 4096))
		_ = resp.Body.Close()
		if attempt >= t.maxRetries {
			return nil, fmt.Errorf("%w: gave up after %d attempts", core.ErrAniListRateLimited, attempt+1)
		}
		if req.Context().Err() != nil {
			return nil, req.Context().Err()
		}
		t.pacer.pause(delay)
	}
}

func AniListRetryDelay(header http.Header, attempt int) time.Duration {
	delay := time.Duration(0)
	if value := strings.TrimSpace(header.Get("Retry-After")); value != "" {
		if seconds, err := strconv.Atoi(value); err == nil && seconds > 0 {
			delay = time.Duration(seconds) * time.Second
		} else if when, err := http.ParseTime(value); err == nil {
			delay = time.Until(when)
		}
	}
	// A 429 without Retry-After still describes its window through
	// X-RateLimit-Reset; only back off blindly when neither is present.
	if delay <= 0 {
		if value := strings.TrimSpace(header.Get("X-RateLimit-Reset")); value != "" {
			if reset, err := strconv.ParseInt(value, 10, 64); err == nil {
				delay = time.Until(time.Unix(reset, 0))
			}
		}
	}
	if delay <= 0 {
		delay = AnilistRetryBaseDelay << attempt
	}
	if delay > anilistMaxRetryDelay {
		delay = anilistMaxRetryDelay
	}
	jitter := time.Duration(rand.Int63n(int64(delay/10) + 1)) // #nosec G404 -- retry jitter, not security-sensitive
	return delay + jitter
}
