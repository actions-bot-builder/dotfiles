// Builds the watchlist calendar and publishes it to a GitHub gist.

package watchlist

import (
	"bytes"
	"context"
	"encoding/json/v2"
	"errors"
	"fmt"
	"io"
	"log/slog"
	"net/http"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"sync/atomic"
	"time"
	"unicode/utf8"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/ghauth"
	"github.com/samber/lo"
)

var ErrCalendarPublishDeferred = errors.New("watchlist source has uncommitted changes; calendar publish deferred")

const (
	calendarFilename          = "media.ics"
	iCalendarDateLayout       = "20060102"
	iCalendarTimestampLayout  = "20060102T150405Z"
	iCalendarDefaultTimestamp = "20260101T000000Z"
)

// A calendar sync request that arrives while one is already running answers
// immediately instead of queueing a second full pass.
var isCalendarSyncRequestRunning atomic.Bool

type GistAuthOrNotFoundError struct {
	StatusCode int
}

func (e *GistAuthOrNotFoundError) Error() string {
	return fmt.Sprintf("gist revision lookup HTTP %d (token lacks gist scope or gist not found)", e.StatusCode)
}

func getICSPath() string {
	return filepath.Join(getBaseDir(), calendarFilename)
}

var calendarSyncMu watchlistMutex

type calendarSyncJob struct {
	running bool
	dirty   bool
}

var calendarSyncJobsMu watchlistMutex
var calendarSyncJobs = make(map[string]*calendarSyncJob)
var calendarSourceStateMu watchlistMutex
var calendarSourceDirty = make(map[string]bool)
var calendarPublishPending = make(map[string]bool)

func scheduleCalendarSync(repoPath string) {
	key := filepath.Clean(repoPath)
	calendarSourceStateMu.Lock()
	calendarSourceDirty[key] = true
	calendarSourceStateMu.Unlock()
	if err := SyncCalendar(context.Background(), repoPath, false); err != nil && !errors.Is(err, ErrCalendarPublishDeferred) {
		slog.Error("Watchlist: failed to update local calendar after API mutation", "error", err)
	}
}

func ScheduleCalendarSync(repoPath string) {
	key := filepath.Clean(repoPath)
	if ghauth.Token() == "" {
		calendarSourceStateMu.Lock()
		delete(calendarSourceDirty, key)
		calendarSourceStateMu.Unlock()
		if err := SyncCalendar(context.Background(), repoPath, false); err != nil && !errors.Is(err, ErrCalendarPublishDeferred) {
			slog.Error("Watchlist: local calendar sync after dotfiles sync failed", "error", err)
		}
		return
	}
	calendarSyncJobsMu.Lock()
	job := calendarSyncJobs[key]
	if job == nil {
		job = &calendarSyncJob{}
		calendarSyncJobs[key] = job
	}
	if job.running {
		job.dirty = true
		calendarSyncJobsMu.Unlock()
		calendarSourceStateMu.Lock()
		delete(calendarSourceDirty, key)
		calendarSourceStateMu.Unlock()
		return
	}
	if !startWatchlistBackgroundJob() {
		calendarSyncJobsMu.Unlock()
		return
	}
	job.running = true
	calendarSyncJobsMu.Unlock()
	calendarSourceStateMu.Lock()
	delete(calendarSourceDirty, key)
	calendarSourceStateMu.Unlock()

	go func() {
		defer finishWatchlistBackgroundJob()
		for {
			ctx, cancel := context.WithTimeout(context.Background(), 2*time.Minute)
			err := SyncCalendar(ctx, repoPath, false)
			cancel()
			if err != nil {
				if errors.Is(err, ErrCalendarPublishDeferred) {
					slog.Debug("Watchlist: calendar publish deferred after API mutation")
				} else {
					slog.Error("Watchlist: calendar sync after API mutation failed", "error", err)
				}
			}

			calendarSyncJobsMu.Lock()
			if job.dirty {
				job.dirty = false
				calendarSyncJobsMu.Unlock()
				continue
			}
			job.running = false
			delete(calendarSyncJobs, key)
			calendarSyncJobsMu.Unlock()
			return
		}
	}()
}

func SyncCalendar(ctx context.Context, repoPath string, force bool) error {
	calendarSyncMu.Lock()
	defer calendarSyncMu.Unlock()

	sourceRevision, err := currentCalendarSourceRevision()
	if err != nil {
		return err
	}
	upcoming := upcomingCalendarItems()
	calendarBytes := renderCalendarICS(upcoming, sourceRevision)
	return publishCalendar(ctx, repoPath, ghauth.Token(), calendarBytes, len(upcoming), force)
}

