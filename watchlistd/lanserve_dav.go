// WebDAV listing so peers can browse a host's media inventory.

package watchlist

import (
	"encoding/xml"
	"fmt"
	"io"
	"net/http"
	"os"
	"path"
	"path/filepath"
	"slices"
	"strings"
	"time"
)

const httpMethodPropfind = "PROPFIND"

type davMultistatus struct {
	XMLName   xml.Name      `xml:"DAV: multistatus"`
	Responses []davResponse `xml:"response"`
}

type davResponse struct {
	Href     string      `xml:"href"`
	Propstat davPropstat `xml:"propstat"`
}

type davPropstat struct {
	Prop   davProp `xml:"prop"`
	Status string  `xml:"status"`
}

type davProp struct {
	DisplayName   string          `xml:"displayname,omitempty"`
	ContentLength *int64          `xml:"getcontentlength,omitempty"`
	LastModified  string          `xml:"getlastmodified,omitempty"`
	ContentType   string          `xml:"getcontenttype,omitempty"`
	ResourceType  davResourceType `xml:"resourcetype"`
}

type davResourceType struct {
	Collection *davCollection `xml:"collection,omitempty"`
}

type davCollection struct{}

type lanEntry struct {
	Name       string
	Href       string
	Size       int64
	ModTime    time.Time
	Collection bool
}

func (s *LANService) handleMedia(w http.ResponseWriter, r *http.Request) {
	const allowedMethods = "OPTIONS, GET, HEAD, " + httpMethodPropfind
	switch r.Method {
	case http.MethodOptions:
		w.Header().Set("DAV", "1")
		w.Header().Set("Allow", allowedMethods)
		w.WriteHeader(http.StatusOK)
		return
	case httpMethodPropfind:
		s.serveDAV(w, r)
		return
	case http.MethodGet, http.MethodHead:
		s.serveMediaContent(w, r)
		return
	default:
		w.Header().Set("Allow", allowedMethods)
		http.Error(w, "method not allowed", http.StatusMethodNotAllowed)
	}
}

func splitMediaPath(requestPath string) (id, rest string) {
	trimmed := strings.TrimPrefix(requestPath, "/media")
	trimmed = strings.TrimPrefix(trimmed, "/")
	if trimmed == "" {
		return "", ""
	}
	id, rest, _ = strings.Cut(trimmed, "/")
	return id, rest
}

func (s *LANService) serveDAV(w http.ResponseWriter, r *http.Request) {
	id, rest := splitMediaPath(r.URL.Path)

	depth := strings.TrimSpace(r.Header.Get("Depth"))
	includeChildren := depth != "0"

	var entries []lanEntry
	if id == "" {
		entries = append(entries, lanEntry{Name: "Media", Href: "/media/", Collection: true})
		if includeChildren {
			for _, item := range s.inventory() {
				entries = append(entries, lanEntry{
					Name:       item.Title,
					Href:       "/media/" + item.ID + "/",
					Collection: true,
				})
			}
		}
		writeDAVMultistatus(w, entries)
		return
	}

	target, ok := s.resolveMediaTarget(id, rest)
	if !ok {
		http.NotFound(w, r)
		return
	}
	entries = append(entries, target.selfEntry(r.URL.Path))
	if includeChildren {
		entries = append(entries, s.childEntries(r.URL.Path, target)...)
	}
	writeDAVMultistatus(w, entries)
}

func writeDAVMultistatus(w http.ResponseWriter, entries []lanEntry) {
	multistatus := davMultistatus{Responses: make([]davResponse, 0, len(entries))}
	for _, entry := range entries {
		resourceType := davResourceType{}
		if entry.Collection {
			resourceType.Collection = &davCollection{}
		}
		prop := davProp{
			DisplayName:  entry.Name,
			ResourceType: resourceType,
		}
		href := escapeHref(entry.Href)
		if !entry.ModTime.IsZero() {
			prop.LastModified = entry.ModTime.UTC().Format(http.TimeFormat)
		}
		if entry.Collection {
			prop.ContentType = "inode/directory"
		} else {
			size := entry.Size
			prop.ContentLength = &size
			prop.ContentType = mimeTypeFor(entry.Name)
		}
		multistatus.Responses = append(multistatus.Responses, davResponse{
			Href: href,
			Propstat: davPropstat{
				Prop:   prop,
				Status: "HTTP/1.1 200 OK",
			},
		})
	}
	data, err := xml.Marshal(multistatus)
	if err != nil {
		http.Error(w, "failed to encode WebDAV response", http.StatusInternalServerError)
		return
	}
	w.Header().Set("Content-Type", "application/xml; charset=utf-8")
	w.Header().Set("DAV", "1")
	w.WriteHeader(http.StatusMultiStatus)
	_, _ = w.Write([]byte(xml.Header))
	_, _ = w.Write(data)
}

