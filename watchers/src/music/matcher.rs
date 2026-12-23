use super::MatchCandidate;
use rusqlite::{params, params_from_iter, Connection, OptionalExtension};
use std::error::Error;

type Result<T> = std::result::Result<T, Box<dyn Error + Send + Sync>>;

const MAX_PROBES: usize = 128;

pub(super) fn index_track(conn: &Connection, id: &str) -> Result<()> {
    if let Some(key) = id.strip_prefix("spotify:") {
        let Some((raw_title, raw_artists)) = key.split_once("::") else {
            return Ok(());
        };
        let title = clean_str(raw_title);
        if title.is_empty() {
            return Ok(());
        }
        conn.execute(
            "INSERT INTO spotify_tracks(track_id, title, artists) VALUES (?1, ?2, ?3)
             ON CONFLICT(track_id) DO UPDATE SET title=excluded.title, artists=excluded.artists",
            params![id, title, raw_artists],
        )?;
        return Ok(());
    }

    let segments = id
        .split('?')
        .next()
        .unwrap_or_default()
        .split('/')
        .filter(|part| !part.is_empty());
    let mut segments = segments.take(2);
    let user = segments.next().map(clean_str).unwrap_or_default();
    let track = segments.next().map(clean_str).unwrap_or_default();
    if track.is_empty() {
        return Ok(());
    }
    conn.execute(
        "INSERT INTO soundcloud_tracks(track_id, user, track) VALUES (?1, ?2, ?3)
         ON CONFLICT(track_id) DO UPDATE SET user=excluded.user, track=excluded.track",
        params![id, user, track],
    )?;
    conn.execute("DELETE FROM soundcloud_suffixes WHERE track_id=?1", [id])?;
    for suffix in suffixes(&track) {
        conn.execute(
            "INSERT OR IGNORE INTO soundcloud_suffixes(track_id, suffix) VALUES (?1, ?2)",
            params![id, suffix],
        )?;
    }
    Ok(())
}

pub(super) fn soundcloud_played(conn: &Connection, candidate: &MatchCandidate) -> Result<bool> {
    let Some(raw_id) = candidate.track_id.as_deref() else {
        return Err("SoundCloud match candidate is missing its track identifier".into());
    };
    let id = normalize_track_id(raw_id);
    if exists(conn, "SELECT 1 FROM played WHERE track_id=?1", &id)? {
        return Ok(true);
    }

    let segments = id
        .split('/')
        .filter(|part| !part.is_empty())
        .collect::<Vec<_>>();
    let user_slug = segments
        .first()
        .map(|part| clean_str(part))
        .unwrap_or_default();
    let track_slug = segments
        .get(1)
        .map(|part| clean_str(part))
        .unwrap_or_default();
    let title = strip_noise(candidate.title.as_deref().unwrap_or_default());
    let user = clean_str(candidate.user.as_deref().unwrap_or_default());
    let combined = format!("{user} {user_slug} {title} {track_slug}");

    let mut probes = suffixes(&track_slug);
    probes.extend(suffixes(&title));
    probes.sort();
    probes.dedup();
    probes.truncate(MAX_PROBES);
    if probes.is_empty() {
        return Ok(false);
    }

    let placeholders = std::iter::repeat_n("?", probes.len())
        .collect::<Vec<_>>()
        .join(",");
    let sql = format!("SELECT title, artists FROM spotify_tracks WHERE title IN ({placeholders})");
    let mut statement = conn.prepare(&sql)?;
    let rows = statement.query_map(params_from_iter(probes.iter()), |row| {
        Ok((row.get::<_, String>(0)?, row.get::<_, String>(1)?))
    })?;
    for row in rows {
        let (stored_title, stored_artists) = row?;
        let exact_title = stored_title == track_slug || stored_title == title;
        let fuzzy_suffix = stored_title.chars().count() >= 3
            && (track_slug.ends_with(&format!(" {stored_title}"))
                || title.ends_with(&format!(" {stored_title}")));
        if (exact_title || fuzzy_suffix) && artists_contained(&stored_artists, &combined) {
            return Ok(true);
        }
    }
    Ok(false)
}