// upcomingCalendarItems lists the dated premieres the calendar shows. Only
// next_release_date generates events; release_date is historical.
func upcomingCalendarItems() []*MediaItem {
	items := LoadItemsMetadata()
	ignored := lo.SliceToMap(LoadIgnored(), func(id string) (string, bool) { return id, true })
	var upcoming []*MediaItem
	for i := range items {
		item := &items[i]
		releaseDate := strings.TrimSpace(lo.FromPtr(item.NextReleaseDate))
		if releaseDate == "" || ignored[item.ID] || lo.FromPtr(item.IsIgnored) {
			continue
		}
		if _, err := time.Parse(time.DateOnly, releaseDate); err == nil {
			upcoming = append(upcoming, item)
		}
	}
	slices.SortFunc(upcoming, func(left, right *MediaItem) int {
		if compared := strings.Compare(*left.NextReleaseDate, *right.NextReleaseDate); compared != 0 {
			return compared
		}
		return strings.Compare(left.ID, right.ID)
	})
	return upcoming
}

func renderCalendarICS(upcoming []*MediaItem, sourceRevision string) []byte {
	var buf bytes.Buffer
	writeICSLine(&buf, "BEGIN:VCALENDAR")
	writeICSLine(&buf, "VERSION:2.0")
	writeICSLine(&buf, "PRODID:-//CommonUI//MyMedia Watchlist//EN")
	writeICSLine(&buf, "CALSCALE:GREGORIAN")
	writeICSLine(&buf, "METHOD:PUBLISH")
	writeICSLine(&buf, "X-WR-CALNAME:Media Premieres")
	if sourceRevision != "" {
		writeICSLine(&buf, "X-MYMEDIA-SOURCE-REVISION:"+sourceRevision)
	}

	for _, item := range upcoming {
		airDate := *item.NextReleaseDate
		dtstart := strings.ReplaceAll(airDate, "-", "")
		dtend := dtstart
		if t, err := time.Parse(time.DateOnly, airDate); err == nil {
			dtend = t.AddDate(0, 0, 1).Format(iCalendarDateLayout)
		}
		uid := fmt.Sprintf("%s-%s@mymedia.local", item.ID, dtstart)

		writeICSLine(&buf, "BEGIN:VEVENT")
		writeICSLine(&buf, "UID:"+uid)
		writeICSLine(&buf, "DTSTAMP:"+calendarEventTimestamp(*item))
		writeICSLine(&buf, "DTSTART;VALUE=DATE:"+dtstart)
		writeICSLine(&buf, "DTEND;VALUE=DATE:"+dtend)
		writeICSLine(&buf, "SUMMARY:"+calendarEventSummary(*item))
		if strings.HasPrefix(item.ID, providerPrefixIMDb) {
			writeICSLine(&buf, "DESCRIPTION:https://www.imdb.com/title/"+item.ID+"/")
		}
		writeICSLine(&buf, "STATUS:CONFIRMED")
		writeICSLine(&buf, "TRANSP:TRANSPARENT")
		writeICSLine(&buf, "SEQUENCE:1")
		writeICSLine(&buf, "END:VEVENT")
	}

	writeICSLine(&buf, "END:VCALENDAR")
	return buf.Bytes()
}

const icsMaxLineOctets = 75

// writeICSLine writes one RFC 5545 content line, folding it at 75 octets with
// a CRLF + single space continuation without splitting a UTF-8 rune.
func writeICSLine(buf *bytes.Buffer, line string) {
	remaining := line
	first := true
	for {
		limit := icsMaxLineOctets
		if !first {
			buf.WriteString("\r\n ")
			limit--
		}
		if len(remaining) <= limit {
			buf.WriteString(remaining)
			break
		}
		cut := limit
		for cut > 0 && !utf8.RuneStart(remaining[cut]) {
			cut--
		}
		if cut == 0 {
			cut = limit
		}
		buf.WriteString(remaining[:cut])
		remaining = remaining[cut:]
		first = false
	}
	buf.WriteString("\r\n")
}

// calendarEventTimestamp derives DTSTAMP from creation time so a rebuilt
// calendar keeps the same bytes and neither git nor the Gist sees churn.
func calendarEventTimestamp(item MediaItem) string {
	if item.AddedAt.IsZero() {
		return iCalendarDefaultTimestamp
	}
	return item.AddedAt.UTC().Format(iCalendarTimestampLayout)
}

