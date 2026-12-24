package watchlist

import (
	"encoding/json/v2"
	"math"
	"math/rand"
	"testing"
	"time"

	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/samber/lo"
	"github.com/stretchr/testify/require"
)

// fullyPopulatedMediaItem sets every MediaItem field, so a mapping that forgets
// one cannot pass by accident.
func fullyPopulatedMediaItem() core.MediaItem {
	stamp := time.Date(2026, 2, 3, 4, 5, 6, 7, time.UTC)
	text := "text"
	unit := uint32(12)
	count := int64(34)
	score := float32(8.5)
	flag := true
	tags := []string{"tag-a", "tag-b"}
	genres := []string{"drama"}
	tvmazeID := uint64(4321)
	return core.MediaItem{
		ID:                         "tt1234567",
		Type:                       core.MediaTypeTV,
		Title:                      "Example Show",
		Creator:                    &text,
		AddedAt:                    stamp,
		ReleaseDate:                &text,
		NextReleaseDate:            &text,
		NextReleaseUnit:            &unit,
		Progress:                   &unit,
		TotalUnits:                 &unit,
		UnitName:                   &text,
		Status:                     &text,
		CompletedAt:                &stamp,
		ProgressUpdatedAt:          &stamp,
		LastCheckedAt:              &stamp,
		UpdatedAt:                  &stamp,
		LastWatchedAt:              &stamp,
		LastWatchedPath:            &text,
		LastWatchedPosition:        lo.ToPtr(12.5),
		TorrentLastWatchedAt:       &stamp,
		TorrentLastWatchedPath:     &text,
		TorrentLastWatchedPosition: lo.ToPtr(13.5),
		TorrentLastWatchedSource:   &text,
		TorrentLastWatchedHash:     &text,
		TorrentLastWatchedFileID:   &count,
		Notes:                      &text,
		Synopsis:                   &text,
		CoverURL:                   &text,
		Tags:                       &tags,
		Genres:                     &genres,
		IsBacklog:                  &flag,
		IsIgnored:                  &flag,
		IsDeleted:                  &flag,
		TrackNextSeason:            &flag,
		TvmazeID:                   &tvmazeID,
		PremiereStartedSeason:      &unit,
		PremiereStartedDate:        &text,
		LastAirDate:                &text,
		LocalPath:                  "/media/example.mkv",
		RemoteHosts:                []string{"host-a", "host-b"},
		Collection:                 &text,
		LastRead:                   &text,
		PosterStatus:               &text,
		KindleIgnored:              &flag,
		ImdbRating:                 &score,
		ImdbVotes:                  &count,
		AnilistRating:              &score,
		AnilistVotes:               &count,
		AnilistID:                  &count,
		AnilistSeason:              &count,
	}
}

func contractItemViaJSON(t *testing.T, item core.MediaItem) watchlistapi.MediaItem {
	t.Helper()
	data, err := json.Marshal(item)
	require.NoError(t, err)
	var converted watchlistapi.MediaItem
	require.NoError(t, json.Unmarshal(data, &converted))
	return converted
}

// TestAPIItemMappingMatchesTheContractEncoding replaces the guarantee the old
// Marshal/Unmarshal round trip gave for free: every field the contract carries
// is mapped, with the same absent/empty distinction. When a field is added to
// the contract and the domain item, the round-trip reference carries it and the
// direct mapping does not, so this test fails.
func TestAPIItemMappingMatchesTheContractEncoding(t *testing.T) {
	emptyTags := []string{}
	cases := map[string]core.MediaItem{
		"fully populated": fullyPopulatedMediaItem(),
		"zero value":      {},
		"pointers to zero times stay absent": {
			ID: "tt4", Type: core.MediaTypeTV, Title: "Zero times",
			CompletedAt: &time.Time{}, LastWatchedAt: lo.ToPtr(time.Time{}),
			TorrentLastWatchedAt: lo.ToPtr(time.Date(1, 1, 1, 0, 0, 0, 0, time.UTC)),
		},
		"empty path and hosts stay absent": {
			ID: "tt1", Type: core.MediaTypeMovie, Title: "Film",
			LocalPath: "", RemoteHosts: []string{},
		},
		"empty tag list is kept as an empty array": {
			ID: "tt2", Type: core.MediaTypeBook, Title: "Book", Tags: &emptyTags,
		},
		"nil slice behind a pointer stays absent": {
			ID: "tt3", Type: core.MediaTypeBook, Title: "Book", Tags: new([]string), Genres: new([]string),
		},
		"times keep their instant, not their zone": {
			ID: "tt5", Type: core.MediaTypeTV, Title: "Zoned",
			CompletedAt: lo.ToPtr(time.Date(2026, 3, 4, 5, 6, 7, 8, time.FixedZone("X", 5*3600))),
		},
		"other media types": {
			ID: "al:anime:1", Type: core.MediaTypeNovel, Title: "Novel",
			AnilistID: lo.ToPtr(int64(1)), AnilistSeason: lo.ToPtr(int64(2)),
		},
	}
	for name, item := range cases {
		t.Run(name, func(t *testing.T) {
			want, err := json.Marshal(contractItemViaJSON(t, item))
			require.NoError(t, err)
			got, err := json.Marshal(app.ApiItem(item))
			require.NoError(t, err)
			require.Equal(t, string(want), string(got))
		})
	}
}