pub(super) fn spotify_played(conn: &Connection, candidate: &MatchCandidate) -> Result<bool> {
    let title_raw = candidate.title.as_deref().unwrap_or_default().trim();
    let artist_raw = candidate.artist.as_deref().unwrap_or_default().trim();
    if title_raw.is_empty() {
        return Ok(false);
    }
    let direct = format!(
        "spotify:{}::{}",
        title_raw.to_lowercase(),
        artist_raw.to_lowercase()
    );
    if exists(conn, "SELECT 1 FROM played WHERE track_id=?1", &direct)? {
        return Ok(true);
    }

    let title = clean_str(title_raw);
    let artists = artist_raw
        .split(',')
        .map(clean_str)
        .filter(|artist| !artist.is_empty())
        .collect::<Vec<_>>();
    if !title.is_empty() {
        let mut statement =
            conn.prepare_cached("SELECT artists FROM spotify_tracks WHERE title=?1")?;
        let rows = statement.query_map([&title], |row| row.get::<_, String>(0))?;
        for row in rows {
            let stored_artists = row?;
            if artist_lists_match(&stored_artists, &artists) {
                return Ok(true);
            }
        }

        let mut statement = conn.prepare_cached(
            "SELECT DISTINCT s.user, s.track
             FROM soundcloud_suffixes x
             JOIN soundcloud_tracks s ON s.track_id=x.track_id
             WHERE x.suffix=?1",
        )?;
        let rows = statement.query_map([&title], |row| {
            Ok((row.get::<_, String>(0)?, row.get::<_, String>(1)?))
        })?;
        for row in rows {
            let (user, track) = row?;
            if artists.is_empty()
                || artists
                    .iter()
                    .any(|artist| user.contains(artist) || track.contains(artist))
            {
                return Ok(true);
            }
        }
    }
    Ok(false)
}

fn exists(conn: &Connection, sql: &str, value: &str) -> Result<bool> {
    Ok(conn
        .query_row(sql, [value], |_| Ok(()))
        .optional()?
        .is_some())
}

fn normalize_track_id(id: &str) -> String {
    if id.starts_with("spotify:") {
        id.to_string()
    } else {
        id.split('?').next().unwrap_or_default().to_string()
    }
}

fn clean_str(raw: &str) -> String {
    let mut out = String::with_capacity(raw.len());
    let mut space = true;
    for ch in raw.chars() {
        if ch.is_ascii_alphanumeric() {
            out.push(ch.to_ascii_lowercase());
            space = false;
        } else if !space {
            out.push(' ');
            space = true;
        }
    }
    out.trim().to_string()
}

fn strip_noise(raw: &str) -> String {
    let lower = raw.to_lowercase();
    let words = lower.split_whitespace().collect::<Vec<_>>();
    let removals: &[&[&str]] = &[
        &["official", "video"],
        &["official", "audio"],
        &["music", "video"],
        &["ncs", "release"],
        &["free", "download"],
        &["free", "dl"],
        &["out", "now"],
        &["premiere"],
    ];
    let mut kept = Vec::with_capacity(words.len());
    let mut index = 0;
    while index < words.len() {
        let removal = removals
            .iter()
            .find(|phrase| words[index..].starts_with(phrase));
        if let Some(phrase) = removal {
            index += phrase.len();
        } else {
            kept.push(words[index]);
            index += 1;
        }
    }
    clean_str(&kept.join(" "))
}

fn suffixes(normalized: &str) -> Vec<String> {
    let words = normalized.split_whitespace().collect::<Vec<_>>();
    if words.is_empty() {
        return Vec::new();
    }
    (0..words.len())
        .map(|index| words[index..].join(" "))
        .collect()
}

fn artists_contained(stored: &str, combined: &str) -> bool {
    let artists = stored
        .split(',')
        .map(clean_str)
        .filter(|artist| !artist.is_empty())
        .collect::<Vec<_>>();
    artists.is_empty() || artists.iter().any(|artist| combined.contains(artist))
}

fn artist_lists_match(stored: &str, incoming: &[String]) -> bool {
    let stored = stored
        .split(',')
        .map(clean_str)
        .filter(|artist| !artist.is_empty())
        .collect::<Vec<_>>();
    stored.is_empty()
        || incoming.is_empty()
        || stored.iter().any(|artist| incoming.contains(artist))
}
