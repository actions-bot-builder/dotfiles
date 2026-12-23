use unicode_normalization::UnicodeNormalization;

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum TypeFilter {
    All,
    File,
    Dir,
}

/// Bit contributed by a path separator.
///
/// Separators exist only between components, so a path-wide bloom built from
/// component names alone would never carry this bit. Kept in sync with
/// [`char_bit`] by `test_separator_mask_matches_char_mask`.
pub const PATH_SEPARATOR_MASK: u64 = 1u64 << 39;

/// True for a combining diacritical mark. Dropping it makes a decomposed name
/// ("nin\u{0303}o") fold like its composed form.
#[inline]
pub fn is_combining_mark(ch: char) -> bool {
    matches!(ch, '\u{0300}'..='\u{036f}' | '\u{1ab0}'..='\u{1aff}' | '\u{20d0}'..='\u{20ff}')
}

/// The unaccented Latin base of `ch` (ñ→n, á→a). Non-Latin scripts keep their
/// characters: stripping those would merge unrelated words.
#[inline]
pub fn fold_char(ch: char) -> char {
    match ch {
        'á' | 'à' | 'â' | 'ä' | 'ã' | 'å' | 'ā' | 'ă' | 'ą' | 'ǎ' | 'ǟ' | 'ǻ' => 'a',
        'ç' | 'ć' | 'č' | 'ĉ' | 'ċ' => 'c',
        'ď' | 'đ' | 'ð' => 'd',
        'é' | 'è' | 'ê' | 'ë' | 'ē' | 'ĕ' | 'ė' | 'ę' | 'ě' | 'ế' | 'ệ' | 'ǝ' => 'e',
        'ğ' | 'ĝ' | 'ġ' | 'ģ' => 'g',
        'ĥ' | 'ħ' => 'h',
        'í' | 'ì' | 'î' | 'ï' | 'ĩ' | 'ī' | 'ĭ' | 'į' | 'ı' | 'ǐ' => 'i',
        'ĵ' => 'j',
        'ķ' => 'k',
        'ĺ' | 'ļ' | 'ľ' | 'ł' | 'ŀ' => 'l',
        'ñ' | 'ń' | 'ņ' | 'ň' | 'ŉ' => 'n',
        'ó' | 'ò' | 'ô' | 'ö' | 'õ' | 'ō' | 'ŏ' | 'ő' | 'ơ' | 'ǒ' | 'ǫ' => 'o',
        'ŕ' | 'ŗ' | 'ř' => 'r',
        'ś' | 'š' | 'ş' | 'ș' | 'ŝ' => 's',
        'ß' => 's',
        'ť' | 'ţ' | 'ț' | 'ŧ' => 't',
        'ú' | 'ù' | 'û' | 'ü' | 'ũ' | 'ū' | 'ŭ' | 'ů' | 'ű' | 'ų' | 'ư' | 'ǔ' => 'u',
        'ý' | 'ÿ' | 'ŷ' => 'y',
        'ź' | 'ž' | 'ż' => 'z',
        other => other,
    }
}

/// Every lowercase spelling of `base`, including the base letter itself: the
/// source of the `fd` prefilter's accent classes.
#[inline]
pub fn accent_variants(base: char) -> Option<&'static str> {
    Some(match base {
        'a' => "aáàâäãåāăąǎǟǻ",
        'c' => "cçćčĉċ",
        'd' => "dďđð",
        'e' => "eéèêëēĕėęěếệǝ",
        'g' => "gğĝġģ",
        'h' => "hĥħ",
        'i' => "iíìîïĩīĭįıǐ",
        'j' => "jĵ",
        'k' => "kķ",
        'l' => "lĺļľłŀ",
        'n' => "nñńņňŉ",
        'o' => "oóòôöõōŏőơǒǫ",
        'r' => "rŕŗř",
        's' => "sśšşșŝß",
        't' => "tťţțŧ",
        'u' => "uúùûüũūŭůűųưǔ",
        'y' => "yýÿŷ",
        'z' => "zźžż",
        _ => return None,
    })
}

/// A regex matching `token` with its letters accented any way: "nandu" also
/// finds "ñandú". `None` when the token carries regex syntax, which is then
/// left literal.
pub fn accent_insensitive_regex(token: &str) -> Option<String> {
    if token.is_empty() {
        return None;
    }
    let mut pattern = String::with_capacity(token.len() * 8);
    let mut changed = false;
    let has_marks = token.chars().any(is_combining_mark);
    for ch in token.chars() {
        if is_combining_mark(ch) {
            continue;
        }
        if !ch.is_alphanumeric() && ch != '_' && ch != '-' {
            return None;
        }
        let lower = ch.to_lowercase().next().unwrap_or(ch);
        let base = fold_char(lower);
        match accent_variants(base) {
            Some(variants) => {
                pattern.push('[');
                pattern.push_str(variants);
                pattern.push_str("]\\p{M}*");
                changed |=
                    variants.chars().any(|variant| variant != lower) || lower != ch || has_marks;
            }
            None => pattern.push_str(&regex::escape(&lower.to_string())),
        }
    }
    changed.then_some(pattern)
}

/// `text` lowercased and diacritic-folded: the form queries and paths are
/// compared in.
pub fn fold_str(text: &str) -> String {
    let mut out = String::with_capacity(text.len());
    for ch in text.chars() {
        if is_combining_mark(ch) {
            continue;
        }
        for lower in ch.to_lowercase() {
            out.push(fold_char(lower));
        }
    }
    out
}

/// Lowercase and canonically decompose text while retaining diacritics. This
/// is used only to honor an explicitly accented filename term; ordinary
/// matching continues to use the accent-insensitive `fold_str` path.
fn fold_case_preserving_diacritics(text: &str) -> String {
    text.nfd().flat_map(char::to_lowercase).collect()
}

pub(crate) fn has_diacritics(text: &str) -> bool {
    text.nfd().any(is_combining_mark)
}

fn matches_subsequence(haystack: &str, needle: &str) -> bool {
    let mut wanted = needle.chars();
    let Some(mut next) = wanted.next() else {
        return true;
    };
    for ch in haystack.chars() {
        if ch == next {
            match wanted.next() {
                Some(ch) => next = ch,
                None => return true,
            }
        }
    }
    false
}

/// Bit for one character, in the folded (lowercase) alphabet.
///
/// 37 useful ASCII characters get their own bit; everything else is hashed
/// into the remaining 23 bits. Collisions only ever cause false positives.
#[inline]
fn char_bit(ch: char) -> u64 {
    let bit = if ch.is_ascii() {
        let lower = ch.to_ascii_lowercase();
        match lower {
            'a'..='z' => lower as u8 - b'a',
            '0'..='9' => 26 + (lower as u8 - b'0'),
            '_' => 36,
            '-' => 37,
            '.' => 38,
            '/' | '\\' => 39,
            ' ' => 40,
            _ => 41 + ((lower as u32 % 23) as u8),
        }
    } else {
        41 + ((ch as u32 % 23) as u8)
    };
    1u64 << (bit & 63)
}

/// Computes a 64-bit character-presence bitmask for cheap negative filtering.
///
/// Every character is folded to lowercase and to its unaccented base (`ñ`
/// contributes the bit of `n`). Folding is what makes the mask safe to compare
/// across the query and the candidate:
///
/// * case-insensitive matching compares folded strings, so every character that
///   takes part in a match is the folded form of a candidate character;
/// * even a case-sensitive match implies that the folded forms agree, and a
///   candidate always contributes the bits of its own folded form.
///
/// The same function must produce the mask for both the query and the
/// candidate; a candidate whose mask lacks a query bit can then be rejected
/// with a single `AND` (see [`Matcher::bloom_may_match`]).
#[inline]
pub fn compute_char_mask(text: &str) -> u64 {
    let mut mask = 0u64;
    for ch in text.chars() {
        if is_combining_mark(ch) {
            continue;
        }
        if ch.is_ascii() {
            mask |= char_bit(ch);
        } else {
            for lower in ch.to_lowercase() {
                mask |= char_bit(fold_char(lower));
            }
        }
    }
    mask
}

/// The `*_lower` fields hold the diacritic-folded, lowercased text; the
/// case-insensitive path compares those, never the raw text.
#[derive(Debug, Clone)]
enum TokenMatch {
    Slash {
        has_leading: bool,
        has_trailing: bool,
        clean: String,
        pattern: String,
        // Pre-computed lowercase representation
        clean_lower: String,
        pattern_lower: String,
    },
    Normal {
        raw: String,
        lower: String,
    },
}

