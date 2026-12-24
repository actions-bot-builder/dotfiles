// Rutor engine: scrapes the search page of the selected mirror.

package streaming

import (
	"context"
	"html"
	"net/url"
)

func (s *TorrentSearchService) SearchRutor(
	ctx context.Context,
	query string,
) ([]TorrentSearchResult, error) {
	endpoint := s.currentSettings().RutorURL + "/search/0/0/000/0/" + url.PathEscape(query)
	body, err := s.fetchTorrentSearchBody(ctx, TorrentSearchEngineRutor, endpoint)
	if err != nil {
		return nil, err
	}
	return ParseRutorResults(body), nil
}

func ParseRutorResults(body []byte) []TorrentSearchResult {
	rows := rutorRowPattern.FindAllString(string(body), -1)
	results := make([]TorrentSearchResult, 0, len(rows))
	for _, row := range rows {
		magnet := rutorMagnetPattern.FindStringSubmatch(row)
		name := rutorNamePattern.FindStringSubmatch(row)
		if magnet == nil || name == nil {
			continue
		}
		result := TorrentSearchResult{
			Name:     cleanHTMLText(name[1]),
			Source:   html.UnescapeString(magnet[1]),
			Engine:   TorrentSearchEngineRutor,
			Seeders:  -1,
			Leechers: -1,
		}
		if size := rutorSizePattern.FindStringSubmatch(row); size != nil {
			result.SizeBytes = ParseTorrentSize(size[1])
		}
		if seeders := rutorSeederPattern.FindStringSubmatch(row); seeders != nil {
			result.Seeders = atoiOr(seeders[1], -1)
		}
		if leechers := rutorLeecherPattern.FindStringSubmatch(row); leechers != nil {
			result.Leechers = atoiOr(leechers[1], -1)
		}
		if result.Name == "" {
			continue
		}
		results = append(results, result)
	}
	return results
}
