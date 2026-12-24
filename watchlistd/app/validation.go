// Validates requests against the generated OpenAPI document and writes the error bodies.

package app

import (
	"encoding/json/v2"
	"fmt"
	"log/slog"
	"net/http"
	"strings"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	streaming "github.com/actions-bot-builder/dotfiles/watchlistd/streaming"
	"github.com/getkin/kin-openapi/openapi3"
	"github.com/getkin/kin-openapi/openapi3filter"
	"github.com/getkin/kin-openapi/routers"
)

// specRoute is the OpenAPI operation behind one generated route. The generated
// server does the routing; the document only validates the selected operation.
type specRoute struct {
	Path      string
	Method    string
	PathItem  *openapi3.PathItem
	Operation *openapi3.Operation
}

// loadSpecRoutes indexes operations by the "METHOD /path/{param}" ServeMux
// pattern oapi-codegen registers.
func LoadSpecRoutes(document *openapi3.T) map[string]specRoute {
	if document == nil || document.Paths == nil {
		return nil
	}
	routes := make(map[string]specRoute, len(document.Paths.Map())*2)
	for path, item := range document.Paths.Map() {
		if item == nil {
			continue
		}
		for method, operation := range item.Operations() {
			if operation == nil || operation.OperationID == "" {
				continue
			}
			routes[method+" "+path] = specRoute{
				Path:      path,
				Method:    method,
				PathItem:  item,
				Operation: operation,
			}
		}
	}
	return routes
}

// newRequestValidator validates requests against the embedded OpenAPI document.
// Running inside the generated router, Pattern and PathValue already identify
// the operation, so no second router is needed.
func newRequestValidator(document *openapi3.T, routes map[string]specRoute) func(http.Handler) http.Handler {
	return func(next http.Handler) http.Handler {
		return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
			route, ok := routes[r.Pattern]
			if !ok {
				// A miss means the handler was wired to a mismatched spec copy.
				core.WriteAPIError(w, http.StatusInternalServerError, core.ApiErrorRouteNotModelled,
					fmt.Sprintf("no OpenAPI operation for route %q", r.Pattern))
				return
			}
			if err := validateSpecRequest(r, document, route); err != nil {
				WriteGeneratedRequestError(w, r, core.ApiErrorSchemaValidationFailed, err)
				return
			}
			next.ServeHTTP(w, r)
		})
	}
}

func WriteGeneratedRequestError(w http.ResponseWriter, r *http.Request, code core.ApiErrorCode, err error) {
	if isTorrentRoutePattern(r.Pattern) {
		streaming.WriteTorrentError(w, http.StatusBadRequest, err)
		return
	}
	core.WriteAPIError(w, http.StatusBadRequest, code, err.Error())
}

func isTorrentRoutePattern(pattern string) bool {
	_, path, ok := strings.Cut(pattern, " ")
	return ok && (path == "/api/torrents" || strings.HasPrefix(path, "/api/torrents/"))
}

func validateSpecRequest(r *http.Request, document *openapi3.T, route specRoute) error {
	input := &openapi3filter.RequestValidationInput{
		Request:    r,
		PathParams: SpecPathParams(route.Path, r),
		Route: &routers.Route{
			Spec:      document,
			Path:      route.Path,
			Method:    route.Method,
			PathItem:  route.PathItem,
			Operation: route.Operation,
		},
		Options: &openapi3filter.Options{MultiError: true},
	}
	return openapi3filter.ValidateRequest(r.Context(), input)
}

func SpecPathParams(template string, r *http.Request) map[string]string {
	var params map[string]string
	for {
		start := strings.IndexByte(template, '{')
		if start < 0 {
			break
		}
		rest := template[start+1:]
		end := strings.IndexByte(rest, '}')
		if end < 0 {
			break
		}
		if params == nil {
			params = make(map[string]string, 2)
		}
		name := rest[:end]
		params[name] = r.PathValue(name)
		template = rest[end+1:]
	}
	return params
}

type apiLogResponseWriter struct {
	http.ResponseWriter
	status int
	body   []byte
}

func (writer *apiLogResponseWriter) WriteHeader(status int) {
	if writer.status != 0 {
		return
	}
	writer.status = status
	writer.ResponseWriter.WriteHeader(status)
}

func (writer *apiLogResponseWriter) Write(body []byte) (int, error) {
	if writer.status == 0 {
		writer.WriteHeader(http.StatusOK)
	}
	if writer.status >= http.StatusBadRequest && len(writer.body) < 4096 {
		remaining := 4096 - len(writer.body)
		captured := body
		if len(captured) > remaining {
			captured = captured[:remaining]
		}
		writer.body = append(writer.body, captured...)
	}
	return writer.ResponseWriter.Write(body)
}

func (writer *apiLogResponseWriter) Flush() {
	if writer.status == 0 {
		writer.WriteHeader(http.StatusOK)
	}
	if flusher, ok := writer.ResponseWriter.(http.Flusher); ok {
		flusher.Flush()
	}
}

func (writer *apiLogResponseWriter) Unwrap() http.ResponseWriter {
	return writer.ResponseWriter
}

func apiErrorLoggingMiddleware(next http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		started := time.Now()
		writer := &apiLogResponseWriter{ResponseWriter: w}
		next.ServeHTTP(writer, r)
		if writer.status < http.StatusBadRequest {
			return
		}
		var payload struct {
			Code    string `json:"code"`
			Message string `json:"message"`
		}
		_ = json.Unmarshal(writer.body, &payload)
		slog.Error("Watchlist API request failed",
			"method", r.Method,
			"path", r.URL.Path,
			"status", writer.status,
			"code", payload.Code,
			"message", payload.Message,
			"duration", time.Since(started),
		)
	})
}
