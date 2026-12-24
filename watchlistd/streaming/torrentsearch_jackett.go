// Jackett (Torznab) engine: one request per configured indexer.

package streaming

import (
	"context"
	"encoding/xml"
	"fmt"
	"net/http"
	"net/url"
	"strconv"
	"strings"
)

type torznabFeed struct {
	Channel struct {
		Items []torznabItem `xml:"item"`
	} `xml:"channel"`
}

type torznabItem struct {
	Title     string        `xml:"title"`
	Link      string        `xml:"link"`
	GUID      string        `xml:"guid"`
	Comments  string        `xml:"comments"`
	Size      int64         `xml:"size"`
	Attrs     []torznabAttr `xml:"attr"`
	Enclosure struct {
		URL string `xml:"url,attr"`
	} `xml:"enclosure"`
}

type torznabAttr struct {
	Name  torznabAttributeName `xml:"name,attr"`
	Value string               `xml:"value,attr"`
}

type torznabAttributeName string

const (
	torznabAttributeSeeders   torznabAttributeName = "seeders"
	torznabAttributePeers     torznabAttributeName = "peers"
	torznabAttributeMagnetURL torznabAttributeName = "magneturl"
	torznabAttributeInfoHash  torznabAttributeName = "infohash"
)

func (s *TorrentSearchService) SearchJackett(
	ctx context.Context,
	query string,
) ([]TorrentSearchResult, error) {
	settings := s.currentSettings()
	endpoint, err := url.Parse(settings.JackettURL + "/api/v2.0/indexers/all/results/torznab/api")
	if err != nil {
		return nil, fmt.Errorf("parse Jackett URL: %w", err)
	}
	params := endpoint.Query()
	params.Set("apikey", settings.JackettAPIKey)
	params.Set("t", "search")
	params.Set("q", query)
	params.Set("limit", strconv.Itoa(jackettResultLimit))
	endpoint.RawQuery = params.Encode()

	request, err := http.NewRequestWithContext(ctx, http.MethodGet, endpoint.String(), nil)
	if err != nil {
		return nil, fmt.Errorf("build Jackett request: %w", err)
	}
	request.Header.Set("Accept", "application/rss+xml, application/xml")
	response, err := s.client.Do(request)
	if err != nil {
		return nil, fmt.Errorf("query Jackett: %w", err)
	}
	defer func() { _ = response.Body.Close() }()
	if response.StatusCode != http.StatusOK {
		return nil, fmt.Errorf("query Jackett: HTTP %d", response.StatusCode)
	}

	body, err := readLimitedBody(response)
	if err != nil {
		return nil, fmt.Errorf("read Jackett response: %w", err)
	}
	return ParseJackettResults(body)
}

func ParseJackettResults(body []byte) ([]TorrentSearchResult, error) {
	var feed torznabFeed
	if err := xml.Unmarshal(body, &feed); err != nil {
		return nil, fmt.Errorf("parse Jackett response: %w", err)
	}

	results := make([]TorrentSearchResult, 0, len(feed.Channel.Items))
	for _, item := range feed.Channel.Items {
		var seeders, peers, magnetURL, infoHash string
		for _, attr := range item.Attrs {
			value := strings.TrimSpace(attr.Value)
			switch torznabAttributeName(strings.ToLower(string(attr.Name))) {
			case torznabAttributeSeeders:
				seeders = value
			case torznabAttributePeers:
				peers = value
			case torznabAttributeMagnetURL:
				magnetURL = value
			case torznabAttributeInfoHash:
				infoHash = value
			}
		}
		result := TorrentSearchResult{
			Name:      strings.TrimSpace(item.Title),
			SizeBytes: item.Size,
			Seeders:   atoiOr(seeders, -1),
			Engine:    TorrentSearchEngineJackett,
			PageURL:   firstNonEmptyString(item.Comments, item.GUID),
		}
		if peerCount := atoiOr(peers, -1); peerCount >= 0 {
			if result.Seeders >= 0 {
				result.Leechers = max(peerCount-result.Seeders, 0)
			} else {
				result.Leechers = peerCount
			}
		} else {
			result.Leechers = -1
		}

		switch {
		case strings.HasPrefix(magnetURL, "magnet:"):
			result.Source = magnetURL
		case strings.HasPrefix(item.Link, "magnet:"):
			result.Source = item.Link
		case infoHash != "":
			result.Source = magnetFromInfoHash(infoHash, result.Name)
		case strings.HasPrefix(item.Enclosure.URL, "http"):
			result.Source = item.Enclosure.URL
		case strings.HasPrefix(item.Link, "http"):
			result.Source = item.Link
		}
		if result.Source == "" {
			continue
		}
		results = append(results, result)
	}
	return results, nil
}
