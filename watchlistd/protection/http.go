// Local HTTP control surface for protected folders.
package protection

import (
	"encoding/json"
	"errors"
	"io"
	"net/http"
	"strings"
)

type httpHandler struct {
	manager *Manager
	mux     *http.ServeMux
}

func writeJSON(w http.ResponseWriter, status int, value any) {
	w.Header().Set("Content-Type", "application/json")
	w.WriteHeader(status)
	if err := json.NewEncoder(w).Encode(value); err != nil {
		return
	}
}

func writeError(w http.ResponseWriter, status int, err error) {
	writeJSON(w, status, map[string]string{"error": err.Error()})
}

func decodeBody(r *http.Request, out any) error {
	limited := io.LimitReader(r.Body, 1<<20)
	decoder := json.NewDecoder(limited)
	decoder.DisallowUnknownFields()
	if err := decoder.Decode(out); err != nil {
		return err
	}
	var extra any
	if err := decoder.Decode(&extra); !errors.Is(err, io.EOF) {
		return errors.New("request body must contain one JSON object")
	}
	return nil
}

func statusForError(err error) int {
	switch {
	case errors.Is(err, ErrConfirmRequired), errors.Is(err, ErrNotProtectedPath), errors.Is(err, ErrFolderNotFound):
		return http.StatusBadRequest
	case errors.Is(err, ErrRegistryReadOnly), errors.Is(err, ErrRegistryCorrupt):
		return http.StatusServiceUnavailable
	default:
		return http.StatusInternalServerError
	}
}

// NewHTTPHandler serves /api/protection/*. The watchlistd HTTP listener is
// loopback-only and app wraps mutating routes with its local-intent guard.
func NewHTTPHandler(manager *Manager) http.Handler {
	handler := &httpHandler{manager: manager, mux: http.NewServeMux()}
	handler.mux.HandleFunc("GET /api/protection/status", handler.status)
	handler.mux.HandleFunc("GET /api/protection/folders", handler.folders)
	handler.mux.HandleFunc("GET /api/protection/check", handler.check)
	handler.mux.HandleFunc("POST /api/protection/protect", handler.protect)
	handler.mux.HandleFunc("POST /api/protection/unprotect", handler.unprotect)
	handler.mux.HandleFunc("POST /api/protection/recover", handler.recover)
	handler.mux.HandleFunc("POST /api/protection/delete", handler.delete)
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.Header.Get("Origin") != "" {
			writeError(w, http.StatusForbidden, errors.New("this action requires a native client"))
			return
		}
		handler.mux.ServeHTTP(w, r)
	})
}

func (h *httpHandler) status(w http.ResponseWriter, _ *http.Request) {
	writeJSON(w, http.StatusOK, h.manager.Status())
}

func (h *httpHandler) folders(w http.ResponseWriter, _ *http.Request) {
	writeJSON(w, http.StatusOK, map[string]any{"folders": h.manager.List()})
}

func (h *httpHandler) check(w http.ResponseWriter, r *http.Request) {
	path := strings.TrimSpace(r.URL.Query().Get("path"))
	if path == "" {
		writeError(w, http.StatusBadRequest, errors.New("path is required"))
		return
	}
	protected, folder := h.manager.CheckPath(path)
	response := map[string]any{"protected": protected}
	if folder != nil {
		response["folder"] = folder
	}
	writeJSON(w, http.StatusOK, response)
}

type pathRequest struct {
	Path string `json:"path"`
}

func (h *httpHandler) protect(w http.ResponseWriter, r *http.Request) {
	var request pathRequest
	if err := decodeBody(r, &request); err != nil || strings.TrimSpace(request.Path) == "" {
		if err == nil {
			err = errors.New("path is required")
		}
		writeError(w, http.StatusBadRequest, err)
		return
	}
	if err := h.manager.Protect(r.Context(), request.Path); err != nil {
		writeError(w, statusForError(err), err)
		return
	}
	writeJSON(w, http.StatusOK, h.manager.Status())
}

func (h *httpHandler) unprotect(w http.ResponseWriter, r *http.Request) {
	var request pathRequest
	if err := decodeBody(r, &request); err != nil || strings.TrimSpace(request.Path) == "" {
		if err == nil {
			err = errors.New("path is required")
		}
		writeError(w, http.StatusBadRequest, err)
		return
	}
	if err := h.manager.Unprotect(r.Context(), request.Path); err != nil {
		writeError(w, statusForError(err), err)
		return
	}
	writeJSON(w, http.StatusOK, h.manager.Status())
}

func (h *httpHandler) recover(w http.ResponseWriter, r *http.Request) {
	if err := h.manager.Recover(r.Context()); err != nil {
		writeError(w, statusForError(err), err)
		return
	}
	writeJSON(w, http.StatusOK, h.manager.Status())
}

type deleteRequest struct {
	Paths   []string `json:"paths"`
	Confirm bool     `json:"confirm"`
}

func (h *httpHandler) delete(w http.ResponseWriter, r *http.Request) {
	var request deleteRequest
	if err := decodeBody(r, &request); err != nil {
		writeError(w, http.StatusBadRequest, err)
		return
	}
	if err := h.manager.DeleteAuthorized(request.Paths, request.Confirm); err != nil {
		writeError(w, statusForError(err), err)
		return
	}
	writeJSON(w, http.StatusOK, map[string]any{"deleted": len(request.Paths)})
}
