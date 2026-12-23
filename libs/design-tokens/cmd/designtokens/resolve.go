// Resolves token references, aliases and color values.

package main

import (
	"encoding/json"
	"fmt"
	"math"
	"os"
	"path/filepath"
	"regexp"
	"sort"
	"strconv"
	"strings"
)

var curlyRefPattern = regexp.MustCompile(`^\{([^${}.][^{}.]*(?:\.[^${}.][^{}.]*)*)\}$`)

type ResolvedToken struct {
	Path      string
	Type      string
	Value     any
	Reference string
}

type ResolvedDocument struct {
	Tree   map[string]any
	Tokens map[string]*ResolvedToken
}

func ResolveFromFile(resolverPath string, contexts map[string]string, v *Validator) (*ResolvedDocument, error) {
	absResolver, err := filepath.Abs(resolverPath)
	if err != nil {
		return nil, err
	}
	raw, err := os.ReadFile(absResolver)
	if err != nil {
		return nil, err
	}
	resolverDocAny, err := v.ValidateResolverBytes(absResolver, raw)
	if err != nil {
		return nil, err
	}
	resolverDoc, ok := resolverDocAny.(map[string]any)
	if !ok {
		return nil, fmt.Errorf("%s: resolver document must be an object", absResolver)
	}

	if err := validateResolverRuntimeConstraints(resolverDoc); err != nil {
		return nil, fmt.Errorf("%s: %w", absResolver, err)
	}

	baseDir := filepath.Dir(absResolver)
	sets := mapProp(resolverDoc, "sets")
	modifiers := mapProp(resolverDoc, "modifiers")
	order, _ := resolverDoc["resolutionOrder"].([]any)

	merged := make(map[string]any)
	loadedFiles := make(map[string]map[string]any)

	for idx, item := range order {
		itemMap, ok := item.(map[string]any)
		if !ok {
			return nil, fmt.Errorf("resolutionOrder[%d]: expected object", idx)
		}
		sources, err := resolveOrderItemSources(itemMap, sets, modifiers, contexts)
		if err != nil {
			return nil, fmt.Errorf("resolutionOrder[%d]: %w", idx, err)
		}
		for sIdx, src := range sources {
			srcMap, ok := src.(map[string]any)
			if !ok {
				return nil, fmt.Errorf("resolutionOrder[%d].sources[%d]: expected object", idx, sIdx)
			}
			var sourceObj map[string]any
			if refStr, hasRef := srcMap["$ref"].(string); hasRef && len(srcMap) == 1 {
				obj, err := loadReferencedTokenSource(refStr, baseDir, resolverDoc, v, loadedFiles)
				if err != nil {
					return nil, fmt.Errorf("resolutionOrder[%d].sources[%d]: %w", idx, sIdx, err)
				}
				sourceObj = obj
			} else {
				if err := v.ValidateFormatDocument(fmt.Sprintf("resolutionOrder[%d].sources[%d]", idx, sIdx), srcMap); err != nil {
					return nil, err
				}
				sourceObj = cloneMap(srcMap)
			}
			delete(sourceObj, "$schema")
			deepMergeTokens(merged, sourceObj)
		}
	}

	if err := resolveGroupExtends(merged, merged); err != nil {
		return nil, err
	}
	propagateTypes(merged, "")

	rawTokens := make(map[string]map[string]any)
	collectRawTokens(merged, "", rawTokens)

	resolvedTokens := make(map[string]*ResolvedToken, len(rawTokens))
	visiting := make(map[string]bool)
	for _, path := range sortedTokenMapKeys(rawTokens) {
		tok, err := resolveToken(path, merged, rawTokens, resolvedTokens, visiting)
		if err != nil {
			return nil, err
		}
		resolvedTokens[path] = tok
	}

	return &ResolvedDocument{
		Tree:   merged,
		Tokens: resolvedTokens,
	}, nil
}

