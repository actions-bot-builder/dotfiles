// HTTP surface for torrent streams and their error responses.

package streaming

import (
	"encoding/json/v2"
	"errors"
	"fmt"
	"mime"
	"mime/multipart"
	"net/http"
	"path/filepath"
	"strconv"
	"strings"
	"time"

	"github.com/anacrolix/torrent/metainfo"
)

func (s *TorrentService) RegisterStreamRoutes(mux *http.ServeMux) {
	mux.HandleFunc("GET /api/torrents/{hash}/stream/{id}", s.handleStream)
	mux.HandleFunc("GET /api/torrents/{hash}/stream/{id}/{name...}", s.handleStream)
}

type TorrentErrorResponse struct {
	Error string `json:"error"`
}

func (s *TorrentService) AddUploadedTorrent(reader *multipart.Reader, fallbackTitle string) (*TorrentStream, error) {
	form, err := reader.ReadForm(TorrentUploadLimit)
	if err != nil {
		return nil, fmt.Errorf("read upload: %w", err)
	}
	defer func() { _ = form.RemoveAll() }()
	files := form.File["file"]
	if len(files) == 0 {
		return nil, fmt.Errorf("read uploaded torrent: %w", http.ErrMissingFile)
	}
	file, err := files[0].Open()
	if err != nil {
		return nil, fmt.Errorf("read uploaded torrent: %w", err)
	}
	defer func() { _ = file.Close() }()
	metainfoFile, err := metainfo.Load(file)
	if err != nil {
		return nil, fmt.Errorf("parse uploaded torrent: %w", err)
	}
	title := fallbackTitle
	if values, ok := form.Value["title"]; ok && len(values) > 0 {
		title = values[0]
	}
	return s.AddMetainfo(metainfoFile, title)
}

func (s *TorrentService) handleStream(w http.ResponseWriter, r *http.Request) {
	stream := s.Get(r.PathValue("hash"))
	if stream == nil {
		WriteTorrentError(w, http.StatusNotFound, ErrTorrentUnknown)
		return
	}
	id, err := strconv.Atoi(r.PathValue("id"))
	if err != nil {
		WriteTorrentError(w, http.StatusBadRequest, fmt.Errorf("file id must be a number"))
		return
	}
	if !stream.BeginRead() {
		WriteTorrentError(w, http.StatusNotFound, ErrTorrentUnknown)
		return
	}
	defer stream.EndRead()
	reader, file, err := stream.OpenFile(id)
	if err != nil {
		status := http.StatusConflict
		switch {
		case errors.Is(err, errTorrentUnknownFile):
			status = http.StatusNotFound
		case errors.Is(err, ErrTorrentMetadataPending):
			status = http.StatusServiceUnavailable
		}
		WriteTorrentError(w, status, err)
		return
	}
	defer func() { _ = reader.Close() }()
	stream.Touch()

	// A closed player must unblock a read that is waiting for a slow peer.
	reader.SetContext(r.Context())
	reader.SetReadahead(torrentReadAheadBytes)

	name := filepath.Base(file.Path)
	extension := strings.ToLower(filepath.Ext(name))
	contentType := mime.TypeByExtension(extension)
	if extension == ".mkv" {
		contentType = "video/x-matroska"
	}
	if contentType != "" {
		w.Header().Set("Content-Type", contentType)
	}
	http.ServeContent(w, r, name, time.Time{}, reader)
}

func writeTorrentJSON(w http.ResponseWriter, status int, value any) {
	data, err := json.Marshal(value)
	if err != nil {
		http.Error(w, err.Error(), http.StatusInternalServerError)
		return
	}
	w.Header().Set("Content-Type", "application/json")
	w.WriteHeader(status)
	_, _ = w.Write(data)
}

func WriteTorrentError(w http.ResponseWriter, status int, err error) {
	writeTorrentJSON(w, status, TorrentErrorResponse{Error: err.Error()})
}
