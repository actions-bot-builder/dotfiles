// Rutor engine: scrapes the search page of the selected mirror.

package watchlist

import (
	"context"
	"html"
	"net/url"
)

func (s *torrentSearchService) searchRutor(
	ctx context.Context,
	query string,
) ([]torrentSearchResult, error) {
	endpoint := s.currentSettings().RutorURL + "/search/0/0/000/0/" + url.PathEscape(query)
	body, err := s.fetchTorrentSearchBody(ctx, torrentSearchEngineRutor, endpoint)
	if err != nil {
		return nil, err
	}
	return parseRutorResults(body), nil
}

func parseRutorResults(body []byte) []torrentSearchResult {
	rows := rutorRowPattern.FindAllString(string(body), -1)
	results := make([]torrentSearchResult, 0, len(rows))
	for _, row := range rows {
		magnet := rutorMagnetPattern.FindStringSubmatch(row)
		name := rutorNamePattern.FindStringSubmatch(row)
		if magnet == nil || name == nil {
			continue
		}
		result := torrentSearchResult{
			Name:     cleanHTMLText(name[1]),
			Source:   html.UnescapeString(magnet[1]),
			Engine:   torrentSearchEngineRutor,
			Seeders:  -1,
			Leechers: -1,
		}
		if size := rutorSizePattern.FindStringSubmatch(row); size != nil {
			result.SizeBytes = parseTorrentSize(size[1])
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