func validateResolverRuntimeConstraints(doc map[string]any) error {
	modifiers := mapProp(doc, "modifiers")
	for _, name := range sortedMapKeys(modifiers) {
		mod, ok := modifiers[name].(map[string]any)
		if !ok {
			continue
		}
		contexts := mapProp(mod, "contexts")
		if def, hasDef := mod["default"].(string); hasDef {
			if _, ok := contexts[def]; !ok {
				return fmt.Errorf("modifier %q default %q is not a key in contexts", name, def)
			}
		}
	}

	order, _ := doc["resolutionOrder"].([]any)
	seenNames := make(map[string]bool)
	for _, item := range order {
		itemMap, ok := item.(map[string]any)
		if !ok {
			continue
		}
		if name, hasName := itemMap["name"].(string); hasName {
			if seenNames[name] {
				return fmt.Errorf("duplicate inline name %q in resolutionOrder", name)
			}
			seenNames[name] = true
			if typ, _ := itemMap["type"].(string); typ == "modifier" {
				contexts := mapProp(itemMap, "contexts")
				if def, hasDef := itemMap["default"].(string); hasDef {
					if _, ok := contexts[def]; !ok {
						return fmt.Errorf("inline modifier %q default %q is not a key in contexts", name, def)
					}
				}
			}
		}
	}
	return nil
}

func resolveOrderItemSources(
	item map[string]any,
	sets map[string]any,
	modifiers map[string]any,
	selectedContexts map[string]string,
) ([]any, error) {
	if refStr, hasRef := item["$ref"].(string); hasRef {
		if setName, ok := strings.CutPrefix(refStr, "#/sets/"); ok {
			setObj, ok := sets[setName].(map[string]any)
			if !ok {
				return nil, fmt.Errorf("unknown set reference %q", refStr)
			}
			sources, _ := setObj["sources"].([]any)
			return sources, nil
		}
		if modName, ok := strings.CutPrefix(refStr, "#/modifiers/"); ok {
			modObj, ok := modifiers[modName].(map[string]any)
			if !ok {
				return nil, fmt.Errorf("unknown modifier reference %q", refStr)
			}
			return selectModifierSources(modName, modObj, selectedContexts)
		}
		return nil, fmt.Errorf("unsupported resolutionOrder $ref %q", refStr)
	}

	itemType, _ := item["type"].(string)
	switch itemType {
	case "set":
		sources, _ := item["sources"].([]any)
		return sources, nil
	case "modifier":
		name, _ := item["name"].(string)
		return selectModifierSources(name, item, selectedContexts)
	default:
		return nil, fmt.Errorf("unknown inline resolutionOrder item type %q", itemType)
	}
}

func selectModifierSources(name string, mod map[string]any, selected map[string]string) ([]any, error) {
	contexts := mapProp(mod, "contexts")
	ctxName, hasSelected := selected[name]
	if !hasSelected {
		if def, ok := mod["default"].(string); ok {
			ctxName = def
		}
	}
	if ctxName == "" {
		return nil, fmt.Errorf("modifier %q has no default and no --context was supplied", name)
	}
	sourcesAny, ok := contexts[ctxName]
	if !ok {
		return nil, fmt.Errorf("modifier %q has no context named %q", name, ctxName)
	}
	sources, _ := sourcesAny.([]any)
	return sources, nil
}

func loadReferencedTokenSource(
	ref string,
	baseDir string,
	resolverDoc map[string]any,
	v *Validator,
	cache map[string]map[string]any,
) (map[string]any, error) {
	if strings.HasPrefix(ref, "#/") {
		target, err := resolveJSONPointer(resolverDoc, ref)
		if err != nil {
			return nil, fmt.Errorf("resolve %q: %w", ref, err)
		}
		obj, ok := target.(map[string]any)
		if !ok {
			return nil, fmt.Errorf("%q did not resolve to an object", ref)
		}
		if sources, isSet := obj["sources"].([]any); isSet && len(sources) > 0 {
			out := make(map[string]any)
			for _, s := range sources {
				sm, _ := s.(map[string]any)
				if nestedRef, ok := sm["$ref"].(string); ok {
					loaded, err := loadReferencedTokenSource(nestedRef, baseDir, resolverDoc, v, cache)
					if err != nil {
						return nil, err
					}
					deepMergeTokens(out, loaded)
				} else if sm != nil {
					deepMergeTokens(out, cloneMap(sm))
				}
			}
			return out, nil
		}
		if err := v.ValidateFormatDocument(ref, obj); err != nil {
			return nil, err
		}
		return cloneMap(obj), nil
	}

	targetPath := filepath.Clean(filepath.Join(baseDir, filepath.FromSlash(ref)))
	if cached, ok := cache[targetPath]; ok {
		return cloneMap(cached), nil
	}
	raw, err := os.ReadFile(targetPath)
	if err != nil {
		return nil, err
	}
	docAny, err := v.ValidateFormatBytes(targetPath, raw)
	if err != nil {
		return nil, err
	}
	doc, ok := docAny.(map[string]any)
	if !ok {
		return nil, fmt.Errorf("%s: expected JSON object", targetPath)
	}
	cache[targetPath] = doc
	return cloneMap(doc), nil
}

