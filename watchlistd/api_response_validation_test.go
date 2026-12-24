package watchlist

import (
	"bytes"
	"io"
	"net/http"
	"testing"

	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/getkin/kin-openapi/openapi3filter"
	"github.com/getkin/kin-openapi/routers"
)

func init() {
	// SSE is a text stream. kin-openapi's built-in text/plain decoder has the
	// right schema representation; registering it here lets the response
	// validator check the documented string response without changing runtime
	// request handling.
	openapi3filter.RegisterBodyDecoder("text/event-stream", openapi3filter.PlainBodyDecoder)
}

type validatingResponseWriter struct {
	http.ResponseWriter
	status int
	body   bytes.Buffer
}

func (writer *validatingResponseWriter) WriteHeader(status int) {
	if writer.status != 0 {
		return
	}
	writer.status = status
	writer.ResponseWriter.WriteHeader(status)
}

func (writer *validatingResponseWriter) Write(body []byte) (int, error) {
	if writer.status == 0 {
		writer.WriteHeader(http.StatusOK)
	}
	_, _ = writer.body.Write(body)
	return writer.ResponseWriter.Write(body)
}

func (writer *validatingResponseWriter) Flush() {
	if writer.status == 0 {
		writer.WriteHeader(http.StatusOK)
	}
	if flusher, ok := writer.ResponseWriter.(http.Flusher); ok {
		flusher.Flush()
	}
}

func (writer *validatingResponseWriter) Unwrap() http.ResponseWriter {
	return writer.ResponseWriter
}

func validateOpenAPIResponses(t *testing.T, next http.Handler) http.Handler {
	t.Helper()
	document, err := watchlistapi.GetSpec()
	if err != nil {
		t.Fatalf("load generated OpenAPI document for response validation: %v", err)
	}
	routes := app.LoadSpecRoutes(document)
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		writer := &validatingResponseWriter{ResponseWriter: w}
		next.ServeHTTP(writer, r)

		// ServeMux leaves Pattern empty for unmatched paths and methods. Those
		// routing failures have no operation response to validate.
		route, ok := routes[r.Pattern]
		if !ok {
			return
		}
		status := writer.status
		if status == 0 {
			status = http.StatusOK
		}
		input := &openapi3filter.RequestValidationInput{
			Request:    r,
			PathParams: app.SpecPathParams(route.Path, r),
			Route: &routers.Route{
				Spec:      document,
				Path:      route.Path,
				Method:    route.Method,
				PathItem:  route.PathItem,
				Operation: route.Operation,
			},
		}
		response := &openapi3filter.ResponseValidationInput{
			RequestValidationInput: input,
			Status:                 status,
			Header:                 writer.Header().Clone(),
			Body:                   io.NopCloser(bytes.NewReader(writer.body.Bytes())),
			Options:                &openapi3filter.Options{IncludeResponseStatus: true, MultiError: true},
		}
		if err := openapi3filter.ValidateResponse(r.Context(), response); err != nil {
			t.Errorf("%s %s returned an invalid OpenAPI response (status %d): %v", r.Method, r.URL.Path, status, err)
		}
	})
}