// randomizedMediaItem builds an item from the interesting edges: nil versus
// empty versus zero, MaxUint32 counters, MaxInt64 ids, and times in other zones.
func maybeValue[T any](random *rand.Rand, value func() T) *T {
	if random.Intn(2) == 0 {
		return nil
	}
	v := value()
	return &v
}

func randomizedMediaItem(random *rand.Rand) core.MediaItem {
	text := func() string { return []string{"", "x", "Some Title", "é ü"}[random.Intn(4)] }
	unit := func() uint32 { return []uint32{0, 1, 12, math.MaxUint32}[random.Intn(4)] }
	maybeSlice := func() *[]string {
		if random.Intn(3) == 0 {
			return nil
		}
		values := make([]string, random.Intn(3))
		for i := range values {
			values[i] = text()
		}
		return &values
	}
	stamp := func() time.Time {
		zones := []*time.Location{time.UTC, time.FixedZone("X", 5*3600), time.FixedZone("Y", -3*3600)}
		if random.Intn(3) == 0 {
			return time.Time{}
		}
		return time.Date(2020+random.Intn(6), time.Month(1+random.Intn(12)), 1+random.Intn(28),
			random.Intn(24), random.Intn(60), random.Intn(60), random.Intn(1e9),
			zones[random.Intn(len(zones))])
	}
	return core.MediaItem{
		ID: text(), Type: core.MediaType(text()), Title: text(),
		Creator: maybeValue(random, text), AddedAt: stamp(), ReleaseDate: maybeValue(random, text),
		NextReleaseDate: maybeValue(random, text), NextReleaseUnit: maybeValue(random, unit),
		Progress: maybeValue(random, unit), TotalUnits: maybeValue(random, unit), UnitName: maybeValue(random, text),
		Status: maybeValue(random, text), CompletedAt: maybeValue(random, stamp), ProgressUpdatedAt: maybeValue(random, stamp),
		LastCheckedAt: maybeValue(random, stamp), UpdatedAt: maybeValue(random, stamp), LastWatchedAt: maybeValue(random, stamp),
		LastWatchedPath: maybeValue(random, text), LastWatchedPosition: maybeValue(random, func() float64 { return float64(random.Intn(1000)) / 7 }),
		TorrentLastWatchedAt: maybeValue(random, stamp), TorrentLastWatchedPath: maybeValue(random, text),
		TorrentLastWatchedPosition: maybeValue(random, func() float64 { return float64(random.Intn(1000)) / 7 }),
		TorrentLastWatchedSource:   maybeValue(random, text), TorrentLastWatchedHash: maybeValue(random, text),
		TorrentLastWatchedFileID: maybeValue(random, func() int64 { return random.Int63() }),
		Notes:                    maybeValue(random, text), Synopsis: maybeValue(random, text), CoverURL: maybeValue(random, text),
		Tags: maybeSlice(), Genres: maybeSlice(),
		IsBacklog:             maybeValue(random, func() bool { return random.Intn(2) == 0 }),
		IsIgnored:             maybeValue(random, func() bool { return random.Intn(2) == 0 }),
		IsDeleted:             maybeValue(random, func() bool { return random.Intn(2) == 0 }),
		TrackNextSeason:       maybeValue(random, func() bool { return random.Intn(2) == 0 }),
		TvmazeID:              maybeValue(random, func() uint64 { return uint64(random.Int63()) }),
		PremiereStartedSeason: maybeValue(random, unit), PremiereStartedDate: maybeValue(random, text),
		LastAirDate: maybeValue(random, text), LocalPath: text(),
		RemoteHosts: make([]string, random.Intn(3)),
		Collection:  maybeValue(random, text), LastRead: maybeValue(random, text), PosterStatus: maybeValue(random, text),
		KindleIgnored: maybeValue(random, func() bool { return random.Intn(2) == 0 }),
		ImdbRating:    maybeValue(random, func() float32 { return float32(random.Intn(100)) / 10 }),
		ImdbVotes:     maybeValue(random, func() int64 { return random.Int63() }),
		AnilistRating: maybeValue(random, func() float32 { return float32(random.Intn(100)) / 10 }),
		AnilistVotes:  maybeValue(random, func() int64 { return random.Int63() }),
		AnilistID:     maybeValue(random, func() int64 { return random.Int63() }),
		AnilistSeason: maybeValue(random, func() int64 { return int64(random.Intn(100)) }),
	}
}