func isTokenObject(m map[string]any) bool {
	if _, hasValue := m["$value"]; hasValue {
		return true
	}
	if _, hasRef := m["$ref"]; hasRef {
		return true
	}
	return false
}

func deepMergeTokens(dst, src map[string]any) {
	for k, v := range src {
		srcMap, srcIsMap := v.(map[string]any)
		dstMap, dstIsMap := dst[k].(map[string]any)
		if srcIsMap && dstIsMap && !isTokenObject(srcMap) && !isTokenObject(dstMap) {
			deepMergeTokens(dstMap, srcMap)
			continue
		}
		dst[k] = cloneValue(v)
	}
}

func resolveGroupExtends(root, node map[string]any) error {
	return resolveGroupExtendsWithStack(root, node, "", make(map[string]bool))
}

func resolveGroupExtendsWithStack(root, node map[string]any, currentPath string, visiting map[string]bool) error {
	if ext, hasExt := node["$extends"].(string); hasExt {
		if currentPath != "" {
			if visiting[currentPath] {
				return fmt.Errorf("cyclic $extends at %q", currentPath)
			}
			visiting[currentPath] = true
			defer delete(visiting, currentPath)
		}
		var targetAny any
		var err error
		if m := curlyRefPattern.FindStringSubmatch(ext); len(m) == 2 {
			targetAny, err = lookupDotPath(root, m[1])
		} else if strings.HasPrefix(ext, "#/") {
			targetAny, err = resolveJSONPointer(root, ext)
		} else {
			err = fmt.Errorf("unsupported $extends reference %q", ext)
		}
		if err != nil {
			return fmt.Errorf("group %q $extends %q: %w", currentPath, ext, err)
		}
		targetMap, ok := targetAny.(map[string]any)
		if !ok {
			return fmt.Errorf("group %q $extends %q: target is not a group", currentPath, ext)
		}
		if err := resolveGroupExtendsWithStack(root, targetMap, ext, visiting); err != nil {
			return err
		}
		mergedBase := cloneMap(targetMap)
		delete(node, "$extends")
		deepMergeTokens(mergedBase, cloneMap(node))
		for k := range node {
			delete(node, k)
		}
		for k, v := range mergedBase {
			node[k] = v
		}
	}

	for _, k := range sortedMapKeys(node) {
		if strings.HasPrefix(k, "$") {
			continue
		}
		child, ok := node[k].(map[string]any)
		if !ok || isTokenObject(child) {
			continue
		}
		nextPath := k
		if currentPath != "" {
			nextPath = currentPath + "." + k
		}
		if err := resolveGroupExtendsWithStack(root, child, nextPath, visiting); err != nil {
			return err
		}
	}
	return nil
}

func propagateTypes(node map[string]any, inheritedType string) {
	groupType := inheritedType
	if ownType, ok := node["$type"].(string); ok && ownType != "" {
		groupType = ownType
	}
	for _, k := range sortedMapKeys(node) {
		if strings.HasPrefix(k, "$") && k != "$root" {
			continue
		}
		child, ok := node[k].(map[string]any)
		if !ok {
			continue
		}
		if isTokenObject(child) {
			if _, hasOwn := child["$type"]; !hasOwn && groupType != "" {
				child["$type"] = groupType
			}
			continue
		}
		propagateTypes(child, groupType)
	}
}