func calendarEventSummary(item MediaItem) string {
	title := item.Title
	if len([]rune(title)) > 20 {
		title = string([]rune(title)[:19]) + "…"
	}
	summary := calendarTypePrefix(item.Type) + " " + escapeICSText(title)
	if item.NextReleaseUnit != nil {
		if *item.NextReleaseUnit > 0 {
			unit := "S"
			if item.UnitName != nil && len(*item.UnitName) > 0 {
				unit = string([]rune(*item.UnitName)[:1])
			}
			summary += fmt.Sprintf(" %s%02d", unit, *item.NextReleaseUnit)
		}
	} else if item.Type == MediaTypeTV && item.TotalUnits != nil {
		summary += fmt.Sprintf(" S%02d", *item.TotalUnits+1)
	}
	return summary
}

func calendarTypePrefix(mediaType MediaType) string {
	switch mediaType {
	case MediaTypeGame:
		return "🎮"
	case MediaTypeBook, MediaTypeNovel:
		return "📖"
	case MediaTypeManga:
		return "📚"
	}
	return "🎬"
}

func escapeICSText(value string) string {
	value = strings.ReplaceAll(value, "\\", "\\\\")
	value = strings.ReplaceAll(value, ",", "\\,")
	value = strings.ReplaceAll(value, ";", "\\;")
	value = strings.ReplaceAll(value, "\n", `\n`)
	return strings.ReplaceAll(value, "\r", "")
}

// publishCalendar writes the local file and pushes the Gist. A content that did
// not change still republishes when an earlier push failed, and an empty answer
// never replaces a populated file.
func publishCalendar(ctx context.Context, repoPath, token string,
	calendarBytes []byte, events int, force bool) error {
	icsPath := getICSPath()
	calendarKey := filepath.Clean(repoPath)
	existing, readErr := os.ReadFile(icsPath)
	if readErr != nil && !os.IsNotExist(readErr) {
		return fmt.Errorf("read existing calendar: %w", readErr)
	}
	contentChanged := readErr != nil || !bytes.Equal(existing, calendarBytes)
	if events == 0 && strings.Contains(string(existing), "BEGIN:VEVENT") {
		slog.Warn("Watchlist: refusing to replace a populated calendar with an empty result")
		return nil
	}

	calendarSourceStateMu.Lock()
	if contentChanged || force {
		calendarPublishPending[calendarKey] = true
	}
	publishPending := calendarPublishPending[calendarKey]
	calendarSourceStateMu.Unlock()
	if !force && !contentChanged && !publishPending {
		if info, err := os.Stat(icsPath); err == nil && time.Since(info.ModTime()) < 24*time.Hour {
			return nil
		}
	}
	if contentChanged || force {
		if err := writeCalendarFile(icsPath, calendarBytes); err != nil {
			return err
		}
	}

	if token == "" {
		slog.Warn("Watchlist: No GH_TOKEN found, skipping Gist sync")
		return nil
	}
	calendarSourceStateMu.Lock()
	sourceDirty := calendarSourceDirty[calendarKey]
	calendarSourceStateMu.Unlock()
	if sourceDirty {
		return fmt.Errorf("%w: waiting for dotfiles sync", ErrCalendarPublishDeferred)
	}

	if err := patchCalendarGist(ctx, calendarBytes, token); err != nil {
		var gistAuthErr *GistAuthOrNotFoundError
		if errors.As(err, &gistAuthErr) {
			slog.Warn("Watchlist: Gist not accessible with current token, writing local calendar", "status", gistAuthErr.StatusCode)
			if contentChanged || force {
				if writeErr := writeCalendarFile(icsPath, calendarBytes); writeErr != nil {
					return writeErr
				}
			}
			return nil
		}
		return err
	}
	calendarSourceStateMu.Lock()
	delete(calendarPublishPending, calendarKey)
	calendarSourceStateMu.Unlock()

	if !contentChanged && !force {
		if err := os.Chtimes(icsPath, time.Now(), time.Now()); err != nil {
			return fmt.Errorf("update calendar sync time: %w", err)
		}
	}

	slog.Debug("Watchlist: Successfully pushed calendar to Gist")
	return nil
}

// The revision stamped into the published ICS so a client can tell a stale local
// file from a current one; the Gist carries the same value inside the content.
func currentCalendarSourceRevision() (string, error) {
	return GetRevision()
}

