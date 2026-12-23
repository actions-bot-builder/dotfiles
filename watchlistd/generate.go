// Generation directives for the OpenAPI bindings.

package watchlist

//go:generate go run github.com/oapi-codegen/oapi-codegen/v2/cmd/oapi-codegen@v2.8.0 --config=api/oapi-codegen.yaml openapi.yaml
//go:generate go tool genqlient anilist/genqlient.yaml
