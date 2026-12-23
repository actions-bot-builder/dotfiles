// Validates design tokens and component contracts.

package main

import (
	"bytes"
	"fmt"
	"math"
	"os"
	"path/filepath"
	"regexp"
	"sort"
	"strings"

	"github.com/santhosh-tekuri/jsonschema/v6"
	"gopkg.in/yaml.v3"
)

const (
	formatSchemaID   = "https://www.designtokens.org/schemas/2025.10/format.json"
	resolverSchemaID = "https://www.designtokens.org/schemas/2025.10/resolver.json"
	contractSchemaID = "https://github.com/actions-bot-builder/dotfiles/schemas/component-contract.schema.json"
	zedThemeSchemaID = "https://zed.dev/schema/themes/v0.2.0.json"
)

var contractTokenPattern = regexp.MustCompile(`^(primitive|semantic|component)(\.[a-z0-9-]+)+$`)

type Validator struct {
	formatSchema   *jsonschema.Schema
	resolverSchema *jsonschema.Schema
	contractSchema *jsonschema.Schema
	zedThemeSchema *jsonschema.Schema
}

func NewValidator(schemasDir string) (*Validator, error) {
	formatPath := filepath.Join(schemasDir, "design-tokens-format.schema.json")
	resolverPath := filepath.Join(schemasDir, "design-tokens-resolver.schema.json")
	contractPath := filepath.Join(schemasDir, "component-contract.schema.json")
	zedThemePath := filepath.Join(schemasDir, "zed-theme-v0.2.0.schema.json")

	formatSchema, err := compileSchemaFile(formatPath, formatSchemaID)
	if err != nil {
		return nil, fmt.Errorf("compile format schema %s: %w", formatPath, err)
	}
	resolverSchema, err := compileSchemaFile(resolverPath, resolverSchemaID)
	if err != nil {
		return nil, fmt.Errorf("compile resolver schema %s: %w", resolverPath, err)
	}
	contractSchema, err := compileSchemaFile(contractPath, contractSchemaID)
	if err != nil {
		return nil, fmt.Errorf("compile contract schema %s: %w", contractPath, err)
	}
	zedThemeSchema, err := compileZedThemeSchema(zedThemePath, zedThemeSchemaID)
	if err != nil {
		return nil, fmt.Errorf("compile zed theme schema %s: %w", zedThemePath, err)
	}

	return &Validator{
		formatSchema:   formatSchema,
		resolverSchema: resolverSchema,
		contractSchema: contractSchema,
		zedThemeSchema: zedThemeSchema,
	}, nil
}

func compileSchemaFile(path string, schemaID string) (*jsonschema.Schema, error) {
	data, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	doc, err := jsonschema.UnmarshalJSON(bytes.NewReader(data))
	if err != nil {
		return nil, err
	}
	return compileSchemaDocument(doc, schemaID)
}

func compileZedThemeSchema(path string, schemaID string) (*jsonschema.Schema, error) {
	data, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	doc, err := jsonschema.UnmarshalJSON(bytes.NewReader(data))
	if err != nil {
		return nil, err
	}

	// Zed supports this theme color, but its published v0.2.0 schema snapshot
	// does not list it. Extend only the compiled copy so the vendored schema
	// remains an unmodified upstream file.
	root, ok := doc.(map[string]any)
	if !ok {
		return nil, fmt.Errorf("Zed theme schema must be a JSON object")
	}
	definitions, ok := root["definitions"].(map[string]any)
	if !ok {
		return nil, fmt.Errorf("Zed theme schema has no definitions object")
	}
	themeStyle, ok := definitions["ThemeStyleContent"].(map[string]any)
	if !ok {
		return nil, fmt.Errorf("Zed theme schema has no ThemeStyleContent definition")
	}
	properties, ok := themeStyle["properties"].(map[string]any)
	if !ok {
		return nil, fmt.Errorf("Zed theme schema has no ThemeStyleContent properties object")
	}
	properties["element.selection_background"] = map[string]any{
		"$ref": "#/definitions/NullableColor",
	}

	return compileSchemaDocument(doc, schemaID)
}

