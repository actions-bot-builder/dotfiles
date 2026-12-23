package main

import (
	"bytes"
	"os"
	"strings"
	"testing"

	"github.com/getkin/kin-openapi/openapi3"
)

func TestJSDocPreservesWireTypes(t *testing.T) {
	spec, err := os.ReadFile("../../openapi.yaml")
	if err != nil {
		t.Fatal(err)
	}
	doc, err := openapi3.NewLoader().LoadFromData(spec)
	if err != nil {
		t.Fatal(err)
	}
	cases := []struct {
		schema string
		fields []string
	}{
		{"MediaItem", []string{`"id": string`, `"progress"?: number | null`, `"tags"?: Array<string>`}},
		{"SeriesGraphSeries", []string{`"airing"?: (AnimeAiringSchedule) | null`, `"seasons": Array<SeriesGraphSeason>`}},
		{"WatchOrderRecord", []string{`"overrides"?: Record<string, Record<string, string>>`}},
	}
	for _, tc := range cases {
		t.Run(tc.schema, func(t *testing.T) {
			var output bytes.Buffer
			writeTypedef(&output, tc.schema, doc.Components.Schemas[tc.schema])
			for _, field := range tc.fields {
				if !strings.Contains(output.String(), field) {
					t.Errorf("missing %s in %s", field, output.String())
				}
			}
		})
	}
}