#[derive(Debug, Clone)]
struct BasenameMatch {
    has_leading: bool,
    has_trailing: bool,
    clean: String,
    clean_lower: String,
}

pub struct Matcher {
    strategies: Vec<TokenMatch>,
    /// Each inner Vec holds words from a single `"..."` quoted group that must
    /// all appear in the *basename* (file/folder name) of the path.
    basename_groups: Vec<Vec<BasenameMatch>>,
    case_sensitive: bool,
    fuzzy: bool,
    fuzzy_q_chars: Vec<char>,
    /// Required basename extensions, lowercase and without the leading dot.
    extensions: Vec<String>,
    /// Accented filename terms retain the explicitly typed spelling, in the
    /// same path or basename scope as their parsed query term.
    accented_path_terms: Vec<String>,
    accented_basename_terms: Vec<String>,
    /// Union of the character masks required by every token/group word.
    query_mask: u64,
}

impl Matcher {
    pub fn new(
        _query_str: &str,
        tokens: Vec<String>,
        basename_groups: Vec<Vec<String>>,
        fuzzy: bool,
        case_sensitive: bool,
    ) -> Self {
        let tokens: Vec<String> = tokens
            .iter()
            .map(|token| crate::path_identity::encode_text(token))
            .collect();
        let basename_groups: Vec<Vec<String>> = basename_groups
            .iter()
            .map(|group| {
                group
                    .iter()
                    .map(|word| crate::path_identity::encode_text(word))
                    .collect()
            })
            .collect();
        let mut query_mask = 0u64;
        for token in &tokens {
            query_mask |= compute_char_mask(token);
        }
        for group in &basename_groups {
            for word in group {
                query_mask |= compute_char_mask(word);
            }
        }

        let mut strategies = Vec::with_capacity(tokens.len());
        let mut accented_path_terms = Vec::new();

        for token in &tokens {
            let has_leading = token.starts_with('/');
            let has_trailing = token.ends_with('/');
            let mut clean = token.as_str();
            if has_leading {
                clean = &clean[1..];
            }
            if has_trailing && !clean.is_empty() {
                clean = &clean[..clean.len() - 1];
            }
            if has_diacritics(clean) {
                accented_path_terms.push(fold_case_preserving_diacritics(clean));
            }

            if (has_leading || has_trailing) && !clean.contains('/') && !clean.is_empty() {
                let pattern = if has_leading && has_trailing {
                    format!("/{}/", clean)
                } else if has_leading {
                    format!("/{}", clean)
                } else {
                    format!("{}/", clean)
                };
                strategies.push(TokenMatch::Slash {
                    has_leading,
                    has_trailing,
                    clean: clean.to_string(),
                    pattern: pattern.clone(),
                    clean_lower: fold_str(clean),
                    pattern_lower: fold_str(&pattern),
                });
            } else {
                strategies.push(TokenMatch::Normal {
                    raw: token.clone(),
                    lower: fold_str(token),
                });
            }
        }

        let fuzzy_q_chars = if fuzzy {
            tokens
                .join(" ")
                .chars()
                .flat_map(|c| {
                    if case_sensitive {
                        vec![c]
                    } else {
                        if is_combining_mark(c) {
                            return Vec::new();
                        }
                        c.to_lowercase().map(fold_char).collect()
                    }
                })
                .collect()
        } else {
            Vec::new()
        };

        let mut accented_basename_terms = Vec::new();
        let basename_groups: Vec<Vec<BasenameMatch>> = basename_groups
            .into_iter()
            .map(|group| {
                group
                    .into_iter()
                    .map(|word| {
                        let has_leading = word.starts_with('/');
                        let has_trailing = word.ends_with('/');
                        let mut clean = word.as_str();
                        if has_leading {
                            clean = &clean[1..];
                        }
                        if has_trailing && !clean.is_empty() {
                            clean = &clean[..clean.len() - 1];
                        }
                        if has_diacritics(clean) {
                            accented_basename_terms.push(fold_case_preserving_diacritics(clean));
                        }
                        BasenameMatch {
                            has_leading,
                            has_trailing,
                            clean: clean.to_string(),
                            clean_lower: fold_str(clean),
                        }
                    })
                    .collect()
            })
            .collect();

        Self {
            strategies,
            basename_groups,
            case_sensitive,
            fuzzy,
            fuzzy_q_chars,
            extensions: Vec::new(),
            accented_path_terms,
            accented_basename_terms,
            query_mask,
        }
    }

    /// Restrict matches to basenames ending in one of `extensions`
    /// (case-insensitive, with or without a leading dot).
    pub fn with_extensions(mut self, extensions: &[String]) -> Self {
        self.extensions = extensions
            .iter()
            .map(|ext| {
                crate::path_identity::encode_text(
                    &ext.trim().trim_start_matches('.').to_lowercase(),
                )
            })
            .filter(|ext| !ext.is_empty())
            .collect();
        self
    }

    #[inline]
    fn extension_matches(&self, basename: &str) -> bool {
        let Some((stem, ext)) = basename.rsplit_once('.') else {
            return false;
        };
        // `.bashrc` is a name, not an extension.
        if stem.is_empty() {
            return false;
        }
        self.extensions.iter().any(|wanted| {
            if has_diacritics(wanted) {
                fold_case_preserving_diacritics(ext) == fold_case_preserving_diacritics(wanted)
            } else {
                ext.eq_ignore_ascii_case(wanted)
            }
        })
    }

    /// Whether an accent-aware parsed term needs the original path bytes. The
    /// arena normally supplies a folded path for fast case-insensitive search.
    #[inline]
    pub fn requires_original_path(&self) -> bool {
        !self.accented_path_terms.is_empty()
            || !self.accented_basename_terms.is_empty()
            || self.extensions.iter().any(|ext| has_diacritics(ext))
    }

    /// Mask of every character the query requires. A candidate whose bloom
    /// lacks any of these bits cannot possibly match.
    #[inline]
    pub fn query_mask(&self) -> u64 {
        self.query_mask
    }

    /// True when [`Matcher::matches`] accepts every input (empty query), so
    /// callers can skip building the text at all.
    #[inline]
    pub fn is_match_all(&self) -> bool {
        self.strategies.is_empty() && self.basename_groups.is_empty() && self.extensions.is_empty()
    }

    /// Cheap, lossless prefilter for callers that keep a character bloom.
    #[inline]
    pub fn bloom_may_match(&self, bloom: u64) -> bool {
        (bloom & self.query_mask) == self.query_mask
    }

    #[inline]
    fn ascii_case_insensitive_contains(haystack: &str, needle: &str) -> bool {
        if needle.is_empty() {
            return true;
        }
        if haystack.len() < needle.len() {
            return false;
        }
        let first_byte = needle.as_bytes()[0];
        let first_upper = first_byte.to_ascii_uppercase();
        let first_lower = first_byte.to_ascii_lowercase();

        let haystack_bytes = haystack.as_bytes();
        let needle_bytes = needle.as_bytes();
        let needle_len = needle_bytes.len();

        // Use memchr2 to find candidate positions for the first byte (SIMD-accelerated).
        let finder = memchr::memchr2_iter(first_lower, first_upper, haystack_bytes);
        let end = haystack_bytes.len() - needle_len;
        for i in finder {
            if i > end {
                break;
            }
            let mut matched = true;
            for j in 1..needle_len {
                let hb = haystack_bytes[i + j];
                let nb = needle_bytes[j];
                if hb != nb && !hb.eq_ignore_ascii_case(&nb) {
                    matched = false;
                    break;
                }
            }
            if matched {
                return true;
            }
        }
        false
    }

    #[inline]
    fn ascii_case_insensitive_starts_with(haystack: &str, needle: &str) -> bool {
        if haystack.len() < needle.len() {
            return false;
        }
        let hb = &haystack.as_bytes()[..needle.len()];
        let nb = needle.as_bytes();
        hb.eq_ignore_ascii_case(nb)
    }

    #[inline]
    fn ascii_case_insensitive_ends_with(haystack: &str, needle: &str) -> bool {
        if haystack.len() < needle.len() {
            return false;
        }
        let hb = &haystack.as_bytes()[haystack.len() - needle.len()..];
        let nb = needle.as_bytes();
        hb.eq_ignore_ascii_case(nb)
    }

    #[inline]
    fn ascii_case_insensitive_equals(a: &str, b: &str) -> bool {
        a.as_bytes().eq_ignore_ascii_case(b.as_bytes())
    }

