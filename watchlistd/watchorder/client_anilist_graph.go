// AniList watch-order graph: relation fetch, root selection and the walk.

package watchorder

import (
	"cmp"
	"context"
	"errors"
	"fmt"
	"log/slog"
	"strings"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
)

func (c *AniListClient) fetchMediaRelations(ctx context.Context, id int) (*WatchOrderNode, []AniListRelation, error) {
	resp, err := anilist.MediaRelations(ctx, c.client, id)
	if err != nil {
		return nil, nil, fmt.Errorf("anilist relations for id %d: %w", id, err)
	}
	if resp == nil || resp.Media.Id == 0 {
		return nil, nil, nil
	}
	m := resp.Media
	root := WatchOrderNode{
		ID:           uint64(m.Id),
		IDMal:        uint64(m.IdMal),
		SiteURL:      m.SiteUrl,
		TitleRomaji:  m.Title.Romaji,
		TitleEnglish: m.Title.English,
		Format:       m.Format,
		Episodes:     m.Episodes,
		Status:       m.Status,
		StartDate:    formatFuzzyDate(m.StartDate.Year, m.StartDate.Month, m.StartDate.Day),
		CoverImage:   cmp.Or(m.CoverImage.Large, m.CoverImage.Medium),
	}

	relations := make([]AniListRelation, 0, len(m.Relations.Edges))
	for _, edge := range m.Relations.Edges {
		if edge.Node.Id == 0 {
			continue
		}
		n := edge.Node
		relations = append(relations, AniListRelation{
			FromID:       uint64(m.Id),
			RelationType: edge.RelationType,
			Node: WatchOrderNode{
				ID:           uint64(n.Id),
				IDMal:        uint64(n.IdMal),
				SiteURL:      n.SiteUrl,
				TitleRomaji:  n.Title.Romaji,
				TitleEnglish: n.Title.English,
				Format:       n.Format,
				Episodes:     n.Episodes,
				Status:       n.Status,
				StartDate:    formatFuzzyDate(n.StartDate.Year, n.StartDate.Month, n.StartDate.Day),
				CoverImage:   cmp.Or(n.CoverImage.Large, n.CoverImage.Medium),
			},
		})
	}
	return &root, relations, nil
}

// AniListAiringEpisode is one episode AniList has scheduled for an airing anime.
type AniListAiringEpisode struct {
	Episode int `json:"episode"`
	// Unix seconds (UTC) the episode airs at.
	AiringAt int64 `json:"airing_at"`
	// Seconds between the moment of the fetch and AiringAt.
	TimeUntilAiring int64 `json:"time_until_airing"`
}

// watchOrderRootMatchesTitle guards reuse of an AniList ID matched to another title.
func watchOrderRootMatchesTitle(root WatchOrderNode, title string) bool {
	return AnyTitleMatches(title, root.TitleEnglish, root.TitleRomaji)
}

func isAniListNotFoundError(err error) bool {
	if err == nil {
		return false
	}
	msg := err.Error()
	return strings.Contains(msg, "404") || strings.Contains(msg, "Not Found")
}

func (c *AniListClient) FetchWatchOrderGraph(ctx context.Context, anilistID uint64, title string) (*AnimeWatchOrderTimeline, error) {
	searchTitle := strings.TrimSpace(title)
	fetch := &watchOrderFetch{}
	selectedID, err := c.selectWatchOrderRoot(ctx, anilistID, searchTitle, fetch)
	if err != nil {
		return nil, err
	}

	walk := &watchOrderGraphWalk{client: c, fetch: fetch, nodes: make(map[uint64]WatchOrderNode)}
	walk.collectMainline(ctx, selectedID)
	walk.collectAlternativeBranches(ctx)

	if len(walk.errs) > 0 {
		return nil, fmt.Errorf("anilist relations fetch failed for %d node(s): %w", len(walk.errs), errors.Join(walk.errs...))
	}

	selectedNode, ok := walk.nodes[selectedID]
	if !ok {
		return nil, fmt.Errorf("selected anime node %d not found", selectedID)
	}

	timeline := BuildWatchOrderTimeline(selectedNode, walk.nodes, walk.relations)
	timeline.SkippedEdges = walk.skipped
	return &timeline, nil
}

// The stored id is only reused once its root is shown to be the requested show;
// checking that costs the request the walk would spend first anyway.
func (c *AniListClient) selectWatchOrderRoot(ctx context.Context, anilistID uint64, searchTitle string,
	fetch *watchOrderFetch,
) (uint64, error) {
	if anilistID == 0 {
		return c.resolveWatchOrderTitle(ctx, searchTitle)
	}
	if searchTitle == "" {
		return anilistID, nil
	}
	root, relations, err := c.fetchMediaRelations(ctx, int(anilistID))
	if err != nil {
		return 0, err
	}
	if root == nil || !watchOrderRootMatchesTitle(*root, searchTitle) {
		return c.resolveWatchOrderTitle(ctx, searchTitle)
	}
	fetch.prefetchedRoot, fetch.prefetchedRelations = root, relations
	return anilistID, nil
}

func (c *AniListClient) resolveWatchOrderTitle(ctx context.Context, searchTitle string) (uint64, error) {
	if searchTitle == "" {
		return 0, fmt.Errorf("title cannot be empty when anilist id is 0")
	}
	resolved, err := c.resolveAnimeByTitleRevalidating(ctx, searchTitle)
	if err != nil {
		return 0, err
	}
	if resolved == nil {
		return 0, fmt.Errorf("%w: title %q", core.ErrAniListTitleMissing, searchTitle)
	}
	return resolved.ID, nil
}

