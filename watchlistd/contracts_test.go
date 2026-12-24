package watchlist

import (
	"bytes"
	"encoding/json/v2"
	"os"
	"path/filepath"
	"testing"

	lan "github.com/actions-bot-builder/dotfiles/watchlistd/media/lan"
	"github.com/santhosh-tekuri/jsonschema/v6"
	"github.com/stretchr/testify/require"
)

const contractsDir = "contracts"

func TestMarkedFoldersFixtureSatisfiesTheContract(t *testing.T) {
	read := func(name string) []byte {
		t.Helper()
		data, err := os.ReadFile(filepath.Join(contractsDir, name))
		require.NoError(t, err)
		return data
	}

	schemaDoc, err := jsonschema.UnmarshalJSON(bytes.NewReader(read("marked_folders.schema.json")))
	require.NoError(t, err)
	compiler := jsonschema.NewCompiler()
	require.NoError(t, compiler.AddResource("marked_folders.schema.json", schemaDoc))
	schema, err := compiler.Compile("marked_folders.schema.json")
	require.NoError(t, err)
	fixture, err := jsonschema.UnmarshalJSON(bytes.NewReader(read(lan.MarkedFoldersFilename)))
	require.NoError(t, err)
	require.NoError(t, schema.Validate(fixture))

	var folders []string
	require.NoError(t, json.Unmarshal(read(lan.MarkedFoldersFilename), &folders))
	require.NotEmpty(t, folders)
	for _, folder := range folders {
		require.True(t, filepath.IsAbs(folder), "%s must be absolute", folder)
		require.Equal(t, filepath.Clean(folder), folder, "%s must be clean", folder)
	}
}