func compileSchemaDocument(doc any, schemaID string) (*jsonschema.Schema, error) {
	compiler := jsonschema.NewCompiler()
	compiler.AssertFormat()
	compiler.RegisterFormat(&jsonschema.Format{
		Name:     "json-pointer-uri-fragment",
		Validate: validateJSONPointerURIFragment,
	})
	if err := compiler.AddResource(schemaID, doc); err != nil {
		return nil, err
	}
	return compiler.Compile(schemaID)
}

func validateJSONPointerURIFragment(v any) error {
	s, ok := v.(string)
	if !ok {
		return nil
	}
	if s != "#" && !strings.HasPrefix(s, "#/") {
		return fmt.Errorf("json-pointer-uri-fragment %q must start with '#/'", s)
	}
	if len(s) > 2 {
		rest := s[2:]
		for i := 0; i < len(rest); i++ {
			if rest[i] == '~' {
				if i+1 >= len(rest) || (rest[i+1] != '0' && rest[i+1] != '1') {
					return fmt.Errorf("invalid RFC 6901 escape in %q at offset %d", s, i+2)
				}
				i++
			}
		}
	}
	return nil
}

func (v *Validator) ValidateResolverBytes(path string, data []byte) (any, error) {
	inst, err := jsonschema.UnmarshalJSON(bytes.NewReader(data))
	if err != nil {
		return nil, fmt.Errorf("%s: invalid JSON: %w", path, err)
	}
	if err := v.resolverSchema.Validate(inst); err != nil {
		return nil, fmt.Errorf("%s: schema validation failed:\n%w", path, err)
	}
	return inst, nil
}

func (v *Validator) ValidateFormatBytes(path string, data []byte) (any, error) {
	inst, err := jsonschema.UnmarshalJSON(bytes.NewReader(data))
	if err != nil {
		return nil, fmt.Errorf("%s: invalid JSON: %w", path, err)
	}
	if err := v.formatSchema.Validate(inst); err != nil {
		return nil, fmt.Errorf("%s: schema validation failed:\n%w", path, err)
	}
	return inst, nil
}

func (v *Validator) ValidateFormatDocument(label string, doc any) error {
	if err := v.formatSchema.Validate(doc); err != nil {
		return fmt.Errorf("%s: schema validation failed:\n%w", label, err)
	}
	return nil
}

func (v *Validator) ValidateZedThemeBytes(path string, data []byte) error {
	inst, err := jsonschema.UnmarshalJSON(bytes.NewReader(data))
	if err != nil {
		return fmt.Errorf("%s: invalid JSON: %w", path, err)
	}
	if err := v.zedThemeSchema.Validate(inst); err != nil {
		return fmt.Errorf("%s: zed theme schema validation failed:\n%w", path, err)
	}
	return nil
}

// ValidateAllTokenFiles schema-validates every *.tokens.json under tokensDir,
// not only the files a resolver happens to reference. A token file that is
// forgotten in the resolution order still has to be well-formed, and a colour
// whose hex disagrees with its sRGB components is rejected before a generator
// silently writes one of the two values.
func (v *Validator) ValidateAllTokenFiles(tokensDir string) error {
	return filepath.WalkDir(tokensDir, func(path string, d os.DirEntry, err error) error {
		if err != nil {
			return err
		}
		if d.IsDir() || !strings.HasSuffix(d.Name(), ".tokens.json") {
			return nil
		}
		raw, err := os.ReadFile(path)
		if err != nil {
			return err
		}
		doc, err := v.ValidateFormatBytes(path, raw)
		if err != nil {
			return err
		}
		return validateColorConsistency(path, doc)
	})
}