func writeCalendarFile(path string, content []byte) error {
	if err := writeFileAtomicInDir(path, content, 0o755, 0o644); err != nil {
		return fmt.Errorf("write ics: %w", err)
	}
	return nil
}

func patchCalendarGist(ctx context.Context, content []byte, token string) error {
	const gistID = "36e3edfb896ad747c91db999f3065e3e"
	gistClient := NewGistClient(httpClient, gistID)
	getResp, err := gistClient.GetGist(ctx, token)
	if err != nil {
		return fmt.Errorf("%w: gist revision lookup failed: %w", ErrCalendarPublishDeferred, err)
	}
	defer func() { _ = getResp.Body.Close() }()
	if err := classifyGistStatus("revision lookup", getResp.StatusCode, nil); err != nil {
		return err
	}
	etag := getResp.Header.Get("ETag")
	if etag == "" {
		return fmt.Errorf("gist revision lookup did not return an ETag; refusing an unconditional calendar update")
	}
	if !bytes.Contains(content, []byte("BEGIN:VEVENT")) {
		existingBody, readErr := io.ReadAll(getResp.Body)
		if readErr != nil {
			return fmt.Errorf("read gist revision before calendar publish: %w", readErr)
		}
		var existing calendarGistDocument
		if err := json.Unmarshal(existingBody, &existing); err != nil {
			return fmt.Errorf("%w: decode published gist before calendar publish: %w", ErrCalendarPublishDeferred, err)
		}
		if file, ok := existing.Files[calendarFilename]; ok && strings.Contains(file.Content, "BEGIN:VEVENT") {
			return fmt.Errorf("%w: refusing to replace a populated published calendar with an empty result", ErrCalendarPublishDeferred)
		}
	}
	payload := calendarGistDocument{
		Files: map[string]calendarGistFile{
			calendarFilename: {Content: string(content)},
		},
	}
	body, err := json.Marshal(payload)
	if err != nil {
		return fmt.Errorf("encode gist calendar update: %w", err)
	}
	strongETag := strings.TrimPrefix(etag, "W/")
	if err := checkMasterPublication(ctx); err != nil {
		return err
	}
	patchResp, err := gistClient.PatchGist(ctx, token, body, strongETag)
	if err != nil {
		return fmt.Errorf("%w: gist patch failed: %w", ErrCalendarPublishDeferred, err)
	}

	if patchResp.StatusCode == http.StatusBadRequest && strongETag != "" {
		_ = patchResp.Body.Close()
		if err := checkMasterPublication(ctx); err != nil {
			return err
		}
		retryResp, retryDoErr := gistClient.PatchGist(ctx, token, body, "")
		if retryDoErr != nil {
			return fmt.Errorf("%w: gist patch retry without If-Match failed: %w", ErrCalendarPublishDeferred, retryDoErr)
		}
		patchResp = retryResp
	}
	defer func() { _ = patchResp.Body.Close() }()

	if patchResp.StatusCode == http.StatusPreconditionFailed {
		return fmt.Errorf("%w: gist changed concurrently; calendar update deferred", ErrCalendarPublishDeferred)
	}
	var respBody []byte
	if patchResp.StatusCode >= 400 {
		respBody, _ = io.ReadAll(patchResp.Body)
	}
	if err := classifyGistStatus("patch", patchResp.StatusCode, respBody); err != nil {
		return err
	}
	return nil
}

type calendarGistDocument struct {
	Files map[string]calendarGistFile `json:"files"`
}

type calendarGistFile struct {
	Content string `json:"content"`
}

func classifyGistStatus(op string, status int, body []byte) error {
	switch {
	case status == http.StatusUnauthorized || status == http.StatusForbidden || status == http.StatusNotFound:
		return &GistAuthOrNotFoundError{StatusCode: status}
	case status >= 500:
		return fmt.Errorf("%w: gist server error HTTP %d; calendar update deferred", ErrCalendarPublishDeferred, status)
	case status >= 400:
		return fmt.Errorf("gist %s HTTP %d: %s", op, status, strings.TrimSpace(string(body)))
	}
	return nil
}

func setGitHubHeaders(req *http.Request, token string) {
	req.Header.Set("Authorization", "Bearer "+token)
	req.Header.Set("Accept", "application/vnd.github+json")
	req.Header.Set("X-GitHub-Api-Version", "2022-11-28")
}