// Holds the root fetched while checking the stored id, so the walk does not
// spend a second request on the same node.
type watchOrderFetch struct {
	prefetchedRoot      *WatchOrderNode
	prefetchedRelations []AniListRelation
}

func (f *watchOrderFetch) rootFor(ctx context.Context, client *AniListClient, id uint64) (*WatchOrderNode, []AniListRelation, error) {
	if f.prefetchedRoot != nil && f.prefetchedRoot.ID == id {
		root, relations := f.prefetchedRoot, f.prefetchedRelations
		f.prefetchedRoot, f.prefetchedRelations = nil, nil
		return root, relations, nil
	}
	return client.fetchMediaRelations(ctx, int(id))
}

type watchOrderBranch struct {
	anchorID uint64
	rootID   uint64
	relation anilist.MediaRelation
}

// walkPhase names the traversal a failed fetch belongs to, so the debug log can
// tell a missing mainline season from a missing branch row.
type walkPhase string

const (
	walkPhaseMainline walkPhase = "mainline"
	walkPhaseBranch   walkPhase = "branch"
)

type watchOrderGraphWalk struct {
	client    *AniListClient
	fetch     *watchOrderFetch
	nodes     map[uint64]WatchOrderNode
	relations []AniListRelation
	errs      []error
	queued    map[uint64]bool
	branches  []watchOrderBranch
	skipped   int
}

// Walks PREQUEL/SEQUEL edges from the selected root, recording the alternative
// and spin-off branches so they can be walked separately.
func (w *watchOrderGraphWalk) collectMainline(ctx context.Context, selectedID uint64) {
	w.queued = map[uint64]bool{selectedID: true}
	fetched := make(map[uint64]bool)
	queuedAlternatives := make(map[uint64]bool)
	queue := []uint64{selectedID}

	for len(queue) > 0 {
		id := queue[0]
		queue = queue[1:]
		if fetched[id] {
			continue
		}
		fetched[id] = true

		root, relations, err := w.fetch.rootFor(ctx, w.client, id)
		if err != nil {
			w.recordFetchError(id, err, walkPhaseMainline, id == selectedID)
			continue
		}
		if root == nil {
			continue
		}

		w.nodes[root.ID] = *root
		for _, rel := range relations {
			w.nodes[rel.Node.ID] = rel.Node
			w.relations = append(w.relations, rel)
			if isAlternativeRelation(rel) && rel.Node.IsVideoFormat() && !queuedAlternatives[rel.Node.ID] {
				queuedAlternatives[rel.Node.ID] = true
				w.branches = append(w.branches, watchOrderBranch{
					anchorID: id,
					rootID:   rel.Node.ID,
					relation: rel.RelationType,
				})
			}
			if rel.RelationType == anilist.MediaRelationPrequel || rel.RelationType == anilist.MediaRelationSequel {
				if !w.queued[rel.Node.ID] && !fetched[rel.Node.ID] {
					w.queued[rel.Node.ID] = true
					queue = append(queue, rel.Node.ID)
				}
			}
		}
	}
}

// An alternative or spin-off is attached to the place it was linked from, so a
// parallel continuation reads as an ordered chain instead of loose nodes.
func (w *watchOrderGraphWalk) collectAlternativeBranches(ctx context.Context) {
	branchAnchorByID := make(map[uint64]watchOrderBranch)
	var branchNodeOrder []uint64
	for _, branch := range w.branches {
		branchVisited := make(map[uint64]bool)
		branchQueue := []uint64{branch.rootID}
		for len(branchQueue) > 0 {
			id := branchQueue[0]
			branchQueue = branchQueue[1:]
			if branchVisited[id] || w.queued[id] {
				continue
			}
			if _, alreadyFetchedAsAlternative := branchAnchorByID[id]; alreadyFetchedAsAlternative {
				continue
			}
			branchVisited[id] = true

			root, relations, err := w.fetch.rootFor(ctx, w.client, id)
			if err != nil {
				w.recordFetchError(id, err, walkPhaseBranch, false)
				continue
			}
			if root == nil {
				continue
			}
			w.nodes[root.ID] = *root
			if _, exists := branchAnchorByID[root.ID]; !exists {
				branchAnchorByID[root.ID] = branch
				branchNodeOrder = append(branchNodeOrder, root.ID)
			}

			for _, rel := range relations {
				w.nodes[rel.Node.ID] = rel.Node
				w.relations = append(w.relations, rel)
				if (rel.RelationType == anilist.MediaRelationPrequel || rel.RelationType == anilist.MediaRelationSequel) &&
					rel.Node.IsVideoFormat() && !w.queued[rel.Node.ID] && !branchVisited[rel.Node.ID] {
					branchQueue = append(branchQueue, rel.Node.ID)
				}
			}
		}
	}

	for _, id := range branchNodeOrder {
		branch := branchAnchorByID[id]
		if id == branch.rootID {
			continue
		}
		w.relations = append(w.relations, AniListRelation{
			FromID:       branch.anchorID,
			RelationType: branch.relation,
			Node:         w.nodes[id],
		})
	}
}

// A related node AniList no longer serves is a missing edge, not a failed walk;
// the selected root is the exception, since without it there is nothing to show.
func (w *watchOrderGraphWalk) recordFetchError(id uint64, err error, phase walkPhase, selectedRoot bool) {
	if !selectedRoot && isAniListNotFoundError(err) {
		w.skipped++
		slog.Debug("Watchlist: related anime node not found on AniList, skipping edge",
			"id", id, "phase", phase, "error", err)
		return
	}
	w.errs = append(w.errs, err)
}

func isAlternativeRelation(rel AniListRelation) bool {
	return rel.RelationType == anilist.MediaRelationAlternative || rel.RelationType == anilist.MediaRelationSpinOff
}
