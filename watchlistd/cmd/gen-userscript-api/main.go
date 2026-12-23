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
	out := flag.String("out", "", "userscript watchlist API library to write")
	apiClientOut := flag.String("api-client-out", "", "userscript JSON transport library to write")
	cppOut := flag.String("cpp-out", "", "C++ request client header to write")
	flag.Parse()
	outputs := outputPaths{userscript: *out, apiClient: *apiClientOut, cppClient: *cppOut}
	if outputs.userscript == "" || outputs.apiClient == "" || outputs.cppClient == "" {
		flag.Usage()
		os.Exit(2)
	}
	if err := generate(*spec, outputs); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}

type outputPaths struct {
	userscript string
	apiClient  string
	cppClient  string
}

func generate(specPath string, outputs outputPaths) error {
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
	client, err := renderClient(doc, source)
	if err != nil {
		return err
	}
	cppClient, err := renderCppClient(doc, source)
	if err != nil {
		return err
	}
	for _, output := range []struct {
		path string
		data []byte
	}{
		{outputs.apiClient, renderApiClient(source)},
		{outputs.userscript, client},
		{outputs.cppClient, cppClient},
	} {
		if err := writeIfChanged(output.path, output.data); err != nil {
			return err
		}
	}
	return nil
}

func run(specPath, outputPath string) error {
	dir := filepath.Dir(outputPath)
	return generate(specPath, outputPaths{
		userscript: outputPath,
		apiClient:  filepath.Join(dir, "api-client.js"),
		cppClient:  filepath.Join(dir, "watchlistapiclient.h"),
	})
}

func writeIfChanged(path string, data []byte) error {
	current, err := os.ReadFile(path)
	if err == nil && bytes.Equal(current, data) {
		return nil
	}
	if err != nil && !errors.Is(err, os.ErrNotExist) {
		return err
	}
	file, err := os.CreateTemp(filepath.Dir(path), ".watchlist-codegen-*.tmp")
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
