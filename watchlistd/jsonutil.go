// JSON encoding helpers for indented output, scalar event payload members and line-oriented records.

package watchlist

import (
	"encoding/json/jsontext"
	"encoding/json/v2"
	"io"
	"strconv"
)

// marshalIndent reformatting the compact encoding in place: json/v2 has no MarshalIndent.
func marshalIndent(v any, opts ...json.Options) ([]byte, error) {
	data, err := json.Marshal(v, opts...)
	if err != nil {
		return nil, err
	}
	value := jsontext.Value(data)
	if err := value.Indent(jsontext.WithIndent("  ")); err != nil {
		return nil, err
	}
	return value, nil
}

// marshalIndentFour preserves the 4-space indentation of existing
// watch_orders.json files so daemon rewrites do not cause format churn.
func marshalIndentFour(v any, opts ...json.Options) ([]byte, error) {
	data, err := json.Marshal(v, opts...)
	if err != nil {
		return nil, err
	}
	value := jsontext.Value(data)
	if err := value.Indent(jsontext.WithIndent("    ")); err != nil {
		return nil, err
	}
	return value, nil
}

// jsonNumber and jsonBool encode primitive event payload members. Marshaling
// these types cannot fail, so call sites need no unreachable error branch.
func jsonNumber(value uint32) jsontext.Value {
	return jsontext.Value(strconv.FormatUint(uint64(value), 10))
}

func jsonBool(value bool) jsontext.Value {
	if value {
		return jsontext.Value("true")
	}
	return jsontext.Value("false")
}

func writeJSONLine(w io.Writer, v any, opts ...json.Options) error {
	data, err := json.Marshal(v, opts...)
	if err != nil {
		return err
	}
	_, err = w.Write(append(data, '\n'))
	return err
}