    pub fn matches(&self, text: &str) -> bool {
        if !self.extensions.is_empty() && !self.extension_matches(extract_basename(text)) {
            return false;
        }

        if !self.accented_path_terms.is_empty() {
            let folded = fold_case_preserving_diacritics(text);
            for term in &self.accented_path_terms {
                let matches = if self.fuzzy {
                    matches_subsequence(&folded, term)
                } else {
                    folded.contains(term)
                };
                if !matches {
                    return false;
                }
            }
        }
        if !self.accented_basename_terms.is_empty() {
            let folded = fold_case_preserving_diacritics(extract_basename(text));
            for term in &self.accented_basename_terms {
                let matches = if self.fuzzy {
                    matches_subsequence(&folded, term)
                } else {
                    folded.contains(term)
                };
                if !matches {
                    return false;
                }
            }
        }

        if self.strategies.is_empty() && self.basename_groups.is_empty() {
            return true;
        }

        // Check path-wide strategies first
        if !self.strategies.is_empty() && !self.matches_path_strategies(text) {
            return false;
        }

        // Check basename groups: each quoted group's words must all appear in the basename
        if !self.basename_groups.is_empty() {
            let basename = extract_basename(text);
            if !self.matches_basename(basename) {
                return false;
            }
        }

        true
    }

    #[inline]
    fn matches_path_strategies(&self, text: &str) -> bool {
        // Fast path for ASCII texts when not in fuzzy mode
        if text.is_ascii() && !self.fuzzy {
            for strategy in &self.strategies {
                match strategy {
                    TokenMatch::Slash {
                        has_leading,
                        has_trailing,
                        clean,
                        pattern,
                        clean_lower,
                        pattern_lower,
                    } => {
                        let matched = if self.case_sensitive {
                            // Exact (case-sensitive) comparisons for ASCII
                            if *has_leading && *has_trailing {
                                let pat_no_trail = &pattern[..pattern.len() - 1];
                                text.contains(pattern.as_str())
                                    || text.ends_with(pat_no_trail)
                                    || text == clean.as_str()
                            } else if *has_leading {
                                text.starts_with(clean.as_str()) || text.contains(pattern.as_str())
                            } else {
                                text.contains(pattern.as_str()) || text.ends_with(clean.as_str())
                            }
                        } else {
                            // Case-insensitive with memchr-accelerated helpers;
                            // the folded patterns keep accents interchangeable.
                            if *has_leading && *has_trailing {
                                let pat_no_trail = &pattern_lower[..pattern_lower.len() - 1];
                                Self::ascii_case_insensitive_contains(text, pattern_lower)
                                    || Self::ascii_case_insensitive_ends_with(text, pat_no_trail)
                                    || Self::ascii_case_insensitive_equals(text, clean_lower)
                            } else if *has_leading {
                                Self::ascii_case_insensitive_starts_with(text, clean_lower)
                                    || Self::ascii_case_insensitive_contains(text, pattern_lower)
                            } else {
                                Self::ascii_case_insensitive_contains(text, pattern_lower)
                                    || Self::ascii_case_insensitive_ends_with(text, clean_lower)
                            }
                        };
                        if !matched {
                            return false;
                        }
                    }
                    TokenMatch::Normal { raw, lower } => {
                        let matched = if self.case_sensitive {
                            text.contains(raw.as_str())
                        } else {
                            Self::ascii_case_insensitive_contains(text, lower)
                        };
                        if !matched {
                            return false;
                        }
                    }
                }
            }
            return true;
        }

        // ASCII fuzzy fast path: avoid to_lowercase() allocation.
        if text.is_ascii() && self.fuzzy {
            let text_bytes = text.as_bytes();
            let mut qi = 0;
            for &b in text_bytes {
                if qi >= self.fuzzy_q_chars.len() {
                    break;
                }
                let ch = if self.case_sensitive {
                    b as char
                } else {
                    b.to_ascii_lowercase() as char
                };
                if ch == self.fuzzy_q_chars[qi] {
                    qi += 1;
                }
            }
            return qi >= self.fuzzy_q_chars.len();
        }

        let t_owned: String;
        let t = if self.case_sensitive {
            text
        } else {
            t_owned = fold_str(text);
            t_owned.as_str()
        };

        if self.fuzzy {
            let mut qi = 0;
            for ch in t.chars() {
                if qi >= self.fuzzy_q_chars.len() {
                    break;
                }
                if ch == self.fuzzy_q_chars[qi] {
                    qi += 1;
                }
            }
            return qi >= self.fuzzy_q_chars.len();
        }

        for strategy in &self.strategies {
            match strategy {
                TokenMatch::Slash {
                    has_leading,
                    has_trailing,
                    clean,
                    pattern,
                    clean_lower,
                    pattern_lower,
                } => {
                    let (c, p) = if self.case_sensitive {
                        (clean.as_str(), pattern.as_str())
                    } else {
                        (clean_lower.as_str(), pattern_lower.as_str())
                    };

                    let matched = if *has_leading && *has_trailing {
                        let pat_no_trail = &p[..p.len() - 1];
                        t.contains(p) || t.ends_with(pat_no_trail) || t == c
                    } else if *has_leading {
                        t.starts_with(c) || t.contains(p)
                    } else {
                        t.contains(p) || t.ends_with(c)
                    };
                    if !matched {
                        return false;
                    }
                }
                TokenMatch::Normal { raw, lower } => {
                    let pat = if self.case_sensitive { raw } else { lower };
                    if !t.contains(pat) {
                        return false;
                    }
                }
            }
        }
        true
    }

    #[inline]
    fn matches_basename(&self, basename: &str) -> bool {
        if basename.is_ascii() && !self.case_sensitive {
            // Fast ASCII path for basename matching
            for group in &self.basename_groups {
                for bm in group {
                    let clean = &bm.clean_lower;
                    let matched = if bm.has_leading && bm.has_trailing {
                        Self::ascii_case_insensitive_equals(basename, clean)
                    } else if bm.has_leading {
                        Self::ascii_case_insensitive_starts_with(basename, clean)
                    } else if bm.has_trailing {
                        Self::ascii_case_insensitive_ends_with(basename, clean)
                    } else {
                        Self::ascii_case_insensitive_contains(basename, clean)
                    };
                    if !matched {
                        return false;
                    }
                }
            }
            return true;
        }

        let b_owned: String;
        let b = if self.case_sensitive {
            basename
        } else {
            b_owned = fold_str(basename);
            b_owned.as_str()
        };

        for group in &self.basename_groups {
            for bm in group {
                let clean_pat = if self.case_sensitive {
                    &bm.clean
                } else {
                    &bm.clean_lower
                };

                let matched = if bm.has_leading && bm.has_trailing {
                    b == clean_pat
                } else if bm.has_leading {
                    b.starts_with(clean_pat)
                } else if bm.has_trailing {
                    b.ends_with(clean_pat)
                } else {
                    b.contains(clean_pat)
                };
                if !matched {
                    return false;
                }
            }
        }
        true
    }
}

/// Extract the basename (last path component) from a path string.
/// Uses byte scanning for performance — avoids allocations.
#[inline]
pub fn extract_basename(path: &str) -> &str {
    let mut end = path.len();
    while end > 0 && path.as_bytes()[end - 1] == b'/' {
        end -= 1;
    }
    if end == 0 {
        return "";
    }
    let sub = &path[..end];
    match sub.rfind('/') {
        Some(pos) => &sub[pos + 1..],
        None => sub,
    }
}

#[derive(Debug, Clone)]
pub struct ParsedQuery {
    pub tokens: Vec<String>,
    /// Groups of words from quoted `"..."` strings that must match the basename.
    pub basename_groups: Vec<Vec<String>>,
    /// Required basename extensions from `ext:png,jpg` (lowercase, no dot).
    pub extensions: Vec<String>,
    pub content_pattern: Option<String>,
    pub type_filter: TypeFilter,
    pub raw_query: String,
}

