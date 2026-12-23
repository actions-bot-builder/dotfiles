package main

import (
	"bytes"
	"os"
	"strings"
	"testing"

	"github.com/getkin/kin-openapi/openapi3"
)

func TestRenderClientOnlyExposesJSONAndEmptyResponses(t *testing.T) {
	spec, err := os.ReadFile("../../openapi.yaml")
	if err != nil {
		t.Fatal(err)
	}
	doc, err := openapi3.NewLoader().LoadFromData(spec)
	if err != nil {
		t.Fatal(err)
	}
	generated, err := renderClient(doc, spec)
	if err != nil {
		t.Fatal(err)
	}
	if bytes.Contains(generated, []byte("/api/events")) {
		t.Fatal("server-sent events cannot be read by the JSON transport")
	}
	if !bytes.Contains(generated, []byte(`return send("DELETE", "/api/hidden/" + encodeURIComponent(id));`)) {
		t.Fatal("an empty successful response should still expose a callable operation")
	}

	response := doc.Paths.Value("/api/ping").Get.Responses.Status(200).Value
	response.Content = openapi3.Content{"image/png": {}}
	_, err = renderClient(doc, spec)
	if err == nil || !strings.Contains(err.Error(), "GET /api/ping: unsupported response content") {
		t.Fatalf("unsupported payload error = %v", err)
	}
}