func collectRawTokens(node map[string]any, prefix string, out map[string]map[string]any) {
	for _, k := range sortedMapKeys(node) {
		if strings.HasPrefix(k, "$") && k != "$root" {
			continue
		}
		child, ok := node[k].(map[string]any)
		if !ok {
			continue
		}
		path := k
		if prefix != "" {
			path = prefix + "." + k
		}
		if isTokenObject(child) {
			out[path] = child
		} else {
			collectRawTokens(child, path, out)
		}
	}
}

func resolveToken(
	path string,
	root map[string]any,
	raw map[string]map[string]any,
	resolved map[string]*ResolvedToken,
	visiting map[string]bool,
) (*ResolvedToken, error) {
	if cached, ok := resolved[path]; ok {
		return cached, nil
	}
	if visiting[path] {
		return nil, fmt.Errorf("cyclic token reference involving %q", path)
	}
	tokObj, ok := raw[path]
	if !ok {
		return nil, fmt.Errorf("unknown token %q", path)
	}
	visiting[path] = true
	defer delete(visiting, path)

	tokType, _ := tokObj["$type"].(string)

	if refStr, hasRef := tokObj["$ref"].(string); hasRef {
		targetAny, err := resolveJSONPointer(root, refStr)
		if err != nil {
			return nil, fmt.Errorf("token %q $ref %q: %w", path, refStr, err)
		}
		targetDot := pointerToDotPath(refStr)
		if targetDot != "" {
			if _, exists := raw[targetDot]; exists {
				targetResolved, err := resolveToken(targetDot, root, raw, resolved, visiting)
				if err != nil {
					return nil, err
				}
				if tokType == "" {
					tokType = targetResolved.Type
				}
				res := &ResolvedToken{
					Path:      path,
					Type:      tokType,
					Value:     cloneValue(targetResolved.Value),
					Reference: targetDot,
				}
				resolved[path] = res
				return res, nil
			}
		}
		resolvedVal, inferredType, err := resolveValue(targetAny, root, raw, resolved, visiting)
		if err != nil {
			return nil, fmt.Errorf("token %q $ref %q: %w", path, refStr, err)
		}
		if tokType == "" {
			tokType = inferredType
		}
		res := &ResolvedToken{Path: path, Type: tokType, Value: resolvedVal}
		resolved[path] = res
		return res, nil
	}

	rawVal, hasVal := tokObj["$value"]
	if !hasVal {
		return nil, fmt.Errorf("token %q has neither $value nor $ref", path)
	}
	resolvedVal, inferredType, err := resolveValue(rawVal, root, raw, resolved, visiting)
	if err != nil {
		return nil, fmt.Errorf("token %q: %w", path, err)
	}
	if tokType == "" {
		tokType = inferredType
	}
	if tokType == "" {
		return nil, fmt.Errorf("token %q has no resolved $type", path)
	}
	res := &ResolvedToken{
		Path:  path,
		Type:  tokType,
		Value: resolvedVal,
	}
	if ref, ok := rawVal.(string); ok {
		if match := curlyRefPattern.FindStringSubmatch(ref); match != nil {
			res.Reference = match[1]
		}
	}
	resolved[path] = res
	return res, nil
}

func resolveValue(
	val any,
	root map[string]any,
	raw map[string]map[string]any,
	resolved map[string]*ResolvedToken,
	visiting map[string]bool,
) (any, string, error) {
	switch typed := val.(type) {
	case string:
		if m := curlyRefPattern.FindStringSubmatch(typed); len(m) == 2 {
			target, err := resolveToken(m[1], root, raw, resolved, visiting)
			if err != nil {
				return nil, "", err
			}
			return cloneValue(target.Value), target.Type, nil
		}
		return typed, "", nil
	case map[string]any:
		if refStr, hasRef := typed["$ref"].(string); hasRef && len(typed) == 1 {
			targetAny, err := resolveJSONPointer(root, refStr)
			if err != nil {
				return nil, "", err
			}
			return resolveValue(targetAny, root, raw, resolved, visiting)
		}
		out := make(map[string]any, len(typed))
		for _, k := range sortedMapKeys(typed) {
			subVal, _, err := resolveValue(typed[k], root, raw, resolved, visiting)
			if err != nil {
				return nil, "", fmt.Errorf("property %q: %w", k, err)
			}
			out[k] = subVal
		}
		return out, "", nil
	case []any:
		out := make([]any, len(typed))
		for i, item := range typed {
			subVal, _, err := resolveValue(item, root, raw, resolved, visiting)
			if err != nil {
				return nil, "", fmt.Errorf("index %d: %w", i, err)
			}
			out[i] = subVal
		}
		return out, "", nil
	default:
		return typed, "", nil
	}
}

