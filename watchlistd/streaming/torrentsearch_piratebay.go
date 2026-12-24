// The Pirate Bay engine, served by apibay's JSON API.

package streaming

import (
	"context"
	"encoding/json/v2"
	"fmt"
	"html"
	"net/url"
	"strings"
)

func (s *TorrentSearchService) SearchPirateBay(
	ctx context.Context,
	query string,
) ([]TorrentSearchResult, error) {
	endpoint := s.currentSettings().PirateBayURL + "/q.php?q=" + url.QueryEscape(query) + "&cat=0"
	body, err := s.fetchTorrentSearchBody(ctx, TorrentSearchEnginePirateBay, endpoint)
	if err != nil {
		return nil, err
	}
	return ParsePirateBayResults(body)
}

func ParsePirateBayResults(body []byte) ([]TorrentSearchResult, error) {
	var items []struct {
		ID       string `json:"id"`
		Name     string `json:"name"`
		InfoHash string `json:"info_hash"`
		Seeders  string `json:"seeders"`
		Leechers string `json:"leechers"`
		Size     string `json:"size"`
	}
	if err := json.Unmarshal(body, &items); err != nil {
		return nil, fmt.Errorf("parse Pirate Bay response: %w", err)
	}
	results := make([]TorrentSearchResult, 0, len(items))
	for _, item := range items {
		if item.ID == "0" || strings.EqualFold(item.Name, "No results returned") {
			continue
		}
		result := TorrentSearchResult{
			Name:      html.UnescapeString(strings.TrimSpace(item.Name)),
			SizeBytes: int64(atoiOr(item.Size, 0)),
			Seeders:   atoiOr(item.Seeders, -1),
			Leechers:  atoiOr(item.Leechers, -1),
			Source:    magnetFromInfoHash(item.InfoHash, item.Name),
			Engine:    TorrentSearchEnginePirateBay,
			PageURL:   "https://thepiratebay.org/description.php?id=" + item.ID,
		}
		if result.Source == "" {
			continue
		}
		results = append(results, result)
	}
	return results, nil
}
