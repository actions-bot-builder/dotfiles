// Filename-to-title matching for the availability scan, precomputed per candidate.

package core

import (
	"context"
	"os"
	"path/filepath"
	"regexp"
	"slices"
	"strings"
	"unicode"

	"github.com/actions-bot-builder/dotfiles/watchlistd/mediamatch"
)

var (
	bookSplit = regexp.MustCompile(`\s*[-_–—]\s*`)

	mediaExtensions = map[string]struct{}{
		".mp4": {}, ".mkv": {}, ".avi": {}, ".mov": {}, ".webm": {},
		".flv": {}, ".wmv": {}, ".m4v": {}, ".ts": {}, ".mp3": {},
		".flac": {}, ".wav": {}, ".m4a": {}, ".opus": {}, ".ogg": {}, ".aac": {},
	}

	bookExtensions = map[string]struct{}{
		".epub": {}, ".pdf": {}, ".cbz": {}, ".cbr": {}, ".azw3": {}, ".mobi": {},
	}
)

func AlphanumericKey(s string) string {
	return alphanumericKey(s)
}

func alphanumericKey(s string) string {
	return mediamatch.AlphanumericKey(s)
}

// preparedTitle is a show title with its cleaned alphanumeric key and word
// tokens computed once, so matching many candidates never re-runs the cleanup
// regexes for the same title.
type PreparedTitle struct {
	key   string
	words []string
	part  string
}

// preparedName is a candidate file or directory name with the same cleanup
// applied once; one name is matched against many titles.
type PreparedName struct {
	key          string
	primaryWords []string
	aliasWords   [][]string
	part         string
}

func PrepareTitle(title string) PreparedTitle {
	pt := mediamatch.PrepareTitle(title)
	return PreparedTitle{key: pt.Key, words: pt.Words, part: pt.Part}
}

func PrepareName(name string) PreparedName {
	pn := mediamatch.PrepareName(name)
	return PreparedName{key: pn.Key, primaryWords: pn.PrimaryWords, aliasWords: pn.AliasWords, part: pn.Part}
}

func (p PreparedName) Matches(t PreparedTitle) bool {
	pn := mediamatch.PreparedName{Key: p.key, PrimaryWords: p.primaryWords, AliasWords: p.aliasWords, Part: p.part}
	return pn.Matches(mediamatch.PreparedTitle{Key: t.key, Words: t.words, Part: t.part})
}

// entryNumber is an explicit part number, or a trailing short number such as
// "Example Novel C 2" in a title.
func (t PreparedTitle) entryNumber() string {
	if t.part != "" {
		return t.part
	}
	return trailingShortNumber(t.words)
}

func (p PreparedName) entryNumber() string {
	if p.part != "" {
		return p.part
	}
	return trailingShortNumber(p.primaryWords)
}

func trailingShortNumber(words []string) string {
	if len(words) < 2 {
		return ""
	}
	last := words[len(words)-1]
	if len(last) == 0 || len(last) > 2 {
		return ""
	}
	for _, r := range last {
		if !unicode.IsDigit(r) {
			return ""
		}
	}
	return last
}

func NameMatchesTitle(candidate, title string) bool {
	return PrepareName(candidate).Matches(PrepareTitle(title))
}

// matchesMovie is the film-aware comparison: "Example Novel C Part Two" only matches a
// title with the same entry number, so it never answers for "Example Novel C".
func (p PreparedName) MatchesMovie(t PreparedTitle) bool {
	if p.entryNumber() != t.entryNumber() {
		return false
	}
	return p.Matches(t)
}

// preparedBookFile is a book file with the keys matching needs computed once,
// so a library of titles is compared against plain strings instead of re-running
// the cleanup regexes for every (title, file) pair.
type preparedBookFile struct {
	path  string
	key   string
	parts []string
}

// preparedBookTitle is one title's keys, computed once per item.
type preparedBookTitle struct {
	key        string
	creatorKey string
}

func prepareBookFile(path, fileName string) preparedBookFile {
	cleanFile := fileName
	if isBookFileName(cleanFile) {
		cleanFile = strings.TrimSuffix(cleanFile, filepath.Ext(cleanFile))
	}
	cleanFile = strings.TrimSpace(cleanFile)
	file := preparedBookFile{path: path, key: alphanumericKey(cleanFile)}
	for _, part := range bookSplit.Split(cleanFile, -1) {
		file.parts = append(file.parts, alphanumericKey(part))
	}
	return file
}

func PrepareBookTitle(title, creator string) preparedBookTitle {
	return preparedBookTitle{
		key:        alphanumericKey(title),
		creatorKey: alphanumericKey(strings.TrimSpace(creator)),
	}
}