// TestAPIItemMappingMatchesTheContractEncodingOverRandomItems re-runs the
// equivalence over generated edges (fixed seed), which is how the zero-time
// divergence the fixtures missed was found.
func TestAPIItemMappingMatchesTheContractEncodingOverRandomItems(t *testing.T) {
	random := rand.New(rand.NewSource(20261203))
	for i := range 5000 {
		item := randomizedMediaItem(random)
		want, err := json.Marshal(contractItemViaJSON(t, item))
		require.NoError(t, err, "case %d", i)
		got, err := json.Marshal(app.ApiItem(item))
		require.NoError(t, err, "case %d", i)
		require.Equalf(t, string(want), string(got), "case %d: %+v", i, item)
	}
}

func TestEncodeAPIItemsPreservesOrderAndLength(t *testing.T) {
	items := []core.MediaItem{
		{ID: "tt3", Type: core.MediaTypeMovie, Title: "Three"},
		{ID: "tt1", Type: core.MediaTypeTV, Title: "One"},
	}
	converted := app.EncodeAPIItems(items)
	require.Len(t, converted, len(items))
	for i, item := range items {
		require.Equal(t, item.ID, converted[i].Id)
	}
	require.Empty(t, app.EncodeAPIItems(nil))
}

// The contract types units as int64 within uint32, and the domain converts to
// uint32. A wrap here would turn "one short by one" into 4294967295 units, so
// the bounds are checked on the domain side as well as in the schema.
func TestContractUnitPtrRejectsValuesOutsideTheContractRange(t *testing.T) {
	valid := int64(12)
	negative := int64(-1)
	tooLarge := int64(math.MaxUint32) + 1

	converted, err := app.ContractUnitPtr(&valid, app.ContractUnitFieldProgress)
	require.NoError(t, err)
	require.Equal(t, uint32(12), *converted)

	nothing, err := app.ContractUnitPtr(nil, app.ContractUnitFieldProgress)
	require.NoError(t, err)
	require.Nil(t, nothing)

	_, err = app.ContractUnitPtr(&negative, app.ContractUnitFieldProgress)
	require.EqualError(t, err, "progress cannot be negative")

	_, err = app.ContractUnitPtr(&tooLarge, app.ContractUnitFieldTotalUnits)
	require.EqualError(t, err, "total_units exceeds the maximum supported value")
}

// The generated router rejects an unknown media type with 400; the domain repeats
// the check so an import tool or a future transport cannot create an untyped item.
func TestCreateItemPayloadRejectsAnUnknownMediaType(t *testing.T) {
	_, err := app.CreateItemPayloadFromInput(watchlistapi.CreateItemInput{Id: "tt7200099", Type: "podcast"})
	require.EqualError(t, err, `unsupported media type "podcast"`)
}

// A unit error has to surface from the payload builder, not be dropped with the
// field: a create that silently loses its progress is worse than a refusal.
func TestCreateItemPayloadSurfacesUnitErrors(t *testing.T) {
	negative := int64(-1)
	cases := []struct {
		name  string
		input watchlistapi.CreateItemInput
		want  string
	}{
		{
			name:  "progress",
			input: watchlistapi.CreateItemInput{Id: "tt7200100", Type: "tv", Progress: &negative},
			want:  "progress cannot be negative",
		},
		{
			name:  "total units",
			input: watchlistapi.CreateItemInput{Id: "tt7200100", Type: "tv", TotalUnits: &negative},
			want:  "total_units cannot be negative",
		},
	}

	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			_, err := app.CreateItemPayloadFromInput(tc.input)
			require.EqualError(t, err, tc.want)
		})
	}
}