// escapeHref percent-encodes the characters that would change the URL's
// meaning and the ones that would end the HTML attribute it is written into: a
// file named `a"onload=...` is legal on disk, and the listing must not let it
// inject markup. Keeping spaces and non-ASCII readable leaves Dolphin's WebDAV
// listings legible and avoids double-encoding.
func escapeHref(href string) string {
	var builder strings.Builder
	builder.Grow(len(href))
	for _, char := range href {
		switch {
		case char == '%' || char == '#' || char == '?' ||
			char == '"' || char == '<' || char == '>' || char == '&' || char == '`':
			fmt.Fprintf(&builder, "%%%02X", char)
		case char < 0x20 || char == 0x7f:
			fmt.Fprintf(&builder, "%%%02X", char)
		default:
			builder.WriteRune(char)
		}
	}
	return builder.String()
}

func mimeTypeFor(name string) string {
	switch strings.ToLower(filepath.Ext(name)) {
	case ".mkv":
		return "video/x-matroska"
	case ".mp4", ".m4v":
		return "video/mp4"
	case ".webm":
		return "video/webm"
	case ".avi":
		return "video/x-msvideo"
	case ".ts":
		return "video/mp2t"
	case ".mp3":
		return "audio/mpeg"
	case ".flac":
		return "audio/flac"
	case ".opus", ".ogg":
		return "audio/ogg"
	case ".epub":
		return "application/epub+zip"
	case ".pdf":
		return "application/pdf"
	case ".cbz":
		return "application/vnd.comicbook+zip"
	case ".cbr":
		return "application/vnd.comicbook-rar"
	}
	return "application/octet-stream"
}

type lanMediaTarget struct {
	Item         LocalShowAvailability
	AbsPath      string
	IsCollection bool
}

func (target lanMediaTarget) selfEntry(requestPath string) lanEntry {
	if target.AbsPath == "" {
		// Virtual collection wrapping a single book file.
		name := target.Item.Title
		if name == "" {
			name = target.Item.ID
		}
		return lanEntry{
			Name:       name,
			Href:       "/media/" + target.Item.ID + "/",
			Collection: true,
		}
	}
	if target.IsCollection {
		name := filepath.Base(strings.TrimSuffix(requestPath, "/"))
		if name == "" || name == "." || name == string(filepath.Separator) {
			name = target.Item.Title
		}
		return lanEntry{
			Name:       name,
			Href:       strings.TrimSuffix(requestPath, "/") + "/",
			ModTime:    fileModTime(target.AbsPath),
			Collection: true,
		}
	}
	return lanEntry{
		Name:       filepath.Base(target.AbsPath),
		Href:       requestPath,
		Size:       fileSize(target.AbsPath),
		ModTime:    fileModTime(target.AbsPath),
		Collection: false,
	}
}

func (s *LANService) childEntries(requestPath string, target lanMediaTarget) []lanEntry {
	if !target.IsCollection {
		return nil
	}
	baseHref := strings.TrimSuffix(requestPath, "/")
	if target.AbsPath == "" {
		filePath := target.Item.LocalPath
		return []lanEntry{{
			Name:    filepath.Base(filePath),
			Href:    baseHref + "/" + filepath.Base(filePath),
			Size:    fileSize(filePath),
			ModTime: fileModTime(filePath),
		}}
	}
	children, err := os.ReadDir(target.AbsPath)
	if err != nil {
		return nil
	}
	entries := make([]lanEntry, 0, len(children))
	for _, child := range children {
		info, err := child.Info()
		if err != nil {
			continue
		}
		href := baseHref + "/" + child.Name()
		if child.IsDir() {
			href += "/"
		}
		entries = append(entries, lanEntry{
			Name:       child.Name(),
			Href:       href,
			Size:       info.Size(),
			ModTime:    info.ModTime(),
			Collection: child.IsDir(),
		})
	}
	slices.SortFunc(entries, func(a, b lanEntry) int {
		return strings.Compare(strings.ToLower(a.Name), strings.ToLower(b.Name))
	})
	return entries
}

func (s *LANService) serveMediaContent(w http.ResponseWriter, r *http.Request) {
	id, rest := splitMediaPath(r.URL.Path)
	if id == "" {
		w.Header().Set("Content-Type", "text/html; charset=utf-8")
		_, _ = io.WriteString(w, "<!doctype html><html><body><ul>")
		for _, item := range s.inventory() {
			_, _ = fmt.Fprintf(w, "<li><a href=\"%s\">%s</a></li>",
				htmlEscape(escapeHref("/media/"+item.ID+"/")), htmlEscape(item.Title))
		}
		_, _ = io.WriteString(w, "</ul></body></html>")
		return
	}

	target, ok := s.resolveMediaTarget(id, rest)
	if !ok {
		http.NotFound(w, r)
		return
	}
	if target.IsCollection {
		entries := s.childEntries(r.URL.Path, target)
		w.Header().Set("Content-Type", "text/html; charset=utf-8")
		_, _ = io.WriteString(w, "<!doctype html><html><body><ul>")
		for _, entry := range entries {
			_, _ = fmt.Fprintf(w, "<li><a href=\"%s\">%s</a></li>",
				htmlEscape(escapeHref(entry.Href)), htmlEscape(entry.Name))
		}
		_, _ = io.WriteString(w, "</ul></body></html>")
		return
	}
	http.ServeFile(w, r, target.AbsPath)
}