func (title preparedBookTitle) Matches(file preparedBookFile) bool {
	if title.key == "" || file.key == "" {
		return false
	}
	if strings.Contains(file.key, title.key) {
		return true
	}
	if slices.Contains(file.parts, title.key) {
		return true
	}
	if title.creatorKey != "" && len(title.key) > 4 {
		prefixLen := min(8, len(title.key))
		return strings.Contains(file.key, title.creatorKey) &&
			strings.Contains(file.key, title.key[:prefixLen])
	}
	return false
}

func BookMatchesTitle(fileName, title, creator string) bool {
	return PrepareBookTitle(title, creator).Matches(prepareBookFile("", fileName))
}

// indexedMediaDir caches prepared names so each title match reuses one disk scan
// and avoids repeating filename normalization.
type IndexedMediaDir struct {
	path          string
	MediaNames    []PreparedName
	NamePrepared  PreparedName
	ContainsMedia bool
	Subdirs       []IndexedMediaDir
}

func IndexMediaDir(ctx context.Context, dirPath string, depth int) (IndexedMediaDir, error) {
	if err := ctx.Err(); err != nil {
		return IndexedMediaDir{}, err
	}
	name := filepath.Base(dirPath)
	dir := IndexedMediaDir{path: dirPath, NamePrepared: PrepareName(name)}
	if depth > 3 {
		return dir, nil
	}
	entries, err := os.ReadDir(dirPath)
	if err != nil {
		return dir, nil
	}
	for _, entry := range entries {
		if err := ctx.Err(); err != nil {
			return IndexedMediaDir{}, err
		}
		if !entry.IsDir() && IsMediaFileName(entry.Name()) {
			dir.MediaNames = append(dir.MediaNames, PrepareName(entry.Name()))
		}
	}
	dir.ContainsMedia = len(dir.MediaNames) > 0
	for _, entry := range entries {
		if err := ctx.Err(); err != nil {
			return IndexedMediaDir{}, err
		}
		if !entry.IsDir() {
			continue
		}
		sub, err := IndexMediaDir(ctx, filepath.Join(dirPath, entry.Name()), depth+1)
		if err != nil {
			return IndexedMediaDir{}, err
		}
		if sub.ContainsMedia {
			dir.ContainsMedia = true
			dir.Subdirs = append(dir.Subdirs, sub)
		}
	}
	return dir, nil
}

func searchIndexedDir(dir IndexedMediaDir, pt PreparedTitle, bestPath *string, depth int,
	match func(PreparedName, PreparedTitle) bool) {
	if depth > 3 {
		return
	}
	for i := range dir.MediaNames {
		if match(dir.MediaNames[i], pt) {
			if *bestPath == "" || dir.path < *bestPath {
				*bestPath = dir.path
			}
			break
		}
	}
	for _, sub := range dir.Subdirs {
		if match(sub.NamePrepared, pt) && sub.ContainsMedia {
			if *bestPath == "" || sub.path < *bestPath {
				*bestPath = sub.path
			}
			continue
		}
		searchIndexedDir(sub, pt, bestPath, depth+1, match)
	}
}

func FindMatchingMedia(title string, roots []IndexedMediaDir) string {
	return findMatchingWithMatcher(title, roots, PreparedName.Matches)
}

// findMatchingMovie keeps numbered films apart: a "Part Two" release directory
// does not make its base title available.
func FindMatchingMovie(title string, roots []IndexedMediaDir) string {
	return findMatchingWithMatcher(title, roots, PreparedName.MatchesMovie)
}

func findMatchingWithMatcher(title string, roots []IndexedMediaDir,
	match func(PreparedName, PreparedTitle) bool) string {
	pt := PrepareTitle(title)
	if pt.key == "" {
		return ""
	}
	var bestPath string
	for _, root := range roots {
		searchIndexedDir(root, pt, &bestPath, 0, match)
	}
	return bestPath
} // prepareBookFiles tokenizes every book file once; matching titles then runs
// over precomputed keys instead of re-cleaning each file name per title.
func PrepareBookFiles(booksDir string) []preparedBookFile {
	files, _ := PrepareBookFilesWithContext(context.Background(), booksDir)
	return files
}

func PrepareBookFilesWithContext(ctx context.Context, booksDir string) ([]preparedBookFile, error) {
	if booksDir == "" {
		return nil, nil
	}
	var files []preparedBookFile
	err := filepath.WalkDir(booksDir, func(path string, entry os.DirEntry, err error) error {
		if contextErr := ctx.Err(); contextErr != nil {
			return contextErr
		}
		if err != nil {
			return nil
		}
		if !entry.IsDir() && isBookFileName(entry.Name()) {
			files = append(files, prepareBookFile(path, entry.Name()))
		}
		return nil
	})
	if err != nil {
		return nil, err
	}
	return files, nil
}

func FindMatchingBook(title preparedBookTitle, bookFiles []preparedBookFile) string {
	if title.key == "" {
		return ""
	}
	for _, file := range bookFiles {
		if title.Matches(file) {
			return file.path
		}
	}
	return ""
}