func resolveJSONPointer(doc any, pointer string) (any, error) {
	if pointer == "#" {
		return doc, nil
	}
	if !strings.HasPrefix(pointer, "#/") {
		return nil, fmt.Errorf("invalid JSON pointer %q", pointer)
	}
	parts := strings.Split(pointer[2:], "/")
	current := doc
	for _, rawPart := range parts {
		part := strings.ReplaceAll(strings.ReplaceAll(rawPart, "~1", "/"), "~0", "~")
		switch container := current.(type) {
		case map[string]any:
			next, ok := container[part]
			if !ok {
				return nil, fmt.Errorf("pointer segment %q not found in %q", part, pointer)
			}
			current = next
		case []any:
			idx, err := strconv.Atoi(part)
			if err != nil || idx < 0 || idx >= len(container) {
				return nil, fmt.Errorf("array index %q out of bounds in %q", part, pointer)
			}
			current = container[idx]
		default:
			return nil, fmt.Errorf("cannot traverse scalar at %q in %q", part, pointer)
		}
	}
	return current, nil
}

func pointerToDotPath(pointer string) string {
	if !strings.HasPrefix(pointer, "#/") {
		return ""
	}
	parts := strings.Split(pointer[2:], "/")
	for i, part := range parts {
		parts[i] = strings.ReplaceAll(strings.ReplaceAll(part, "~1", "/"), "~0", "~")
		if strings.HasPrefix(parts[i], "$") {
			return ""
		}
	}
	return strings.Join(parts, ".")
}

func lookupDotPath(doc map[string]any, dotPath string) (any, error) {
	parts := strings.Split(dotPath, ".")
	var current any = doc
	for _, part := range parts {
		m, ok := current.(map[string]any)
		if !ok {
			return nil, fmt.Errorf("segment %q parent is not an object", part)
		}
		next, ok := m[part]
		if !ok {
			return nil, fmt.Errorf("path %q not found", dotPath)
		}
		current = next
	}
	return current, nil
}

func mapProp(m map[string]any, key string) map[string]any {
	if val, ok := m[key].(map[string]any); ok {
		return val
	}
	return nil
}

func cloneMap(src map[string]any) map[string]any {
	if src == nil {
		return nil
	}
	out := make(map[string]any, len(src))
	for k, v := range src {
		out[k] = cloneValue(v)
	}
	return out
}

func cloneValue(v any) any {
	switch typed := v.(type) {
	case map[string]any:
		return cloneMap(typed)
	case []any:
		out := make([]any, len(typed))
		for i, item := range typed {
			out[i] = cloneValue(item)
		}
		return out
	default:
		return typed
	}
}

func sortedMapKeys[T any](m map[string]T) []string {
	keys := make([]string, 0, len(m))
	for k := range m {
		keys = append(keys, k)
	}
	sort.Strings(keys)
	return keys
}

func sortedTokenMapKeys(m map[string]map[string]any) []string {
	keys := make([]string, 0, len(m))
	for k := range m {
		keys = append(keys, k)
	}
	sort.Strings(keys)
	return keys
}

type ColorValue struct {
	Hex      string // #rrggbb
	Alpha    int    // 0..255
	HasAlpha bool   // true if alpha < 255
	ArgbHex  string // #aarrggbb when HasAlpha, else #rrggbb
	R, G, B  int
}