// resolveMediaTarget maps /media/{id}/{rest} to a path inside the item's media
// directory; requests can never escape the marked media roots.
func (s *LANService) resolveMediaTarget(id, rest string) (lanMediaTarget, bool) {
	var item LocalShowAvailability
	found := false
	for _, candidate := range s.inventory() {
		if strings.EqualFold(candidate.ID, id) {
			item = candidate
			found = true
			break
		}
	}
	if !found || strings.TrimSpace(item.LocalPath) == "" {
		return lanMediaTarget{}, false
	}
	info, err := os.Stat(item.LocalPath)
	if err != nil {
		return lanMediaTarget{}, false
	}

	if info.IsDir() {
		absPath, ok := safeJoin(item.LocalPath, rest)
		if !ok || !s.pathAllowed(absPath) || !s.pathAllowedResolved(absPath) {
			return lanMediaTarget{}, false
		}
		info, err = os.Stat(absPath)
		if err != nil {
			return lanMediaTarget{}, false
		}
		return lanMediaTarget{Item: item, AbsPath: absPath, IsCollection: info.IsDir()}, true
	}

	// A book item is one file: expose a virtual collection holding it.
	cleaned := strings.Trim(strings.TrimSpace(rest), "/")
	if cleaned == "" {
		return lanMediaTarget{Item: item, IsCollection: true}, true
	}
	if cleaned != filepath.Base(item.LocalPath) || !s.pathAllowed(item.LocalPath) ||
		!s.pathAllowedResolved(item.LocalPath) {
		return lanMediaTarget{}, false
	}
	return lanMediaTarget{Item: item, AbsPath: item.LocalPath, IsCollection: false}, true
}

func safeJoin(base, rest string) (string, bool) {
	cleaned := path.Clean("/" + strings.ReplaceAll(strings.TrimSpace(rest), "\\", "/"))
	if cleaned == "/" {
		return base, true
	}
	relative := strings.TrimPrefix(cleaned, "/")
	for _, part := range strings.Split(relative, "/") {
		if part == "" || part == "." || part == ".." {
			return "", false
		}
	}
	joined := filepath.Join(base, filepath.FromSlash(relative))
	if rel, err := filepath.Rel(base, joined); err != nil || rel == ".." ||
		strings.HasPrefix(rel, ".."+string(filepath.Separator)) {
		return "", false
	}
	return joined, true
}

func (s *LANService) pathAllowed(absPath string) bool {
	for _, root := range s.mediaRoots() {
		if pathWithin(root, absPath) {
			return true
		}
	}
	return false
}

// pathAllowedResolved resolves symlinks before checking the shared roots, since
// Stat and ServeFile follow links that a textual path check cannot detect.
func (s *LANService) pathAllowedResolved(absPath string) bool {
	resolved, err := filepath.EvalSymlinks(absPath)
	if err != nil {
		return false
	}
	for _, root := range s.mediaRoots() {
		resolvedRoot, err := filepath.EvalSymlinks(root)
		if err != nil {
			continue
		}
		if pathWithin(resolvedRoot, resolved) {
			return true
		}
	}
	return false
}

func (s *LANService) mediaRoots() []string {
	roots := loadMarkedFolders(s.baseDir)
	if booksDir := loadBooksDirectory(s.baseDir); booksDir != "" {
		roots = append(roots, booksDir)
	}
	return roots
}

func pathWithin(root, absPath string) bool {
	rel, err := filepath.Rel(root, absPath)
	if err != nil {
		return false
	}
	return rel == "." || (rel != ".." && !strings.HasPrefix(rel, ".."+string(filepath.Separator)))
}

func fileSize(name string) int64 {
	if info, err := os.Stat(name); err == nil && !info.IsDir() {
		return info.Size()
	}
	return 0
}

func fileModTime(name string) time.Time {
	if info, err := os.Stat(name); err == nil {
		return info.ModTime()
	}
	return time.Time{}
}

func htmlEscape(value string) string {
	replacer := strings.NewReplacer("&", "&amp;", "<", "&lt;", ">", "&gt;", `"`, "&quot;")
	return replacer.Replace(value)
}
