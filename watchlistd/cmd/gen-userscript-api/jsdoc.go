// Renders JSDoc typedefs from OpenAPI schemas.

package main

import (
	"bytes"
	"encoding/json/v2"
	"fmt"
	"maps"
	"slices"
	"strconv"
	"strings"

	"github.com/getkin/kin-openapi/openapi3"
)

func writeTypedef(out *bytes.Buffer, name string, ref *openapi3.SchemaRef) {
	if ref == nil || ref.Value == nil {
		fmt.Fprintf(out, "  /** @typedef {unknown} %s */\n\n", name)
		return
	}
	schema := ref.Value
	if ref.Ref != "" || len(schema.Properties) == 0 {
		fmt.Fprintf(out, "  /** @typedef {%s} %s */\n\n", schemaType(ref), name)
		return
	}
	fmt.Fprintln(out, "  /**")
	fmt.Fprintln(out, "   * @typedef {{")
	for _, field := range slices.Sorted(maps.Keys(schema.Properties)) {
		fmt.Fprintf(out, "   *   %s,\n", propertyType(field, schema.Properties[field], slices.Contains(schema.Required, field)))
	}
	fmt.Fprintf(out, "   * }%s} %s\n", additionalType(schema), name)
	fmt.Fprintln(out, "   */")
	fmt.Fprintln(out)
}

func propertyType(name string, ref *openapi3.SchemaRef, required bool) string {
	field := strconv.Quote(name)
	if !required {
		field += "?"
	}
	return field + ": " + schemaType(ref)
}

func schemaType(ref *openapi3.SchemaRef) string {
	if ref == nil || ref.Value == nil {
		return "unknown"
	}
	if name, ok := strings.CutPrefix(ref.Ref, "#/components/schemas/"); ok {
		return name
	}
	schema := ref.Value
	typ := "unknown"
	switch {
	case len(schema.Enum) != 0:
		values := make([]string, 0, len(schema.Enum))
		for _, value := range schema.Enum {
			literal, _ := json.Marshal(value)
			values = append(values, strings.ReplaceAll(string(literal), "*/", "*\\u002f"))
		}
		typ = strings.Join(values, " | ")
	case len(schema.AllOf) != 0:
		types := make([]string, 0, len(schema.AllOf))
		for _, entry := range schema.AllOf {
			types = append(types, "("+schemaType(entry)+")")
		}
		typ = strings.Join(types, " & ")
	case schema.Type.Is("array"):
		typ = "Array<" + schemaType(schema.Items) + ">"
	case schema.Type.Is("integer"), schema.Type.Is("number"):
		typ = "number"
	case schema.Type.Is("string"):
		typ = "string"
	case schema.Type.Is("boolean"):
		typ = "boolean"
	case schema.Type.Is("object"):
		var fields []string
		for _, name := range slices.Sorted(maps.Keys(schema.Properties)) {
			fields = append(fields, propertyType(name, schema.Properties[name], slices.Contains(schema.Required, name)))
		}
		if len(fields) == 0 {
			typ = "Record<string, " + schemaType(schema.AdditionalProperties.Schema) + ">"
		} else {
			typ = "{" + strings.Join(fields, ", ") + "}" + additionalType(schema)
		}
	}
	if schema.Nullable {
		typ += " | null"
	}
	return typ
}

func additionalType(schema *openapi3.Schema) string {
	if schema == nil {
		return ""
	}
	additional := schema.AdditionalProperties
	if additional.Schema != nil || (additional.Has != nil && *additional.Has) {
		return " & Record<string, " + schemaType(additional.Schema) + ">"
	}
	return ""
}
