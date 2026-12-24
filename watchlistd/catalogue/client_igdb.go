// IGDB game client, including the Twitch token exchange.

package catalogue

import (
	"context"
	"fmt"
	"net/http"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/httputil"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"golang.org/x/oauth2/clientcredentials"
)

// Endpoint vars so tests can point at a local fake without touching defaults.
var (
	IgdbTokenURL = "https://id.twitch.tv/oauth2/token" // #nosec G101 -- OAuth token endpoint, not a credential
	IgdbGamesURL = "https://api.igdb.com/v4/games"
)

// IGDBClient queries IGDB with Twitch app credentials; the clientcredentials
// transport owns token exchange/cache/refresh, so no token state is persisted.
type IGDBClient struct {
	clientID string
	client   *http.Client
}

func NewIGDBClient(clientID, clientSecret string) *IGDBClient {
	oauthConfig := &clientcredentials.Config{
		ClientID:     clientID,
		ClientSecret: clientSecret,
		TokenURL:     IgdbTokenURL,
	}
	return &IGDBClient{
		clientID: clientID,
		client:   oauthConfig.Client(context.Background()),
	}
}

type igdbRawGame struct {
	ID               int64   `json:"id"`
	Name             string  `json:"name"`
	Summary          string  `json:"summary"`
	TotalRating      float64 `json:"total_rating"`
	FirstReleaseDate int64   `json:"first_release_date"`
	Cover            *struct {
		ImageID string `json:"image_id"`
	} `json:"cover"`
	Platforms []struct {
		Name string `json:"name"`
	} `json:"platforms"`
	Genres []struct {
		Name string `json:"name"`
	} `json:"genres"`
	InvolvedCompanies []struct {
		Company struct {
			Name string `json:"name"`
		} `json:"company"`
	} `json:"involved_companies"`
}

// escapeIGDBSearchLiteral keeps user text inside a quoted APICalypse search
// literal: backslashes and quotes are escaped, line breaks and control
// characters cannot break the single request line.
func escapeIGDBSearchLiteral(query string) string {
	var b strings.Builder
	for _, r := range query {
		switch {
		case r == '\\':
			b.WriteString(`\\`)
		case r == '"':
			b.WriteString(`\"`)
		case r == '\r' || r == '\n' || r == '\t':
			b.WriteByte(' ')
		case r < 0x20 || r == 0x7f:
			// Drop other C0/DEL controls instead of letting them reach the query.
		default:
			b.WriteRune(r)
		}
	}
	return b.String()
}

func (c *IGDBClient) SearchGames(ctx context.Context, query string) ([]watchlistapi.GameSearchResult, error) {
	escapedQuery := escapeIGDBSearchLiteral(query)
	queryBody := fmt.Sprintf(
		`search "%s"; fields name, summary, total_rating, first_release_date, platforms.name, cover.image_id, genres.name, involved_companies.company.name; limit 10;`,
		escapedQuery,
	)

	req, err := http.NewRequestWithContext(ctx, http.MethodPost, IgdbGamesURL, strings.NewReader(queryBody))
	if err != nil {
		return nil, fmt.Errorf("create igdb request: %w", err)
	}

	var rawGames []igdbRawGame
	if _, err := httputil.DoJSON(c.client, req, &rawGames,
		httputil.Header("Client-ID", c.clientID),
		httputil.Header("Accept", "application/json"),
	); err != nil {
		return nil, fmt.Errorf("igdb search: %w", err)
	}

	results := make([]watchlistapi.GameSearchResult, 0, len(rawGames))
	for _, g := range rawGames {
		item := watchlistapi.GameSearchResult{
			Id:    fmt.Sprintf("%s%d", core.ProviderPrefixIGDB, g.ID),
			Title: g.Name,
		}
		if g.Summary != "" {
			item.Summary = &g.Summary
		}
		if g.TotalRating > 0 {
			rating := float32(g.TotalRating)
			item.Rating = &rating
		}
		if g.FirstReleaseDate > 0 {
			t := time.Unix(g.FirstReleaseDate, 0).UTC().Format(time.DateOnly)
			item.ReleaseDate = &t
		}
		if g.Cover != nil && g.Cover.ImageID != "" {
			url := fmt.Sprintf("https://images.igdb.com/igdb/image/upload/t_cover_big/%s.jpg", g.Cover.ImageID)
			item.CoverUrl = &url
		}
		if len(g.InvolvedCompanies) > 0 {
			creator := g.InvolvedCompanies[0].Company.Name
			item.Creator = &creator
		}
		platforms := make([]string, 0, len(g.Platforms))
		for _, p := range g.Platforms {
			platforms = append(platforms, p.Name)
		}
		item.Platforms = &platforms
		genres := make([]string, 0, len(g.Genres))
		for _, gen := range g.Genres {
			genres = append(genres, gen.Name)
		}
		item.Genres = &genres

		results = append(results, item)
	}

	return results, nil
}