pub fn parse_query(query: &str) -> ParsedQuery {
    let mut content_pattern = None;
    let mut type_filter = TypeFilter::All;
    let mut extensions: Vec<String> = Vec::new();
    let mut search_tokens = Vec::new();
    let mut basename_groups: Vec<Vec<String>> = Vec::new();

    // First pass: extract quoted groups (basename-only matching)
    let mut remaining = query;
    let mut unquoted_parts = String::new();

    while let Some(start) = remaining.find('"') {
        // Add everything before the quote to unquoted_parts
        unquoted_parts.push_str(&remaining[..start]);

        let after_quote = &remaining[start + 1..];
        if let Some(end) = after_quote.find('"') {
            let quoted_content = &after_quote[..end];
            let words: Vec<String> = quoted_content
                .split_whitespace()
                .filter(|w| !w.is_empty())
                .map(|w| w.to_string())
                .collect();
            if !words.is_empty() {
                basename_groups.push(words);
            }
            remaining = &after_quote[end + 1..];
        } else {
            // Unmatched quote — treat rest as unquoted
            unquoted_parts.push_str(&remaining[start..]);
            remaining = "";
            break;
        }
    }
    unquoted_parts.push_str(remaining);

    // Second pass: parse unquoted parts for tokens, type: and content: prefixes
    for part in unquoted_parts.split_whitespace() {
        if (part.get(..8) == Some("content:") || part.get(..9) == Some("contents:"))
            && part.len() > 8
        {
            let prefix_len = if part.get(..9) == Some("contents:") {
                9
            } else {
                8
            };
            content_pattern = Some(part[prefix_len..].to_string());
        } else if part.get(..5) == Some("type:") && part.len() > 5 {
            let kind = &part[5..].to_lowercase();
            if kind == "file" || kind == "f" {
                type_filter = TypeFilter::File;
            } else if kind == "dir" || kind == "d" || kind == "directory" || kind == "folder" {
                type_filter = TypeFilter::Dir;
            }
        } else if part.get(..4) == Some("ext:") && part.len() > 4 {
            for ext in part[4..].split(',') {
                let ext = ext.trim().trim_start_matches('.').to_ascii_lowercase();
                if !ext.is_empty() && !extensions.contains(&ext) {
                    extensions.push(ext);
                }
            }
        } else {
            search_tokens.push(part.to_string());
        }
    }

    ParsedQuery {
        raw_query: search_tokens.join(" "),
        tokens: search_tokens,
        basename_groups,
        extensions,
        content_pattern,
        type_filter,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    // ---- Matcher Tests ----

    #[test]
    fn test_matcher_basic_match() {
        let m = Matcher::new("hlo", vec!["hlo".to_string()], vec![], true, false);
        assert!(m.matches("/home/user/hello.txt"));
    }

    #[test]
    fn test_matcher_case_sensitive() {
        let m1 = Matcher::new("HLO", vec!["HLO".to_string()], vec![], true, true);
        assert!(!m1.matches("/home/user/hello.txt"));
        let m2 = Matcher::new("HLO", vec!["HLO".to_string()], vec![], true, false);
        assert!(m2.matches("/home/user/hello.txt"));
    }

    #[test]
    fn test_matcher_non_match() {
        let m = Matcher::new("xyz", vec!["xyz".to_string()], vec![], true, false);
        assert!(!m.matches("/home/user/hello.txt"));
    }

    #[test]
    fn test_matcher_empty_query_always_matches() {
        let m = Matcher::new("", vec![], vec![], false, false);
        assert!(m.matches("/any/path"));
    }

    #[test]
    fn test_matcher_unicode() {
        let m = Matcher::new("ñ", vec!["ñ".to_string()], vec![], true, false);
        assert!(m.matches("/home/user/ñandú.txt"));
    }

    #[test]
    fn test_matcher_case_insensitive_unicode() {
        let m = Matcher::new("Ñ", vec!["Ñ".to_string()], vec![], true, false);
        assert!(m.matches("/home/user/ñandú.txt"));
    }

    /// Unaccented input folds across accents; explicit accents preserve the
    /// user's spelling preference, including canonically decomposed names.
    #[test]
    fn test_matcher_folds_diacritics() {
        let cases: &[(&str, &str, bool)] = &[
            ("nandu", "/home/user/ñandú.txt", true),
            ("ñandú", "/home/user/nandu.txt", false),
            ("cancion", "/music/Canción.mp3", true),
            ("canción", "/music/cancion.mp3", false),
            ("ano", "/docs/año 2024.pdf", true),
            ("niño", "/home/user/nin\u{0303}o.txt", true),
            ("nino", "/home/user/niño.txt", true),
            ("nando", "/home/user/nandu.txt", false),
            ("nadu", "/home/user/nandu.txt", false),
        ];
        for &(query, path, expected) in cases {
            let m = Matcher::new(query, vec![query.to_string()], vec![], false, false);
            assert_eq!(m.matches(path), expected, "query {query:?} on {path:?}");
        }

        // Every token of a multi-token query folds, not just the first.
        let multi = Matcher::new(
            "cancion ano",
            vec!["cancion".to_string(), "ano".to_string()],
            vec![],
            false,
            false,
        );
        assert!(multi.matches("/docs/año canción.pdf"));
        assert!(!multi.matches("/docs/año 2024.pdf"));

        let grouped = Matcher::new(
            "ñandú",
            vec![],
            vec![vec!["ñandú.txt".to_string()]],
            false,
            false,
        );
        assert!(!grouped.matches("/home/user/nandu.txt"));
        assert!(grouped.matches("/home/user/ñandú.txt"));
    }

    #[test]
    fn accented_filename_terms_keep_query_scope_and_fuzzy_semantics() {
        let parsed = parse_query("\"résumé\"");
        let quoted = Matcher::new(
            &parsed.raw_query,
            parsed.tokens,
            parsed.basename_groups,
            false,
            false,
        );
        assert!(!quoted.matches("/plain/resume.txt"));
        assert!(quoted.matches("/plain/résumé.txt"));
        assert!(!quoted.matches("/résumé/plain.txt"));

        let query = parse_query("café");
        let literal = Matcher::new(
            &query.raw_query,
            query.tokens,
            query.basename_groups,
            false,
            false,
        );
        assert!(literal.matches("/docs/caféteria.txt"));
        assert!(literal.matches("/docs/cafe\u{0301}teria.txt"));
        assert!(!literal.matches("/docs/cafeteria.txt"));

        let query = parse_query("café");
        let fuzzy = Matcher::new(
            &query.raw_query,
            query.tokens,
            query.basename_groups,
            true,
            false,
        );
        assert!(fuzzy.matches("/docs/café_notes.txt"));
        assert!(!fuzzy.matches("/docs/cafe_notes.txt"));

        let extension = parse_query("ext:éxt");
        let extension_matcher = Matcher::new(
            &extension.raw_query,
            extension.tokens,
            extension.basename_groups,
            false,
            false,
        )
        .with_extensions(&extension.extensions);
        assert!(extension_matcher.matches("/docs/file.éxt"));
        assert!(extension_matcher.matches("/docs/file.e\u{0301}xt"));
        assert!(!extension_matcher.matches("/docs/file.ext"));

        let content = parse_query("content:café");
        let content_matcher = Matcher::new(
            &content.raw_query,
            content.tokens,
            content.basename_groups,
            false,
            false,
        );
        assert!(content_matcher.matches("/docs/cafe.txt"));
    }

    /// Case-sensitive search keeps accents literal.
    #[test]
    fn test_matcher_case_sensitive_keeps_diacritics_distinct() {
        let cases: &[(&str, &str, bool)] = &[
            ("ñ", "/home/user/ñandú.txt", true),
            ("ñ", "/home/user/nandu.txt", false),
            ("nandu", "/home/user/ñandú.txt", false),
            ("Ñ", "/home/user/ñandú.txt", false),
        ];
        for &(query, path, expected) in cases {
            let m = Matcher::new(query, vec![query.to_string()], vec![], false, true);
            assert_eq!(m.matches(path), expected, "query {query:?} on {path:?}");
        }
    }

    /// The bloom must never reject what the matcher accepts, so an accented
    /// character contributes its base letter's bits.
    #[test]
    fn test_bloom_carries_folded_characters() {
        for (query, path) in [
            ("nandu", "/home/user/ñandú.txt"),
            ("cancion", "/music/Canción.mp3"),
            ("ano", "/docs/año 2024.pdf"),
            ("niño", "/home/user/nin\u{0303}o.txt"),
        ] {
            let m = Matcher::new(query, vec![query.to_string()], vec![], false, false);
            assert!(m.matches(path), "query {query:?} on {path:?}");
            assert!(
                m.bloom_may_match(compute_char_mask(path)),
                "{query:?} filtered out"
            );
        }

        for (accented, base) in [("ñ", "n"), ("á", "a"), ("ü", "u"), ("ç", "c"), ("ß", "s")] {
            assert_eq!(compute_char_mask(accented), compute_char_mask(base));
        }
    }

    /// Every spelling the `fd` prefilter offers must fold back to its base, so
    /// the prefilter can never be narrower than the matcher that follows it.
    #[test]
    fn test_accent_variants_fold_to_their_base() {
        for base in "acdeghijklnorstuyz".chars() {
            let variants = accent_variants(base).expect("Latin base letters fold");
            assert!(variants.contains(base));
            for variant in variants.chars() {
                assert_eq!(
                    fold_char(variant),
                    base,
                    "{variant:?} must fold to {base:?}"
                );
            }
        }
        // Non-Latin scripts keep their characters.
        assert!(accent_variants('文').is_none());
        assert_eq!(fold_char('文'), '文');
    }

    /// The `fd` prefilter is widened to the same spellings the matcher accepts.
    #[test]
    fn test_accent_insensitive_regex_matches_every_spelling() {
        let cases: &[(&str, &[&str], &[&str])] = &[
            (
                "nandu",
                &["Ñandú.txt", "nandu.txt", "NANDÚ.TXT"],
                &["nando.txt", "nand.txt"],
            ),
            ("cancion", &["Canción.mp3", "cancion.mp3"], &["cancel.mp3"]),
        ];
        for &(token, hits, misses) in cases {
            let pattern = accent_insensitive_regex(token).expect("plain word");
            let regex = regex::Regex::new(&format!("(?i){pattern}")).unwrap();
            for text in hits {
                assert!(regex.is_match(text), "{token:?} must match {text:?}");
            }
            for text in misses {
                assert!(!regex.is_match(text), "{token:?} must not match {text:?}");
            }
        }

        // A token that means something to the regex engine is left alone.
        for token in ["a.+b", "[x", "foo|bar"] {
            assert!(accent_insensitive_regex(token).is_none());
        }
    }

    #[test]
    fn test_matcher_multi_token_and_logic() {
        let m = Matcher::new(
            "user hello",
            vec!["user".to_string(), "hello".to_string()],
            vec![],
            false,
            false,
        );
        assert!(m.matches("/home/user/hello.txt"));
    }

    #[test]
    fn test_matcher_multi_token_missing_token() {
        let m = Matcher::new(
            "user missing",
            vec!["user".to_string(), "missing".to_string()],
            vec![],
            false,
            false,
        );
        assert!(!m.matches("/home/user/hello.txt"));
    }

    #[test]
    fn test_matcher_slash_prefix() {
        let m = Matcher::new(
            "/src main.py",
            vec!["/src".to_string(), "main.py".to_string()],
            vec![],
            false,
            false,
        );
        assert!(m.matches("/home/user/src/main.py"));

        let m2 = Matcher::new(
            "/src xyz",
            vec!["/src".to_string(), "xyz".to_string()],
            vec![],
            false,
            false,
        );
        assert!(!m2.matches("/home/user/src/main.py"));
    }

    #[test]
    fn test_matcher_slash_suffix() {
        let m = Matcher::new("src/", vec!["src/".to_string()], vec![], false, false);
        assert!(m.matches("/home/user/src/main.py"));

        let m2 = Matcher::new("xyz/", vec!["xyz/".to_string()], vec![], false, false);
        assert!(!m2.matches("/home/user/src/main.py"));
    }

    #[test]
    fn test_matcher_exact_component() {
        let m = Matcher::new("/src/", vec!["/src/".to_string()], vec![], false, false);
        assert!(m.matches("/home/user/src/main.py"));

        let m2 = Matcher::new("/sr/", vec!["/sr/".to_string()], vec![], false, false);
        assert!(!m2.matches("/home/user/src/main.py"));
    }

    #[test]
    fn test_matcher_embedded_slash_passthrough() {
        let m = Matcher::new(
            "home/user",
            vec!["home/user".to_string()],
            vec![],
            false,
            false,
        );
        assert!(m.matches("/home/user/file.txt"));
    }

    /// Path-component slash-token matching: "/X/", "X/", "/X" semantics.
    ///
    /// The key invariant: paths arriving from backends (fd) have NO
    /// trailing slash even for directories.  The Matcher must recognise
    /// "/Survivor/" as matching "/home/testuser/Survivor" (the directory itself)
    /// via the ends_with("/Survivor") check, not only via contains("/Survivor/").
    #[test]
    fn test_matcher_slash_tokens_exact_component() {
        // ── "/Survivor/" : exact path-component match ──────────────────────
        let m = Matcher::new(
            "/Survivor/",
            vec!["/Survivor/".to_string()],
            vec![],
            false,
            false,
        );

        // The directory itself — path ends with "/Survivor", no trailing slash
        // (the primary scenario reported as broken).
        assert!(
            m.matches("/home/testuser/Survivor"),
            "/Survivor/ must match the directory path /home/testuser/Survivor"
        );
        // Same directory on a different mount
        assert!(m.matches("/mnt/media/Survivor"));
        // Survivor deep in the tree (non-last component)
        assert!(
            m.matches("/home/testuser/Survivor/song.mp3"),
            "/Survivor/ must match a file inside the Survivor directory (contains /Survivor/)"
        );
        assert!(m.matches("/home/testuser/Survivor/sub/deep.txt"));
        // Case-insensitive ASCII: "survivor" should match "/Survivor/"
        assert!(
            m.matches("/home/testuser/survivor"),
            "/Survivor/ must match case-insensitively (path: .../survivor)"
        );
        assert!(m.matches("/home/testuser/SURVIVOR"));

        // Must NOT match name-prefixes, name-suffixes, or superstrings
        assert!(
            !m.matches("/home/testuser/Survivor-Series"),
            "/Survivor/ must not match /Survivor-Series (prefix)"
        );
        assert!(
            !m.matches("/home/testuser/My-Survivor"),
            "/Survivor/ must not match /My-Survivor (suffix)"
        );
        assert!(
            !m.matches("/home/testuser/XSurvivorX"),
            "/Survivor/ must not match /XSurvivorX (superstring, no component boundary)"
        );
        // A sibling directory whose name merely starts with "Survivor"
        assert!(!m.matches("/home/testuser/Survivor-Series/episode.mkv"));
    }

    #[test]
    fn test_matcher_slash_tokens_trailing_only() {
        // ── "Survivor/" : component ends with "Survivor" ───────────────────
        let m = Matcher::new(
            "Survivor/",
            vec!["Survivor/".to_string()],
            vec![],
            false,
            false,
        );

        // The directory itself (no trailing slash on path)
        assert!(m.matches("/home/testuser/Survivor"));
        // A directory whose name ends with "Survivor"
        assert!(
            m.matches("/home/testuser/My-Survivor"),
            "Survivor/ must match /My-Survivor (name ends with Survivor)"
        );
        // File inside a matching directory
        assert!(m.matches("/home/testuser/Survivor/song.mp3"));
        assert!(m.matches("/home/testuser/My-Survivor/file.txt"));
        // Case-insensitive
        assert!(m.matches("/home/testuser/survivor"));
        assert!(m.matches("/home/testuser/my-survivor"));

        // Must NOT match when "Survivor" is only a prefix of a component name
        assert!(
            !m.matches("/home/testuser/Survivor-Series"),
            "Survivor/ must not match /Survivor-Series"
        );
        assert!(!m.matches("/home/testuser/Survivor-Series/ep.mkv"));
    }

    #[test]
    fn test_matcher_slash_tokens_leading_only() {
        // ── "/Survivor" : component starts with "Survivor" ─────────────────
        let m = Matcher::new(
            "/Survivor",
            vec!["/Survivor".to_string()],
            vec![],
            false,
            false,
        );

        // The directory itself
        assert!(m.matches("/home/testuser/Survivor"));
        // A directory whose name starts with "Survivor"
        assert!(
            m.matches("/home/testuser/Survivor-Series"),
            "/Survivor must match /Survivor-Series (name starts with Survivor)"
        );
        // File inside a matching directory
        assert!(m.matches("/home/testuser/Survivor/song.mp3"));
        // Case-insensitive
        assert!(m.matches("/home/testuser/survivor"));
        assert!(m.matches("/home/testuser/Survivor-Series/ep.mkv"));

        // Must NOT match when "Survivor" appears only as a suffix (not at a boundary)
        assert!(
            !m.matches("/home/testuser/My-Survivor"),
            "/Survivor must not match /My-Survivor (Survivor is a suffix, not prefix)"
        );
        assert!(!m.matches("/home/testuser/My-Survivor/file.txt"));
    }

    #[test]
    fn test_matcher_slash_tokens_case_sensitive() {
        let m = Matcher::new(
            "/Survivor/",
            vec!["/Survivor/".to_string()],
            vec![],
            false,
            true, // case_sensitive = true
        );
        assert!(m.matches("/home/testuser/Survivor"));
        assert!(
            !m.matches("/home/testuser/survivor"),
            "case-sensitive /Survivor/ must not match lowercase path"
        );
        assert!(!m.matches("/home/testuser/SURVIVOR"));
    }

    #[test]
    fn test_matcher_slash_tokens_unicode() {
        // Unicode: "/Ñandú/" exact component, case-insensitive
        let m = Matcher::new("/Ñandú/", vec!["/Ñandú/".to_string()], vec![], false, false);
        assert!(
            m.matches("/home/user/ñandú"),
            "/Ñandú/ must match /ñandú case-insensitively"
        );
        assert!(m.matches("/home/user/Ñandú"));
        assert!(!m.matches("/home/user/ñandú-extra"));
        assert!(!m.matches("/home/user/my-ñandú"));
        assert!(
            m.matches("/home/user/ñandú/subdir/file.txt"),
            "/Ñandú/ must match paths inside the directory"
        );
    }

    /// Integration test: verify that parse_query correctly produces slash tokens
    /// and that Matcher built from them works end-to-end as a user would expect.
    #[test]
    fn test_matcher_slash_tokens_via_parse_query() {
        // Exact component — the canonical user-reported scenario
        let p = parse_query("/Survivor/ type:d");
        assert_eq!(
            p.tokens,
            vec!["/Survivor/"],
            "parse_query must preserve slash tokens"
        );
        assert_eq!(p.type_filter, TypeFilter::Dir);

        let m = Matcher::new(&p.raw_query, p.tokens, p.basename_groups, false, false);

        // The directory itself (critical: path has no trailing slash)
        assert!(
            m.matches("/home/testuser/Survivor"),
            "Matcher built from parse_query('/Survivor/ type:d') must match /home/testuser/Survivor"
        );
        assert!(m.matches("/mnt/HDD/Survivor"));
        // Files inside — would be excluded by type_filter in the real pipeline
        assert!(m.matches("/home/testuser/Survivor/song.mp3"));
        // False positives must be rejected
        assert!(!m.matches("/home/testuser/Survivor-Series"));
        assert!(!m.matches("/home/testuser/My-Survivor"));

        // Leading-slash variant
        let p2 = parse_query("/Survivor type:d");
        let m2 = Matcher::new(&p2.raw_query, p2.tokens, p2.basename_groups, false, false);
        assert!(m2.matches("/home/testuser/Survivor"));
        assert!(
            m2.matches("/home/testuser/Survivor-Series"),
            "/Survivor (no trailing slash) is a prefix match, must include Survivor-Series"
        );
        assert!(!m2.matches("/home/testuser/My-Survivor"));

        // Trailing-slash variant
        let p3 = parse_query("Survivor/ type:d");
        let m3 = Matcher::new(&p3.raw_query, p3.tokens, p3.basename_groups, false, false);
        assert!(m3.matches("/home/testuser/Survivor"));
        assert!(
            m3.matches("/home/testuser/My-Survivor"),
            "Survivor/ (no leading slash) is a suffix match, must include My-Survivor"
        );
        assert!(!m3.matches("/home/testuser/Survivor-Series"));
    }

    /// Regression test: Wine/game executables that carry their original release
    /// date as POSIX mtime (e.g. MOHAA.exe from 2001) must still be found by
    /// plain and case-insensitive queries.  The path is pure ASCII, which
    /// exercises the fast `matches_ascii` branch.
    #[test]
    fn test_matcher_wine_game_exe_regression() {
        let path =
            "/home/testuser/Games/mohaa/drive_c/Program Files (x86)/EA GAMES/MOHAA/MOHAA.exe";

        // Single-token query "mohaa" – the directory component already matches.
        let m = Matcher::new("mohaa", vec!["mohaa".to_string()], vec![], false, false);
        assert!(m.matches(path), "'mohaa' must match the MOHAA.exe path");

        // More-specific query "mohaa.exe" – the filename component matches.
        let m2 = Matcher::new(
            "mohaa.exe",
            vec!["mohaa.exe".to_string()],
            vec![],
            false,
            false,
        );
        assert!(m2.matches(path), "'mohaa.exe' must match MOHAA.exe");

        // Uppercase variant – case-insensitive matching must find it.
        let m3 = Matcher::new(
            "MOHAA.EXE",
            vec!["MOHAA.EXE".to_string()],
            vec![],
            false,
            false,
        );
        assert!(
            m3.matches(path),
            "'MOHAA.EXE' must match via case-insensitive path"
        );

        // Multi-token: directory name AND file name must both match.
        let m4 = Matcher::new(
            "ea games mohaa.exe",
            vec![
                "ea".to_string(),
                "games".to_string(),
                "mohaa.exe".to_string(),
            ],
            vec![],
            false,
            false,
        );
        assert!(
            m4.matches(path),
            "multi-token 'ea games mohaa.exe' must match"
        );

        // Negative: a query for the excluded sibling dir must NOT match.
        let m5 = Matcher::new(
            "mohaa.exe",
            vec!["mohaa.exe".to_string()],
            vec![],
            false,
            false,
        );
        assert!(
            !m5.matches("/home/testuser/Games/mohaa/drive_c/windows/system32/kernel32.dll"),
            "'mohaa.exe' must not match a Windows system DLL"
        );
    }

    /// Regression: searching 'varied data' (two tokens, one of which appears
    /// as part of a directory name containing a space) must match paths where
    /// the directory name itself contains both tokens — and must NOT match paths
    /// that contain only one of the tokens.
    #[test]
    fn test_matcher_multi_token_space_in_dir_name() {
        let query_tokens = vec!["varied".to_string(), "data".to_string()];
        let m = Matcher::new("varied data", query_tokens.clone(), vec![], false, false);

        // Directory named "varied data" — full path contains both tokens.
        assert!(
            m.matches("/run/media/testuser/media-drive/varied data"),
            "the directory itself must match"
        );

        // File inside the directory — path still contains both tokens.
        assert!(
            m.matches("/run/media/testuser/media-drive/varied data/report.pdf"),
            "a file inside 'varied data/' must match"
        );

        // Nested path from a different drive root — both tokens present.
        assert!(
            m.matches("/mnt/datos/varied data/scan001.jpg"),
            "path on a different mount must match"
        );

        // Path containing only one token — must NOT match.
        assert!(
            !m.matches("/run/media/testuser/media-drive/varied/file.txt"),
            "path with only 'varied' must not match"
        );
        assert!(
            !m.matches("/run/media/testuser/media-drive/data/file.txt"),
            "path with only 'data' must not match"
        );
        assert!(
            !m.matches("/home/testuser/documents/report.pdf"),
            "path with neither token must not match"
        );
    }

    /// Regression: case-insensitive multi-token matching must work for accented
    /// or mixed-case directory names (e.g. "varied data" matches "varied data").
    #[test]
    fn test_matcher_multi_token_case_insensitive() {
        let query_tokens = vec!["varied".to_string(), "data".to_string()];
        let m = Matcher::new("varied data", query_tokens.clone(), vec![], false, false);

        assert!(
            m.matches("/run/media/testuser/varied data/file.txt"),
            "uppercase directory name must match case-insensitively"
        );
        assert!(
            m.matches("/datos/varied data/scan.pdf"),
            "title-case directory name must match case-insensitively"
        );
    }

    /// Regression: three-token query matching a path where all three tokens
    /// appear as separate components — guards against AND logic regressions.
    #[test]
    fn test_matcher_three_token_and_logic() {
        let tokens = vec!["alpha".to_string(), "beta".to_string(), "gamma".to_string()];
        let m = Matcher::new("alpha beta gamma", tokens.clone(), vec![], false, false);

        assert!(m.matches("/home/user/alpha/beta/gamma/file.txt"));
        assert!(m.matches("/alpha beta gamma/file.txt"));
        assert!(!m.matches("/home/user/alpha/beta/file.txt")); // missing gamma
        assert!(!m.matches("/home/user/alpha/gamma/file.txt")); // missing beta
    }

    // ---- parse_query ----

    #[test]
    fn test_parse_query_basic() {
        let p = parse_query("hello world");
        assert_eq!(p.tokens, vec!["hello", "world"]);
        assert_eq!(p.type_filter, TypeFilter::All);
        assert!(p.content_pattern.is_none());
        assert_eq!(p.raw_query, "hello world");
    }

    #[test]
    fn test_parse_query_type_file() {
        let p = parse_query("hello type:file content:TODO");
        assert_eq!(p.type_filter, TypeFilter::File);
        assert_eq!(p.content_pattern.as_deref(), Some("TODO"));
        assert_eq!(p.tokens, vec!["hello"]);
    }

    #[test]
    fn test_parse_query_contents_alias() {
        let p = parse_query("hello contents:TODO");
        assert_eq!(p.content_pattern.as_deref(), Some("TODO"));
        assert_eq!(p.tokens, vec!["hello"]);
    }

    #[test]
    fn test_parse_query_type_dir_aliases() {
        for alias in &["type:dir", "type:d", "type:directory", "type:folder"] {
            let p = parse_query(alias);
            assert_eq!(
                p.type_filter,
                TypeFilter::Dir,
                "alias {} should be Dir",
                alias
            );
        }
        for alias in &["type:file", "type:f"] {
            let p = parse_query(alias);
            assert_eq!(
                p.type_filter,
                TypeFilter::File,
                "alias {} should be File",
                alias
            );
        }
    }

    #[test]
    fn test_parse_query_slash_tokens_preserved() {
        let p = parse_query("type:dir /home/");
        assert_eq!(p.type_filter, TypeFilter::Dir);
        assert_eq!(p.tokens, vec!["/home/"]);
    }

    #[test]
    fn test_parse_query_empty() {
        let p = parse_query("");
        assert!(p.tokens.is_empty());
        assert_eq!(p.type_filter, TypeFilter::All);
        assert!(p.content_pattern.is_none());
        assert_eq!(p.raw_query, "");
    }

    #[test]
    fn test_parse_query_content_only() {
        let p = parse_query("content:TODO");
        assert_eq!(p.content_pattern.as_deref(), Some("TODO"));
        assert!(p.tokens.is_empty());
    }

    // ---- ext: grammar ----

    #[test]
    fn test_parse_query_extensions() {
        let p = parse_query("report ext:pdf,docx");
        assert_eq!(p.tokens, vec!["report"]);
        assert_eq!(p.extensions, vec!["pdf", "docx"]);

        // Dots and case are normalized; duplicates collapse.
        let p = parse_query("ext:.PNG ext:png,jpg");
        assert!(p.tokens.is_empty());
        assert_eq!(p.extensions, vec!["png", "jpg"]);

        // `ext:` with no value stays a literal token.
        let p = parse_query("ext:");
        assert_eq!(p.tokens, vec!["ext:"]);
        assert!(p.extensions.is_empty());
    }

    #[test]
    fn test_matcher_extensions() {
        let m = Matcher::new("", vec![], vec![], false, false)
            .with_extensions(&["png".to_string(), ".jpg".to_string()]);
        assert!(m.matches("/home/user/photo.PNG"));
        assert!(m.matches("/home/user/photo.jpg"));
        assert!(!m.matches("/home/user/photo.jpeg"));
        assert!(!m.matches("/home/user/photo"));
        assert!(!m.matches("/home/user/.png"));
        assert!(!m.matches("/home/user/photo.png.txt"));
        assert!(!m.is_match_all());
        // The bloom only encodes token characters, so an extension-only query
        // must not reject anything with it.
        assert!(m.bloom_may_match(0));
    }

    #[test]
    fn test_matcher_extensions_combine_with_tokens_and_quotes() {
        let m = Matcher::new("report", vec!["report".to_string()], vec![], false, false)
            .with_extensions(&["pdf".to_string()]);
        assert!(m.matches("/docs/report.pdf"));
        assert!(m.matches("/report-dir/notes.pdf"));
        assert!(!m.matches("/docs/report.txt"));
        assert!(!m.matches("/docs/other.pdf"));

        let m = Matcher::new("", vec![], vec![vec!["final".to_string()]], false, false)
            .with_extensions(&["pdf".to_string()]);
        assert!(m.matches("/docs/FINAL.pdf"));
        assert!(!m.matches("/docs/final/readme.txt"));
    }

    // ---- ASCII fuzzy fast-path tests ----

    #[test]
    fn test_ascii_fuzzy_fast_path_basic() {
        let m = Matcher::new("prj", vec!["prj".to_string()], vec![], true, false);
        assert!(m.matches("/home/user/project/file.txt"));
        assert!(!m.matches("/home/user/doc/readme.md"));
    }

    #[test]
    fn test_ascii_fuzzy_fast_path_case_insensitive() {
        let m = Matcher::new("PRJ", vec!["PRJ".to_string()], vec![], true, false);
        assert!(m.matches("/home/user/project/file.txt"));
    }

    #[test]
    fn test_ascii_fuzzy_fast_path_case_sensitive() {
        let m = Matcher::new("PRJ", vec!["PRJ".to_string()], vec![], true, true);
        assert!(!m.matches("/home/user/project/file.txt"));
        assert!(m.matches("/home/user/PRoJect/file.txt"));
    }

    #[test]
    fn test_ascii_fuzzy_fast_path_with_digits() {
        let m = Matcher::new("f1", vec!["f1".to_string()], vec![], true, false);
        assert!(m.matches("/home/user/file1.txt"));
        assert!(!m.matches("/home/user/xyz.txt"));
    }

    #[test]
    fn test_ascii_fuzzy_fast_path_full_match() {
        let m = Matcher::new(
            "file.txt",
            vec!["file.txt".to_string()],
            vec![],
            true,
            false,
        );
        assert!(m.matches("/home/user/file.txt"));
    }

    #[test]
    fn test_ascii_fuzzy_empty_query() {
        let m = Matcher::new("", vec![], vec![], true, false);
        assert!(m.matches("/any/path.txt"));
    }

    // ---- memchr-accelerated contains tests ----

    #[test]
    fn test_ascii_contains_empty_needle() {
        let m = Matcher::new("", vec!["".to_string()], vec![], false, false);
        // Empty token — treated as Normal with empty raw, which always matches
        assert!(m.matches("/any/path"));
    }

    #[test]
    fn test_ascii_contains_single_char() {
        let m = Matcher::new("z", vec!["z".to_string()], vec![], false, false);
        assert!(m.matches("/home/user/fizz.txt"));
        assert!(!m.matches("/home/user/bar.txt"));
    }

    #[test]
    fn test_ascii_contains_at_boundary() {
        let m = Matcher::new("txt", vec!["txt".to_string()], vec![], false, false);
        assert!(m.matches("/a.txt")); // at end
        assert!(m.matches("txt_file")); // at start
    }

    // ---- Quoted basename matching tests ----

    #[test]
    fn test_parse_query_quoted_basename_single_group() {
        let p = parse_query("\"hello world\"");
        assert!(p.tokens.is_empty());
        assert_eq!(
            p.basename_groups,
            vec![vec!["hello".to_string(), "world".to_string()]]
        );
    }

    #[test]
    fn test_parse_query_quoted_basename_with_path_tokens() {
        let p = parse_query("project \"test file\" type:file");
        assert_eq!(p.tokens, vec!["project"]);
        assert_eq!(p.type_filter, TypeFilter::File);
        assert_eq!(
            p.basename_groups,
            vec![vec!["test".to_string(), "file".to_string()]]
        );
    }

    #[test]
    fn test_parse_query_multiple_quoted_groups() {
        let p = parse_query("\"hello world\" \"foo bar\"");
        assert!(p.tokens.is_empty());
        assert_eq!(p.basename_groups.len(), 2);
        assert_eq!(
            p.basename_groups[0],
            vec!["hello".to_string(), "world".to_string()]
        );
        assert_eq!(
            p.basename_groups[1],
            vec!["foo".to_string(), "bar".to_string()]
        );
    }

    #[test]
    fn test_parse_query_unmatched_quote_treated_as_text() {
        let p = parse_query("\"hello world");
        // Unmatched quote — the text including the quote is treated as regular tokens
        assert!(!p.tokens.is_empty());
        assert!(p.basename_groups.is_empty());
    }

    #[test]
    fn test_parse_query_empty_quotes_ignored() {
        let p = parse_query("\"\" something");
        assert_eq!(p.tokens, vec!["something"]);
        assert!(p.basename_groups.is_empty());
    }

    #[test]
    fn test_matcher_basename_only_matches_filename() {
        // "query1 query2" should match basename containing both words
        let m = Matcher::new(
            "",
            vec![],
            vec![vec!["test".to_string(), "file".to_string()]],
            false,
            false,
        );
        assert!(m.matches("/home/user/project/test_file.txt"));
        assert!(m.matches("/home/user/project/my_test_file_v2.rs"));
        // Should NOT match when words are in the path but not in the basename
        assert!(!m.matches("/home/test/project/file_utils.rs"));
        assert!(!m.matches("/home/test/file/something.txt"));
    }

    #[test]
    fn test_matcher_basename_slash_matching() {
        // Starts with ("/Survivor") in quotes
        let m_starts = Matcher::new(
            "",
            vec![],
            vec![vec!["/Survivor".to_string()]],
            false,
            false,
        );
        assert!(m_starts.matches("/home/testuser/Survivor-Series"));
        assert!(m_starts.matches("/home/testuser/Survivor"));
        assert!(!m_starts.matches("/home/testuser/My-Survivor"));

        // Ends with ("Survivor/") in quotes
        let m_ends = Matcher::new(
            "",
            vec![],
            vec![vec!["Survivor/".to_string()]],
            false,
            false,
        );
        assert!(m_ends.matches("/home/testuser/My-Survivor"));
        assert!(m_ends.matches("/home/testuser/Survivor"));
        assert!(!m_ends.matches("/home/testuser/Survivor-Series"));

        // Exact match ("/Survivor/") in quotes
        let m_exact = Matcher::new(
            "",
            vec![],
            vec![vec!["/Survivor/".to_string()]],
            false,
            false,
        );
        assert!(m_exact.matches("/home/testuser/Survivor"));
        assert!(!m_exact.matches("/home/testuser/Survivor-Series"));
        assert!(!m_exact.matches("/home/testuser/My-Survivor"));

        // Unicode and case-insensitive check for exact match in quotes
        let m_exact_unicode_ci =
            Matcher::new("", vec![], vec![vec!["/Ñandú/".to_string()]], false, false);
        assert!(m_exact_unicode_ci.matches("/home/user/ñandú"));
        assert!(!m_exact_unicode_ci.matches("/home/user/ñandú-extra"));
        assert!(!m_exact_unicode_ci.matches("/home/user/my-ñandú"));
    }

    #[test]
    fn test_matcher_basename_case_insensitive() {
        let m = Matcher::new(
            "",
            vec![],
            vec![vec!["Test".to_string(), "File".to_string()]],
            false,
            false,
        );
        assert!(m.matches("/home/user/TEST_FILE.txt"));
        assert!(m.matches("/home/user/test_file.rs"));
        assert!(m.matches("/home/user/My_Test_File.doc"));
    }

    #[test]
    fn test_matcher_basename_case_sensitive() {
        let m = Matcher::new(
            "",
            vec![],
            vec![vec!["Test".to_string(), "File".to_string()]],
            false,
            true,
        );
        assert!(m.matches("/home/user/TestFile.txt"));
        assert!(!m.matches("/home/user/testfile.rs"));
    }

    #[test]
    fn test_matcher_basename_combined_with_path_tokens() {
        // Path must contain "project" AND basename must contain "test" and "file"
        let m = Matcher::new(
            "project",
            vec!["project".to_string()],
            vec![vec!["test".to_string(), "file".to_string()]],
            false,
            false,
        );
        assert!(m.matches("/home/user/project/test_file.txt"));
        // Path contains "project" but basename doesn't have both words
        assert!(!m.matches("/home/user/project/readme.md"));
        // Basename has both words but path doesn't contain "project"
        assert!(!m.matches("/home/user/code/test_file.txt"));
    }

    #[test]
    fn test_matcher_basename_dir_entry() {
        // Quoted search should also work for directory basenames
        let m = Matcher::new(
            "",
            vec![],
            vec![vec!["my".to_string(), "project".to_string()]],
            false,
            false,
        );
        assert!(m.matches("/home/user/my_project"));
        assert!(m.matches("/home/user/my_awesome_project"));
        assert!(!m.matches("/home/my/project/file.txt"));
    }

    #[test]
    fn test_matcher_basename_symlink_path() {
        let m = Matcher::new(
            "",
            vec![],
            vec![vec!["config".to_string(), "local".to_string()]],
            false,
            false,
        );
        assert!(m.matches("/etc/config_local.ini"));
        assert!(!m.matches("/etc/config/local/settings.ini"));
    }

    #[test]
    fn test_extract_basename() {
        assert_eq!(extract_basename("/home/user/file.txt"), "file.txt");
        assert_eq!(extract_basename("/file.txt"), "file.txt");
        assert_eq!(extract_basename("file.txt"), "file.txt");
        assert_eq!(extract_basename("/home/user/"), "user");
        assert_eq!(extract_basename("/home/user///"), "user");
        assert_eq!(extract_basename("/"), "");
    }

    // ---- character bloom (prefilter) ----

    /// The bloom mask is only a *prefilter*: it may keep a non-matching
    /// candidate (false positive) but must never drop a matching one.
    #[test]
    fn test_char_mask_never_rejects_a_matching_path() {
        let paths = [
            "/home/user/hello.txt",
            "/home/testuser/Survivor/song.mp3",
            "/run/media/testuser/media-drive/varied data/report.pdf",
            "/home/user/ñandú.txt",
            "/datos/Österreich/Übersicht.md",
            "/datos/Donaudampfschifffahrtsgesellschaft/GROSSES.md",
            "/home/testuser/Games/mohaa/drive_c/Program Files (x86)/EA GAMES/MOHAA/MOHAA.exe",
            "/etc/config_local.ini",
            "C:\\Users\\TestUser\\Documents\\Report.docx",
        ];
        let queries: &[(&str, bool)] = &[
            ("hlo", false),
            ("HELLO", false),
            ("/Survivor/", false),
            ("varied data", false),
            ("ñandú", false),
            ("ÑANDÚ", false),
            ("österreich", false),
            ("ÖSTERREICH", false),
            ("grosses", false),
            ("MOHAA.EXE", false),
            ("report final", false),
            ("prj", true),
            ("bchrs", true),
            ("MOHa", true),
        ];

        for (query, fuzzy) in queries {
            for case_sensitive in [false, true] {
                let parsed = parse_query(query);
                let matcher = Matcher::new(
                    &parsed.raw_query,
                    parsed.tokens.clone(),
                    parsed.basename_groups.clone(),
                    *fuzzy,
                    case_sensitive,
                );
                for path in paths {
                    if matcher.matches(path) {
                        assert!(
                            matcher.bloom_may_match(compute_char_mask(path)),
                            "bloom rejected a matching path: query {query:?} fuzzy={fuzzy} \
                             case_sensitive={case_sensitive} path {path:?}"
                        );
                    }
                }
            }
        }
    }

    #[test]
    fn test_char_mask_folds_unicode_case() {
        // `Ñ` folds to the same bits as `ñ` on both sides of the comparison.
        let upper = compute_char_mask("Ñ");
        let lower = compute_char_mask("ñ");
        assert_eq!(upper, lower);
        assert_ne!(upper, 0);

        let matcher = Matcher::new("Ñandú", vec!["Ñandú".to_string()], vec![], false, false);
        assert!(matcher.bloom_may_match(compute_char_mask("/home/user/ñandú.txt")));
        assert!(matcher.bloom_may_match(compute_char_mask("/home/user/ÑANDÚ.TXT")));
    }

    #[test]
    fn test_separator_mask_matches_char_mask() {
        assert_eq!(compute_char_mask("/"), PATH_SEPARATOR_MASK);
        assert_eq!(compute_char_mask("\\\\"), PATH_SEPARATOR_MASK);
    }

    #[test]
    fn test_char_mask_rejects_unrelated_paths() {
        let matcher = Matcher::new("xyz", vec!["xyz".to_string()], vec![], false, false);
        assert!(!matcher.bloom_may_match(compute_char_mask("/home/user/hello.txt")));
        assert!(matcher.bloom_may_match(compute_char_mask("/home/user/xyz.txt")));
        // Multi-token: every token's characters must be present.
        let matcher = Matcher::new(
            "src main",
            vec!["src".to_string(), "main".to_string()],
            vec![],
            false,
            false,
        );
        assert!(!matcher.bloom_may_match(compute_char_mask("/home/user/src/lib.rs")));
        assert!(matcher.bloom_may_match(compute_char_mask("/home/user/src/main.rs")));
    }

    #[test]
    fn test_char_mask_of_empty_query_matches_everything() {
        let matcher = Matcher::new("", vec![], vec![], false, false);
        assert_eq!(matcher.query_mask(), 0);
        assert!(matcher.bloom_may_match(0));
        assert!(matcher.bloom_may_match(compute_char_mask("/anything")));
    }

    #[cfg(test)]
    mod fuzzy_tests {
        use super::*;
        use proptest::prelude::*;

        proptest! {
            #[test]
            fn test_matcher_fuzzy_idempotent(query in "\\PC*", text in "\\PC*", cs in proptest::bool::ANY) {
                let tokens = query.split_whitespace().map(|s| s.to_string()).collect::<Vec<_>>();
                let matcher = Matcher::new(&query, tokens.clone(), vec![], true, cs);
                let _ = matcher.matches(&text);
            }

            #[test]
            fn test_matcher_multi_token_idempotent(query in "\\PC*", text in "\\PC*", cs in proptest::bool::ANY) {
                let tokens = query.split_whitespace().map(|s| s.to_string()).collect::<Vec<_>>();
                let matcher = Matcher::new(&query, tokens.clone(), vec![], false, cs);
                let _ = matcher.matches(&text);
            }
        }
    }
}
