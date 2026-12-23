// Reflective JSON field names behind the unknown-field guards.

package watchlist

import (
	"encoding/json/jsontext"
	"encoding/json/v2"
	"reflect"
	"strings"
)

// Persisted document models in this package are flat. Deriving their owned
// members from json tags keeps additive-field preservation aligned with the
// structs that encode and decode those documents.
type jsonStructFields map[string]string

func jsonStructFieldsFor(value any) jsonStructFields {
	valueType := reflect.TypeOf(value)
	if valueType == nil || valueType.Kind() != reflect.Struct {
		panic("jsonStructFieldsFor requires a struct value")
	}
	fields := make(jsonStructFields, valueType.NumField())
	for index := 0; index < valueType.NumField(); index++ {
		field := valueType.Field(index)
		if field.PkgPath != "" {
			continue
		}
		if field.Anonymous {
			panic("jsonStructFieldsFor does not support embedded fields")
		}
		name, options, _ := strings.Cut(field.Tag.Get("json"), ",")
		if strings.Contains(options, "inline") {
			panic("jsonStructFieldsFor does not support inline fields")
		}
		if name == "-" {
			continue
		}
		if name == "" {
			name = field.Name
		}
		fields[field.Name] = name
	}
	return fields
}

func (fields jsonStructFields) key(field string) string {
	name, ok := fields[field]
	if !ok {
		panic("json field model does not contain " + field)
	}
	return name
}

func (fields jsonStructFields) names() map[string]struct{} {
	names := make(map[string]struct{}, len(fields))
	for _, name := range fields {
		names[name] = struct{}{}
	}
	return names
}

func jsonFieldNames(value any) map[string]struct{} {
	return jsonStructFieldsFor(value).names()
}

// overlayTypedRecord lays the members of typed over the record that was on
// disk. Known fields are replaced, and a known field the typed value omits is
// removed so a clear still takes effect; anything another build wrote is kept
// exactly as found, because every persisted sidecar is additive-only.
func overlayTypedRecord(typed any, previous map[string]jsontext.Value, known map[string]struct{}) (jsontext.Value, error) {
	record := make(map[string]jsontext.Value, len(previous)+len(known))
	for key, value := range previous {
		record[key] = value
	}
	encoded, err := json.Marshal(typed)
	if err != nil {
		return nil, err
	}
	var fields map[string]jsontext.Value
	if err := json.Unmarshal(encoded, &fields); err != nil {
		return nil, err
	}
	for key := range known {
		if _, kept := fields[key]; !kept {
			delete(record, key)
		}
	}
	for key, value := range fields {
		record[key] = value
	}
	encoded, err = json.Marshal(record, json.Deterministic(true))
	if err != nil {
		return nil, err
	}
	return jsontext.Value(encoded), nil
}
