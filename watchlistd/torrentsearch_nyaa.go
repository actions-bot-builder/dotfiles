// Nyaa engine: RSS search over the public mirror.

package watchlist

import (
	"context"
	"encoding/xml"
	"fmt"
	"html"
	"net/url"
	"strings"
)

func (s *torrentSearchService) searchNyaa(
	ctx context.Context,
	query string,
) ([]torrentSearchResult, error) {
	endpoint := s.currentSettings().NyaaURL + "/?page=rss&q=" + url.QueryEscape(query) + "&c=0_0&f=0"
	body, err := s.fetchTorrentSearchBody(ctx, torrentSearchEngineNyaa, endpoint)
	if err != nil {
		return nil, err
	}
	return parseNyaaResults(body)
}

func parseNyaaResults(body []byte) ([]torrentSearchResult, error) {
	var feed struct {
		Channel struct {
			Items []struct {
				Title    string `xml:"title"`
				Link     string `xml:"link"`
				GUID     string `xml:"guid"`
				Seeders  int    `xml:"https://nyaa.si/xmlns/nyaa seeders"`
				Leechers int    `xml:"https://nyaa.si/xmlns/nyaa leechers"`
				Size     string `xml:"https://nyaa.si/xmlns/nyaa size"`
				InfoHash string `xml:"https://nyaa.si/xmlns/nyaa infoHash"`
			} `xml:"item"`
		} `xml:"channel"`
	}
	if err := xml.Unmarshal(body, &feed); err != nil {
		return nil, fmt.Errorf("parse Nyaa response: %w", err)
	}
	results := make([]torrentSearchResult, 0, len(feed.Channel.Items))
	for _, item := range feed.Channel.Items {
		result := torrentSearchResult{
			Name:      html.UnescapeString(strings.TrimSpace(item.Title)),
			Seeders:   item.Seeders,
			Leechers:  item.Leechers,
			SizeBytes: parseTorrentSize(item.Size),
			Engine:    torrentSearchEngineNyaa,
			PageURL:   strings.TrimSpace(item.GUID),
		}
		if item.InfoHash != "" {
			result.Source = magnetFromInfoHash(item.InfoHash, item.Title)
		} else {
			result.Source = strings.TrimSpace(item.Link)
		}
		if result.Source == "" {
			continue
		}
		results = append(results, result)
	}
	return results, nil
}
