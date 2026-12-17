#!/usr/bin/env python3
"""Live third-party API sanity checks (`make test-api-sanity`); endpoints may rate-limit."""
import json
import os
import sys
import urllib.parse
import urllib.request


def fetch_json(url, user_agent, *, error_url=None, redact_error=False):
    req = urllib.request.Request(
        url, headers={"User-Agent": user_agent, "Accept": "application/json"}
    )
    try:
        with urllib.request.urlopen(req, timeout=20) as response:
            return json.loads(response.read().decode("utf-8"))
    except Exception as e:
        detail = type(e).__name__ if redact_error else str(e)
        print(f"Error fetching {error_url or url}: {detail}")
        sys.exit(1)


def omdb_request_url(api_key):
    query = urllib.parse.urlencode({"i": "tt3896198", "apikey": api_key})
    return f"https://www.omdbapi.com/?{query}"


def main():
    imdb_search_data = fetch_json(
        "https://v3.sg.media-imdb.com/suggestion/t/the%20last%20of%20us.json",
        "Mozilla/0.0 (X11; Linux x86_64)",
    )
    assert "d" in imdb_search_data and len(imdb_search_data["d"]) > 0, "IMDb Search: Missing 'd' array"
    first_hit = imdb_search_data["d"][0]
    assert str(first_hit.get("id", "")).startswith("tt"), "IMDb Search: ID doesn't start with 'tt'"
    assert "l" in first_hit, "IMDb Search: Missing title 'l'"
    assert "q" in first_hit or "qid" in first_hit, "IMDb Search: Missing type 'q'/'qid'"
    assert "i" in first_hit and "imageUrl" in first_hit["i"], "IMDb Search: Missing poster 'imageUrl'"
    print("✓ IMDb Title Search API OK")

    imdb_id_data = fetch_json(
        "https://v3.sg.media-imdb.com/suggestion/t/tt7000006.json",
        "Mozilla/0.0 (X11; Linux x86_64)",
    )
    assert "d" in imdb_id_data and len(imdb_id_data["d"]) > 0, "IMDb ID: Missing 'd' array"
    match = next((item for item in imdb_id_data["d"] if str(item.get("id", "")).lower() == "tt7000006"), None)
    assert match is not None, "IMDb ID: Target tt7000006 not found in suggestions"
    assert "l" in match, "IMDb ID: Missing title 'l'"
    assert "q" in match or "qid" in match, "IMDb ID: Missing type 'q'/'qid'"
    assert "i" in match and "imageUrl" in match["i"], "IMDb ID: Missing poster image"
    print("✓ IMDb Direct ID Lookup API OK")

    tvmaze_lookup_data = fetch_json(
        "https://api.tvmaze.com/lookup/shows?imdb=tt7000006", "mymedia/1.0"
    )
    assert "id" in tvmaze_lookup_data and tvmaze_lookup_data["id"] == 82, "TVmaze Lookup: Unexpected ID"
    assert "name" in tvmaze_lookup_data, "TVmaze Lookup: Missing 'name'"
    assert "status" in tvmaze_lookup_data, "TVmaze Lookup: Missing 'status'"
    assert "genres" in tvmaze_lookup_data and isinstance(tvmaze_lookup_data["genres"], list), "TVmaze Lookup: Missing genres"
    assert "image" in tvmaze_lookup_data and ("original" in tvmaze_lookup_data["image"] or "medium" in tvmaze_lookup_data["image"]), "TVmaze Lookup: Missing image"
    print("✓ TVmaze Lookup by IMDb ID OK")

    tvmaze_details_data = fetch_json(
        "https://api.tvmaze.com/shows/82?embed[]=seasons&embed[]=previousepisode",
        "mymedia/1.0",
    )
    assert tvmaze_details_data.get("id") == 82, "TVmaze Details: Missing or incorrect 'id'"
    assert "status" in tvmaze_details_data, "TVmaze Details: Missing 'status'"
    assert "genres" in tvmaze_details_data and len(tvmaze_details_data["genres"]) > 0, "TVmaze Details: Missing genres"
    assert "summary" in tvmaze_details_data and isinstance(tvmaze_details_data["summary"], str), "TVmaze Details: Missing 'summary'"
    assert "_embedded" in tvmaze_details_data, "TVmaze Details: Missing '_embedded'"
    embedded = tvmaze_details_data["_embedded"]
    assert "seasons" in embedded and len(embedded["seasons"]) > 0, "TVmaze Details: Missing embedded seasons"
    first_season = embedded["seasons"][0]
    assert "number" in first_season, "TVmaze Details: Season missing 'number'"
    assert "premiereDate" in first_season, "TVmaze Details: Season missing 'premiereDate'"
    assert "previousepisode" in embedded and isinstance(embedded["previousepisode"], dict), "TVmaze Details: Missing 'previousepisode'"
    assert "airdate" in embedded["previousepisode"], "TVmaze Details: previousepisode missing 'airdate'"
    print("✓ TVmaze Details with Embedded Seasons & Episode OK")

    omdb_key = os.environ.get("OMDB_API_KEY", "").strip()
    if not omdb_key:
        # The watchlistd owns the OMDb key; no copy lives here.
        print("! OMDb: skipped, set OMDB_API_KEY to check it")
    else:
        omdb_data = fetch_json(
            omdb_request_url(omdb_key),
            "mymedia/1.0",
            error_url="https://www.omdbapi.com/",
            redact_error=True,
        )
        assert omdb_data.get("Response") == "True", "OMDb API: Response not True"
        assert "Plot" in omdb_data and len(omdb_data["Plot"]) > 0, "OMDb API: Missing or empty 'Plot'"
        assert omdb_data.get("Title") == "Guardians of the Galaxy: Vol. 2", "OMDb API: Unexpected title"
        assert omdb_data.get("Type") == "movie", "OMDb API: Expected type 'movie'"
        # Movie tags are derived from Genre: an empty list yields no tags.
        genre = omdb_data.get("Genre")
        assert isinstance(genre, str) and genre.strip() not in ("", "N/A"), (
            "OMDb API: Missing or empty 'Genre'"
        )
        print("✓ OMDb Title / Movie Details (incl. Genre) API OK")

    sg_search_data = fetch_json(
        "https://seriesgraph.com/api/shows/search?searchTerm=Game+of+Thrones",
        "Mozilla/5.0 (X11; Linux x86_64) mymedia/1.0",
    )
    assert "results" in sg_search_data and len(sg_search_data["results"]) > 0, (
        "SeriesGraph Search: Missing results"
    )
    got = next(
        (r for r in sg_search_data["results"] if r.get("name") == "Example Series B"),
        None,
    )
    assert got is not None, "SeriesGraph Search: Could not find 'Example Series B'"
    assert "id" in got, "SeriesGraph Search: Missing 'id'"
    assert "original_name" in got, "SeriesGraph Search: Missing 'original_name'"
    assert "popularity" in got, "SeriesGraph Search: Missing 'popularity'"
    print("✓ SeriesGraph Search API OK")

    sg_ratings_data = fetch_json(
        "https://seriesgraph.com/api/shows/1399/season-ratings",
        "Mozilla/5.0 (X11; Linux x86_64) mymedia/1.0",
    )
    assert isinstance(sg_ratings_data, list) and len(sg_ratings_data) > 0, (
        "SeriesGraph Ratings: Should return array of seasons"
    )
    season1 = sg_ratings_data[0]
    assert "season_number" in season1, "SeriesGraph Ratings: Missing 'season_number'"
    assert "episodes" in season1 and len(season1["episodes"]) > 0, (
        "SeriesGraph Ratings: Missing 'episodes'"
    )
    ep1 = season1["episodes"][0]
    assert "episode_number" in ep1, "SeriesGraph Ratings: Missing 'episode_number'"
    assert "imdb_rating" in ep1 or "vote_average" in ep1, (
        "SeriesGraph Ratings: Missing rating fields"
    )
    assert "air_date" in ep1, "SeriesGraph Ratings: Missing 'air_date'"
    assert "tconst" in ep1 and str(ep1["tconst"]).startswith("tt"), (
        "SeriesGraph Ratings: Missing or invalid 'tconst'"
    )
    assert "overview" in ep1, "SeriesGraph Ratings: Missing 'overview' field"
    print("✓ SeriesGraph Ratings API OK")

    anilist_url = "https://graphql.anilist.co"

    search_query = {
        "query": """
        query ($search: String) {
            Page(perPage: 5) {
                media(search: $search, type: ANIME, sort: POPULARITY_DESC) {
                    id
                    idMal
                    siteUrl
                    title {
                        romaji
                        english
                    }
                }
                pageInfo {
                    hasNextPage
                }
            }
        }
        """,
        "variables": {"search": "Example Series F"}
    }
    search_req = urllib.request.Request(
        anilist_url,
        data=json.dumps(search_query).encode("utf-8"),
        headers={
            "User-Agent": "mymedia/1.0",
            "Content-Type": "application/json",
            "Accept": "application/json"
        }
    )
    try:
        with urllib.request.urlopen(search_req, timeout=20) as response:
            search_data = json.loads(response.read().decode("utf-8"))
            assert "data" in search_data and "Page" in search_data["data"], "AniList Search: Missing Page"
            media_list = search_data["data"]["Page"]["media"]
            assert isinstance(media_list, list) and len(media_list) > 0, "AniList Search: Empty media list"
            target_id = media_list[0]["id"]
            assert isinstance(target_id, int) and target_id > 0, "AniList Search: Missing id"
            assert "idMal" in media_list[0], "AniList Search: Missing idMal"
            assert "title" in media_list[0], "AniList Search: Missing title"
            print("✓ AniList GraphQL Search Anime API OK")
    except Exception as e:
        print(f"Error fetching AniList Search API: {e}")
        sys.exit(1)

    watch_order_query = {
        "query": """
        query ($id: Int) {
            Media(id: $id, type: ANIME) {
                id
                relations {
                    edges {
                        relationType(version: 3)
                        node {
                            id
                            idMal
                            title { romaji english }
                            format
                            episodes
                            status
                            startDate { year month day }
                            coverImage { large medium }
                        }
                    }
                }
            }
        }
        """,
        "variables": {"id": target_id},
    }
    watch_order_req = urllib.request.Request(
        anilist_url,
        data=json.dumps(watch_order_query).encode("utf-8"),
        headers={
            "User-Agent": "mymedia/1.0",
            "Content-Type": "application/json",
            "Accept": "application/json",
        },
    )
    try:
        with urllib.request.urlopen(watch_order_req, timeout=20) as response:
            watch_order_data = json.loads(response.read().decode("utf-8"))
            media_obj = watch_order_data.get("data", {}).get("Media")
            assert isinstance(media_obj, dict), "AniList Watch Order: Missing Media"
            assert media_obj.get("id") == target_id, "AniList Watch Order: Media ID mismatch"
            edges = media_obj.get("relations", {}).get("edges")
            assert isinstance(edges, list), "AniList Watch Order: Missing relation edges"
            relation_kinds = {
                "PREQUEL",
                "SEQUEL",
                "ADAPTATION",
                "PARENT",
                "SIDE_STORY",
                "SPIN_OFF",
                "ALTERNATIVE",
                "SUMMARY",
                "COMPILATION",
                "CONTAINS",
                "SOURCE",
                "CHARACTER",
                "SAME_UNIVERSE",
                "OTHER",
            }
            for edge in edges:
                assert edge.get("relationType") in relation_kinds, (
                    "AniList Watch Order: Unknown relation type"
                )
                related = edge.get("node")
                assert isinstance(related, dict), "AniList Watch Order: Missing related node"
                assert isinstance(related.get("id"), int) and related["id"] > 0, (
                    "AniList Watch Order: Invalid related media ID"
                )
                assert "title" in related and "format" in related, (
                    "AniList Watch Order: Missing related media title/format"
                )
            print("✓ AniList GraphQL Watch Order Relations API OK")
    except Exception as e:
        print(f"Error fetching AniList Watch Order API: {e}")
        sys.exit(1)

    recs_query = {
        "query": """
        query ($id: Int) {
            Media(id: $id) {
                id
                recommendations(perPage: 15, sort: [RATING_DESC]) {
                    nodes {
                        rating
                        mediaRecommendation {
                            id
                            idMal
                            siteUrl
                            title {
                                romaji
                                english
                            }
                            coverImage {
                                large
                                medium
                            }
                            averageScore
                            format
                            genres
                        }
                    }
                }
            }
        }
        """,
        "variables": {"id": target_id}
    }
    recs_req = urllib.request.Request(
        anilist_url,
        data=json.dumps(recs_query).encode("utf-8"),
        headers={
            "User-Agent": "mymedia/1.0",
            "Content-Type": "application/json",
            "Accept": "application/json"
        }
    )
    try:
        with urllib.request.urlopen(recs_req, timeout=20) as response:
            recs_data = json.loads(response.read().decode("utf-8"))
            assert "data" in recs_data and "Media" in recs_data["data"], "AniList Recs: Missing Media"
            media_obj = recs_data["data"]["Media"]
            assert media_obj.get("id") == target_id, "AniList Recs: Media ID mismatch"
            nodes = media_obj["recommendations"]["nodes"]
            assert isinstance(nodes, list), "AniList Recs: nodes is not list"
            if len(nodes) > 0:  # recs can legitimately be empty; only validate shape if present
                rec = nodes[0]["mediaRecommendation"]
                assert "id" in rec and rec["id"] > 0, "AniList Recs: Missing id"
                assert "coverImage" in rec and ("large" in rec["coverImage"] or "medium" in rec["coverImage"]), "AniList Recs: Missing coverImage"
                assert "averageScore" in rec, "AniList Recs: Missing averageScore"
                assert "genres" in rec and isinstance(rec["genres"], list), "AniList Recs: Missing genres"
            print("✓ AniList GraphQL Recommendations API OK")
    except Exception as e:
        print(f"Error fetching AniList Recommendations API: {e}")
        sys.exit(1)

    openlibrary_data = fetch_json(
        "https://openlibrary.org/search.json"
        "?q=Los+Caminantes&limit=1"
        "&fields=key,title,author_name,first_publish_year,cover_i,number_of_pages_median",
        "mymedia/2.0",
    )
    docs = openlibrary_data.get("docs", [])
    assert isinstance(docs, list) and len(docs) > 0, "OpenLibrary: Missing docs"
    book = docs[0]
    assert str(book.get("key", "")).startswith("/works/"), "OpenLibrary: key is not a work id"
    assert "title" in book and book["title"], "OpenLibrary: Missing title"
    assert "author_name" in book and len(book["author_name"]) > 0, "OpenLibrary: Missing author_name"
    print("✓ OpenLibrary Book Search API OK")

    reading_query = {
        "query": (
            "query ($search: String, $formats: [MediaFormat]) {\n"
            "  Page(perPage: 3) {\n"
            "    media(search: $search, type: MANGA, format_in: $formats, sort: POPULARITY_DESC) {\n"
            "      id\n      format\n      chapters\n      volumes\n"
            "      title { romaji english }\n"
            "      coverImage { large }\n      genres\n    }\n  }\n}\n"
        ),
        "variables": {"search": "Example Novel X", "formats": ["MANGA", "ONE_SHOT"]},
    }
    reading_req = urllib.request.Request(
        anilist_url,
        data=json.dumps(reading_query).encode("utf-8"),
        headers={
            "User-Agent": "mymedia/2.0",
            "Content-Type": "application/json",
            "Accept": "application/json",
        },
    )
    try:
        with urllib.request.urlopen(reading_req, timeout=20) as response:
            reading_data = json.loads(response.read().decode("utf-8"))
            media = reading_data.get("data", {}).get("Page", {}).get("media", [])
            assert isinstance(media, list) and len(media) > 0, "AniList Manga: Missing media"
            first = media[0]
            assert first.get("id", 0) > 0, "AniList Manga: Missing id"
            assert "title" in first, "AniList Manga: Missing title"
            assert "coverImage" in first, "AniList Manga: Missing coverImage"
            assert "chapters" in first or "volumes" in first, "AniList Manga: Missing chapters/volumes"
            print("✓ AniList Manga Search API OK")
    except Exception as e:
        print(f"Error fetching AniList Manga search: {e}")
        sys.exit(1)

    print("All API sanity checks passed successfully.")


if __name__ == "__main__":
    main()
