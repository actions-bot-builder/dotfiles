// gen-userscript-api generates watchlistd bindings for the Violentmonkey JSON transport.
package main

import (
	"bytes"
	"context"
	"errors"
	"flag"
	"fmt"
	"os"
	"path/filepath"

	"github.com/getkin/kin-openapi/openapi3"
)

func main() {
	spec := flag.String("spec", "openapi.yaml", "watchlistd OpenAPI specification")
	out := flag.String("out", "", "userscript library to write")
	flag.Parse()
	if *out == "" {
		flag.Usage()
		os.Exit(2)
	}
	if err := run(*spec, *out); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}

func run(specPath, outputPath string) error {
	source, err := os.ReadFile(specPath)
	if err != nil {
		return err
	}
	doc, err := openapi3.NewLoader().LoadFromData(source)
	if err != nil {
		return fmt.Errorf("load %s: %w", specPath, err)
	}
	if err := doc.Validate(context.Background()); err != nil {
		return fmt.Errorf("validate %s: %w", specPath, err)
	}
	code, err := renderClient(doc, source)
	if err != nil {
		return err
	}
	return writeIfChanged(outputPath, code)
}

func writeIfChanged(path string, data []byte) error {
	current, err := os.ReadFile(path)
	if err == nil && bytes.Equal(current, data) {
		return nil
	}
	if err != nil && !errors.Is(err, os.ErrNotExist) {
		return err
	}
	file, err := os.CreateTemp(filepath.Dir(path), ".watchlist-api-*.tmp")
	if err != nil {
		return err
	}
	defer func() { _ = os.Remove(file.Name()) }()
	_, writeErr := file.Write(data)
	modeErr := file.Chmod(0o644)
	if err := errors.Join(writeErr, modeErr, file.Close()); err != nil {
		return err
	}
	return os.Rename(file.Name(), path)
}