func extractColor(v any) (ColorValue, error) {
	m, ok := v.(map[string]any)
	if !ok {
		return ColorValue{}, fmt.Errorf("expected color object, got %T", v)
	}
	alphaFloat := 1.0
	if aRaw, hasAlpha := m["alpha"]; hasAlpha {
		f, err := asFloat(aRaw)
		if err != nil {
			return ColorValue{}, fmt.Errorf("color alpha: %w", err)
		}
		alphaFloat = f
	}
	alphaByte := int(math.Round(alphaFloat * 255.0))
	if alphaByte < 0 {
		alphaByte = 0
	} else if alphaByte > 255 {
		alphaByte = 255
	}

	var r, g, b int
	var hex string
	if h, ok := m["hex"].(string); ok && len(h) == 7 && h[0] == '#' {
		hex = strings.ToLower(h)
		rv, err1 := strconv.ParseInt(hex[1:3], 16, 32)
		gv, err2 := strconv.ParseInt(hex[3:5], 16, 32)
		bv, err3 := strconv.ParseInt(hex[5:7], 16, 32)
		if err1 != nil || err2 != nil || err3 != nil {
			return ColorValue{}, fmt.Errorf("invalid hex color %q", hex)
		}
		r, g, b = int(rv), int(gv), int(bv)
	} else if comps, ok := m["components"].([]any); ok && len(comps) == 3 {
		rf, err1 := asFloat(comps[0])
		gf, err2 := asFloat(comps[1])
		bf, err3 := asFloat(comps[2])
		if err1 != nil || err2 != nil || err3 != nil {
			return ColorValue{}, fmt.Errorf("invalid color components")
		}
		r = clampByte(math.Round(rf * 255.0))
		g = clampByte(math.Round(gf * 255.0))
		b = clampByte(math.Round(bf * 255.0))
		hex = fmt.Sprintf("#%02x%02x%02x", r, g, b)
	} else {
		return ColorValue{}, fmt.Errorf("color missing hex and valid srgb components")
	}

	hasAlpha := alphaByte < 255
	argb := hex
	if hasAlpha {
		argb = fmt.Sprintf("#%02x%s", alphaByte, hex[1:])
	}
	return ColorValue{
		Hex:      hex,
		Alpha:    alphaByte,
		HasAlpha: hasAlpha,
		ArgbHex:  argb,
		R:        r,
		G:        g,
		B:        b,
	}, nil
}

type NumberValue struct {
	Raw     string
	IsFloat bool
	Float   float64
	Int     int64
}

func extractNumber(v any) (NumberValue, error) {
	switch typed := v.(type) {
	case json.Number:
		raw := typed.String()
		isFloat := strings.ContainsAny(raw, ".eE")
		f, err := typed.Float64()
		if err != nil {
			return NumberValue{}, err
		}
		if !isFloat {
			if iv, err := typed.Int64(); err == nil {
				return NumberValue{Raw: raw, IsFloat: false, Float: f, Int: iv}, nil
			}
		}
		return NumberValue{Raw: raw, IsFloat: true, Float: f}, nil
	case float64:
		raw := strconv.FormatFloat(typed, 'g', -1, 64)
		return NumberValue{Raw: raw, IsFloat: true, Float: typed}, nil
	case int64:
		return NumberValue{Raw: strconv.FormatInt(typed, 10), IsFloat: false, Float: float64(typed), Int: typed}, nil
	case int:
		return NumberValue{Raw: strconv.Itoa(typed), IsFloat: false, Float: float64(typed), Int: int64(typed)}, nil
	default:
		return NumberValue{}, fmt.Errorf("expected number, got %T", v)
	}
}

func extractDimension(v any) (NumberValue, string, error) {
	m, ok := v.(map[string]any)
	if !ok {
		return NumberValue{}, "", fmt.Errorf("expected dimension object, got %T", v)
	}
	num, err := extractNumber(m["value"])
	if err != nil {
		return NumberValue{}, "", err
	}
	unit, _ := m["unit"].(string)
	return num, unit, nil
}

func asFloat(v any) (float64, error) {
	num, err := extractNumber(v)
	if err != nil {
		return 0, err
	}
	return num.Float, nil
}

func clampByte(v float64) int {
	iv := int(v)
	if iv < 0 {
		return 0
	}
	if iv > 255 {
		return 255
	}
	return iv
}
