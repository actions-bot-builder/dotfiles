package watchlist

import (
	"slices"
	"testing"

	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

func TestMaintenanceActionsMatchOpenAPI(t *testing.T) {
	spec, err := watchlistapi.GetSpec()
	if err != nil {
		t.Fatal(err)
	}
	path := spec.Paths.Find("/api/maintenance/{action}")
	if path == nil || len(path.Parameters) != 1 {
		t.Fatal("maintenance action parameter is missing from OpenAPI")
	}
	parameter := path.Parameters[0].Value
	if parameter == nil || parameter.Name != "action" || parameter.Schema == nil || parameter.Schema.Value == nil {
		t.Fatal("maintenance action parameter schema is missing from OpenAPI")
	}

	contractActions := make([]app.MaintenanceAction, 0, len(parameter.Schema.Value.Enum))
	for _, value := range parameter.Schema.Value.Enum {
		action, ok := value.(string)
		if !ok {
			t.Fatalf("maintenance action enum contains non-string value %T", value)
		}
		contractActions = append(contractActions, app.MaintenanceAction(action))
	}
	implementationActions := make([]app.MaintenanceAction, 0, len(app.MaintenanceActionHandlers))
	for action := range app.MaintenanceActionHandlers {
		implementationActions = append(implementationActions, action)
	}
	slices.Sort(contractActions)
	slices.Sort(implementationActions)
	if !slices.Equal(contractActions, implementationActions) {
		t.Fatalf("maintenance action set differs from OpenAPI: implementation %v, contract %v", implementationActions, contractActions)
	}
}