// validateColorConsistency checks the one invariant the DTCG schema cannot
// express: when a colour carries both `hex` and `components`, the two describe
// the same colour.
func validateColorConsistency(path string, node any) error {
	switch typed := node.(type) {
	case map[string]any:
		if comps, ok := typed["components"].([]any); ok && len(comps) == 3 {
			if hexStr, ok := typed["hex"].(string); ok && len(hexStr) == 7 && hexStr[0] == '#' {
				rf, err1 := asFloat(comps[0])
				gf, err2 := asFloat(comps[1])
				bf, err3 := asFloat(comps[2])
				if err1 == nil && err2 == nil && err3 == nil {
					expected := fmt.Sprintf("#%02x%02x%02x",
						clampByte(math.Round(rf*255.0)),
						clampByte(math.Round(gf*255.0)),
						clampByte(math.Round(bf*255.0)))
					if !strings.EqualFold(hexStr, expected) {
						return fmt.Errorf("%s: color hex %s disagrees with srgb components %v (expected %s)",
							path, hexStr, comps, expected)
					}
				}
			}
		}
		for _, key := range sortedMapKeys(typed) {
			if err := validateColorConsistency(path, typed[key]); err != nil {
				return err
			}
		}
	case []any:
		for _, item := range typed {
			if err := validateColorConsistency(path, item); err != nil {
				return err
			}
		}
	}
	return nil
}

type meterFace struct {
	SlideFraction     float64 `yaml:"slide-fraction"`
	LighteningPercent int     `yaml:"lightening-percent"`
}

type componentContract struct {
	Variants, States, Controls, Severities []string
	MeterFace                              *meterFace `yaml:"meter-face"`
	Name                                   string     `yaml:"component"`
	Colors, Geometry, Motion, Rendering    map[string]string
	PressedShading                         *struct {
		Operation string
		Percent   int
	} `yaml:"pressed-shading"`
}

func (v *Validator) ValidateContracts(dir string, resolved *ResolvedDocument) error {
	_, err := v.loadContracts(dir, resolved)
	return err
}

func (v *Validator) loadContracts(contractsDir string, resolved *ResolvedDocument) (map[string]componentContract, error) {
	entries, err := os.ReadDir(contractsDir)
	if err != nil {
		return nil, err
	}
	var names []string
	for _, entry := range entries {
		if entry.IsDir() {
			continue
		}
		ext := strings.ToLower(filepath.Ext(entry.Name()))
		if ext == ".yaml" || ext == ".yml" {
			names = append(names, entry.Name())
		}
	}
	sort.Strings(names)
	contracts := make(map[string]componentContract, len(names))

	for _, name := range names {
		path := filepath.Join(contractsDir, name)
		raw, err := os.ReadFile(path)
		if err != nil {
			return nil, err
		}
		var doc any
		if err := yaml.Unmarshal(raw, &doc); err != nil {
			return nil, fmt.Errorf("%s: invalid YAML: %w", path, err)
		}
		if err := v.contractSchema.Validate(doc); err != nil {
			return nil, fmt.Errorf("%s: contract schema validation failed:\n%w", path, err)
		}
		if err := checkContractReferences(path, doc, resolved); err != nil {
			return nil, err
		}
		var contract componentContract
		if err := yaml.Unmarshal(raw, &contract); err != nil {
			return nil, fmt.Errorf("%s: %w", path, err)
		}
		key := strings.TrimSuffix(name, filepath.Ext(name))
		if _, exists := contracts[key]; exists {
			return nil, fmt.Errorf("%s: duplicate contract name", path)
		}
		contracts[key] = contract
	}
	return contracts, nil
}

func checkContractReferences(path string, node any, resolved *ResolvedDocument) error {
	switch typed := node.(type) {
	case map[string]any:
		for _, key := range sortedMapKeys(typed) {
			if err := checkContractReferences(path, typed[key], resolved); err != nil {
				return err
			}
		}
	case []any:
		for _, item := range typed {
			if err := checkContractReferences(path, item, resolved); err != nil {
				return err
			}
		}
	case string:
		if contractTokenPattern.MatchString(typed) {
			if _, ok := resolved.Tokens[typed]; !ok {
				return fmt.Errorf("%s: references unknown design token %q", path, typed)
			}
		}
	}
	return nil
}
