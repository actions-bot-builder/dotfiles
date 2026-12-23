// Builds the combined design-token bundle outputs.

package main

import (
	"encoding/json"
	"fmt"
	"sort"
	"strings"
)

// RenderBundle writes every resolved token into one nested JSON document.
// It exists for design tools: a Figma tokens plugin (or any other importer)
// takes a single file instead of the resolver plus twenty token files.
//
// The shape is the widely supported Tokens Studio form: groups nest by the
// token's dot path, and each leaf is {"value": ..., "type": ...}. Colours are
// plain hex strings, dimensions keep their unit ("24px"), and numbers stay
// numbers, so an importer does not have to understand DTCG colour objects.
// A token that shares a path with a group cannot nest; it is placed under
// "$flat" with its full path instead of being dropped.
func RenderBundle(resolved *ResolvedDocument) (string, error) {
	root := make(map[string]any)
	for _, path := range sortedResolvedPaths(resolved) {
		token := resolved.Tokens[path]
		value, err := bundleValue(token)
		if err != nil {
			return "", fmt.Errorf("bundle token %q: %w", path, err)
		}
		insertBundleToken(root, path, map[string]any{
			"value": value,
			"type":  token.Type,
		})
	}

	data, err := json.MarshalIndent(root, "", "  ")
	if err != nil {
		return "", err
	}
	return string(data) + "\n", nil
}

func sortedResolvedPaths(resolved *ResolvedDocument) []string {
	paths := make([]string, 0, len(resolved.Tokens))
	for path := range resolved.Tokens {
		paths = append(paths, path)
	}
	sort.Strings(paths)
	return paths
}

func bundleValue(token *ResolvedToken) (any, error) {
	switch token.Type {
	case "color":
		color, err := extractColor(token.Value)
		if err != nil {
			return nil, err
		}
		if color.HasAlpha {
			return fmt.Sprintf("#%02x%02x%02x%02x", color.R, color.G, color.B, color.Alpha), nil
		}
		return color.Hex, nil
	case "dimension":
		number, unit, err := extractDimension(token.Value)
		if err != nil {
			return nil, err
		}
		if unit == "" {
			return number.Raw, nil
		}
		return number.Raw + unit, nil
	case "number":
		number, err := extractNumber(token.Value)
		if err != nil {
			return nil, err
		}
		if number.IsFloat {
			return number.Float, nil
		}
		return number.Int, nil
	case "fontWeight":
		if number, err := extractNumber(token.Value); err == nil {
			if number.IsFloat {
				return number.Float, nil
			}
			return number.Int, nil
		}
		return token.Value, nil
	default:
		return token.Value, nil
	}
}

func insertBundleToken(root map[string]any, path string, leaf map[string]any) {
	parts := strings.Split(path, ".")
	node := root
	for i, part := range parts {
		last := i == len(parts)-1
		child, hasChild := node[part].(map[string]any)
		if last {
			if hasChild {
				// A group already owns this name; keep both rather than
				// overwriting either one.
				addFlatBundleToken(root, path, leaf)
				return
			}
			node[part] = leaf
			return
		}
		if !hasChild {
			child = make(map[string]any)
			node[part] = child
		} else if value, isLeaf := child["value"]; isLeaf {
			// A token already owns this name and needs children below it.
			addFlatBundleToken(root, strings.Join(parts[:i+1], "."), map[string]any{
				"value": value,
				"type":  child["type"],
			})
			child = make(map[string]any)
			node[part] = child
		}
		node = child
	}
}

func addFlatBundleToken(root map[string]any, path string, leaf map[string]any) {
	flat, ok := root["$flat"].(map[string]any)
	if !ok {
		flat = make(map[string]any)
		root["$flat"] = flat
	}
	flat[path] = leaf
}
