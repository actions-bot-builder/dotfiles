//! Lightweight RFC 822/MIME parsing for Gmail message notifications.
//!
//! This intentionally handles only what the quick viewer needs: decoded
//! Subject/From headers and the preferred text/plain (or stripped HTML) body.
//! Base64, quoted-printable, RFC 2047 encoded words, multipart/alternative and
//! multipart/mixed are covered without pulling in a full mail parser.

use base64::Engine as _;
use std::collections::HashMap;

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct ParsedMail {
    pub subject: String,
    pub from: String,
    pub body: String,
}

pub fn parse_mail(raw: &[u8], max_body_bytes: usize) -> ParsedMail {
    let (header_bytes, body_bytes) = split_header_body(raw);
    let headers = parse_headers(header_bytes);
    let subject = header_value(&headers, "subject")
        .map(|value| decode_encoded_words(value))
        .map(|value| value.trim().to_string())
        .filter(|value| !value.is_empty())
        .unwrap_or_else(|| "(no subject)".to_string());
    let from = header_value(&headers, "from")
        .map(|value| decode_encoded_words(value))
        .map(|value| value.trim().to_string())
        .filter(|value| !value.is_empty())
        .unwrap_or_else(|| "(unknown sender)".to_string());

    let mut collected = PartText::default();
    collect_text(&headers, body_bytes, &mut collected, 0);
    let body = match collected.plain {
        Some(text) if !text.trim().is_empty() => normalize_plain(&text),
        _ => collected
            .html
            .map(|html| html_to_text(&html))
            .unwrap_or_default(),
    };
    ParsedMail {
        subject,
        from,
        body: truncate_body(body, max_body_bytes),
    }
}

fn split_header_body(raw: &[u8]) -> (&[u8], &[u8]) {
    let mut line_start = 0usize;
    let mut index = 0usize;
    while index < raw.len() {
        if raw[index] == b'\n' {
            let mut line_end = index;
            if line_end > line_start && raw[line_end - 1] == b'\r' {
                line_end -= 1;
            }
            if line_end == line_start {
                let header_end = line_start.saturating_sub(
                    usize::from(line_start > 0 && raw[line_start - 1] == b'\r'),
                );
                return (&raw[..header_end], &raw[index + 1..]);
            }
            line_start = index + 1;
        }
        index += 1;
    }
    (raw, &[])
}

fn parse_headers(block: &[u8]) -> Vec<(String, String)> {
    let text = String::from_utf8_lossy(block);
    let mut headers: Vec<(String, String)> = Vec::new();
    for raw_line in text.split('\n') {
        let line = raw_line.strip_suffix('\r').unwrap_or(raw_line);
        if line.starts_with(' ') || line.starts_with('\t') {
            if let Some((_, value)) = headers.last_mut() {
                if !value.is_empty() {
                    value.push(' ');
                }
                value.push_str(line.trim());
            }
            continue;
        }
        let Some((name, value)) = line.split_once(':') else {
            continue;
        };
        let name = name.trim().to_ascii_lowercase();
        if name.is_empty() {
            continue;
        }
        headers.push((name, value.trim().to_string()));
    }
    headers
}

fn header_value<'a>(headers: &'a [(String, String)], name: &str) -> Option<&'a str> {
    headers
        .iter()
        .find(|(key, _)| key.eq_ignore_ascii_case(name))
        .map(|(_, value)| value.as_str())
}

fn parse_content_type(value: Option<&str>) -> (String, HashMap<String, String>) {
    let mut params = HashMap::new();
    let Some(value) = value else {
        return ("text/plain".to_string(), params);
    };
    let mut parts = value.split(';');
    let mut mime = parts
        .next()
        .unwrap_or("text/plain")
        .trim()
        .to_ascii_lowercase();
    if !mime.contains('/') {
        mime = "text/plain".to_string();
    }
    for part in parts {
        let Some((key, value)) = part.split_once('=') else {
            continue;
        };
        let key = key.trim().to_ascii_lowercase();
        let value = value.trim();
        let value = if let Some(quoted) = value.strip_prefix('"') {
            let quoted = quoted.strip_suffix('"').unwrap_or(quoted);
            quoted.replace("\\\"", "\"").replace("\\\\", "\\")
        } else {
            value.to_string()
        };
        if !key.is_empty() {
            params.insert(key, value);
        }
    }
    (mime, params)
}

#[derive(Default)]
struct PartText {
    plain: Option<String>,
    html: Option<String>,
}

fn collect_text(
    headers: &[(String, String)],
    body: &[u8],
    collected: &mut PartText,
    depth: usize,
) {
    if depth > 8 {
        return;
    }
    if let Some(disposition) = header_value(headers, "content-disposition") {
        let disposition = disposition.trim_start().to_ascii_lowercase();
        if disposition.starts_with("attachment") {
            return;
        }
    }
    let (mime, params) = parse_content_type(header_value(headers, "content-type"));
    if mime.starts_with("multipart/") {
        let boundary = params.get("boundary").map(String::as_str).unwrap_or("");
        if !boundary.is_empty() {
            for part in split_multipart(body, boundary) {
                let (part_headers_bytes, part_body) = split_header_body(part);
                let part_headers = parse_headers(part_headers_bytes);
                collect_text(&part_headers, part_body, collected, depth + 1);
            }
        }
        return;
    }

    // Skip binary/non-text parts and already populated bodies to keep CPU and RAM minimal.
    if mime != "text/plain" && mime != "text/html" {
        return;
    }
    if mime == "text/plain"
        && collected
            .plain
            .as_ref()
            .is_some_and(|existing| !existing.trim().is_empty())
    {
        return;
    }
    if mime == "text/html"
        && collected
            .html
            .as_ref()
            .is_some_and(|existing| !existing.trim().is_empty())
    {
        return;
    }

    let encoding = header_value(headers, "content-transfer-encoding")
        .unwrap_or("7bit")
        .trim()
        .to_ascii_lowercase();
    let charset = params
        .get("charset")
        .map(String::as_str)
        .unwrap_or("utf-8");
    let decoded = decode_transfer(body, &encoding);
    let text = decode_charset(&decoded, charset);

    if mime == "text/plain" {
        if collected
            .plain
            .as_ref()
            .is_none_or(|existing| existing.trim().is_empty())
        {
            collected.plain = Some(text);
        }
    } else if mime == "text/html"
        && collected
            .html
            .as_ref()
            .is_none_or(|existing| existing.trim().is_empty())
    {
        collected.html = Some(text);
    }
}

fn split_multipart<'a>(body: &'a [u8], boundary: &str) -> Vec<&'a [u8]> {
    let delimiter = format!("--{boundary}");
    let delimiter = delimiter.as_bytes();
    let mut parts = Vec::new();
    let mut part_start: Option<usize> = None;
    let mut line_start = 0usize;
    while line_start <= body.len() {
        let line_end = body[line_start..]
            .iter()
            .position(|&byte| byte == b'\n')
            .map(|offset| line_start + offset);
        let next_start = line_end.map(|index| index + 1).unwrap_or(body.len());
        let content_end = match line_end {
            Some(index)
                if index > line_start && body[index - 1] == b'\r' =>
            {
                index - 1
            }
            Some(index) => index,
            None => body.len(),
        };
        let line = &body[line_start..content_end];
        if let Some(rest) = line.strip_prefix(delimiter) {
            let closing = rest.starts_with(b"--");
            if closing || rest.iter().all(|byte| byte.is_ascii_whitespace()) {
                if let Some(start) = part_start {
                    let mut end = line_start;
                    if end >= 2 && &body[end - 2..end] == b"\r\n" {
                        end -= 2;
                    } else if end >= 1 && body[end - 1] == b'\n' {
                        end -= 1;
                    }
                    if end >= start {
                        parts.push(&body[start..end]);
                    }
                }
                if closing {
                    break;
                }
                part_start = Some(next_start);
            }
        }
        let Some(_) = line_end else {
            break;
        };
        line_start = next_start;
    }
    parts
}

fn decode_transfer(body: &[u8], encoding: &str) -> Vec<u8> {
    match encoding {
        "base64" => {
            let compact: Vec<u8> = body
                .iter()
                .copied()
                .filter(|byte| !byte.is_ascii_whitespace())
                .collect();
            base64::engine::general_purpose::STANDARD
                .decode(&compact)
                .or_else(|_| base64::engine::general_purpose::STANDARD_NO_PAD.decode(&compact))
                .unwrap_or_else(|_| body.to_vec())
        }
        "quoted-printable" => decode_quoted_printable(body),
        _ => body.to_vec(),
    }
}

fn decode_quoted_printable(body: &[u8]) -> Vec<u8> {
    let mut out = Vec::with_capacity(body.len());
    let mut index = 0usize;
    while index < body.len() {
        if body[index] == b'=' {
            if index + 2 < body.len() && body[index + 1] == b'\r' && body[index + 2] == b'\n' {
                index += 3;
                continue;
            }
            if index + 1 < body.len() && body[index + 1] == b'\n' {
                index += 2;
                continue;
            }
            if index + 2 < body.len() {
                if let (Some(high), Some(low)) =
                    (hex_value(body[index + 1]), hex_value(body[index + 2]))
                {
                    out.push((high << 4) | low);
                    index += 3;
                    continue;
                }
            }
        }
        out.push(body[index]);
        index += 1;
    }
    out
}

fn hex_value(byte: u8) -> Option<u8> {
    match byte {
        b'0'..=b'9' => Some(byte - b'0'),
        b'a'..=b'f' => Some(byte - b'a' + 10),
        b'A'..=b'F' => Some(byte - b'A' + 10),
        _ => None,
    }
}

fn decode_encoded_words(value: &str) -> String {
    let mut out = String::new();
    let mut pending_whitespace = String::new();
    let mut last_was_encoded = false;
    let mut index = 0usize;
    while index < value.len() {
        if value[index..].starts_with("=?") {
            if let Some((consumed, decoded)) = parse_encoded_word(&value[index..]) {
                if !last_was_encoded {
                    out.push_str(&pending_whitespace);
                }
                pending_whitespace.clear();
                out.push_str(&decoded);
                last_was_encoded = true;
                index += consumed;
                continue;
            }
        }
        let character = value[index..].chars().next().expect("valid char boundary");
        if character.is_whitespace() {
            pending_whitespace.push(character);
        } else {
            out.push_str(&pending_whitespace);
            pending_whitespace.clear();
            out.push(character);
            last_was_encoded = false;
        }
        index += character.len_utf8();
    }
    out.push_str(&pending_whitespace);
    out
}

fn parse_encoded_word(input: &str) -> Option<(usize, String)> {
    let rest = input.strip_prefix("=?")?;
    let charset_end = rest.find('?')?;
    let charset = &rest[..charset_end];
    let rest = &rest[charset_end + 1..];
    let encoding_end = rest.find('?')?;
    let encoding = &rest[..encoding_end];
    if encoding.len() != 1 {
        return None;
    }
    let rest = &rest[encoding_end + 1..];
    let text_end = rest.find("?=")?;
    let text = &rest[..text_end];
    if charset.is_empty() || text.bytes().any(|byte| byte.is_ascii_whitespace()) {
        return None;
    }
    let bytes = match encoding.as_bytes()[0].to_ascii_lowercase() {
        b'b' => base64::engine::general_purpose::STANDARD
            .decode(text)
            .or_else(|_| base64::engine::general_purpose::STANDARD_NO_PAD.decode(text))
            .ok()?,
        b'q' => decode_q_encoding(text.as_bytes()),
        _ => return None,
    };
    let consumed = input.len() - rest[text_end + 2..].len();
    Some((consumed, decode_charset(&bytes, charset)))
}

fn decode_q_encoding(input: &[u8]) -> Vec<u8> {
    let mut out = Vec::with_capacity(input.len());
    let mut index = 0usize;
    while index < input.len() {
        if input[index] == b'_' {
            out.push(b' ');
            index += 1;
        } else if input[index] == b'=' && index + 2 < input.len() {
            if let (Some(high), Some(low)) =
                (hex_value(input[index + 1]), hex_value(input[index + 2]))
            {
                out.push((high << 4) | low);
                index += 3;
                continue;
            }
            out.push(input[index]);
            index += 1;
        } else {
            out.push(input[index]);
            index += 1;
        }
    }
    out
}

fn decode_charset(bytes: &[u8], charset: &str) -> String {
    let charset = charset.trim().to_ascii_lowercase();
    match charset.as_str() {
        "iso-8859-1" | "iso8859-1" | "latin1" | "latin-1" => {
            bytes.iter().map(|&byte| char::from(byte)).collect()
        }
        "windows-1252" | "cp1252" => bytes.iter().map(|&byte| cp1252_char(byte)).collect(),
        _ => match std::str::from_utf8(bytes) {
            Ok(text) => text.to_string(),
            Err(_) => bytes.iter().map(|&byte| cp1252_char(byte)).collect(),
        },
    }
}

fn cp1252_char(byte: u8) -> char {
    match byte {
        0x80 => '€',
        0x82 => '‚',
        0x83 => 'ƒ',
        0x84 => '„',
        0x85 => '…',
        0x86 => '†',
        0x87 => '‡',
        0x88 => 'ˆ',
        0x89 => '‰',
        0x8A => 'Š',
        0x8B => '‹',
        0x8C => 'Œ',
        0x8E => 'Ž',
        0x91 => '‘',
        0x92 => '’',
        0x93 => '“',
        0x94 => '”',
        0x95 => '•',
        0x96 => '–',
        0x97 => '—',
        0x98 => '˜',
        0x99 => '™',
        0x9A => 'š',
        0x9B => '›',
        0x9C => 'œ',
        0x9E => 'ž',
        0x9F => 'Ÿ',
        other => char::from(other),
    }
}

fn html_to_text(html: &str) -> String {
    let lower = html.to_ascii_lowercase();
    let bytes = html.as_bytes();
    let lower_bytes = lower.as_bytes();
    let mut out = String::with_capacity(html.len());
    let mut index = 0usize;
    while index < bytes.len() {
        if lower_bytes[index] == b'<' {
            if let Some(offset) = lower[index..].find('>') {
                let tag_end = index + offset;
                let tag = lower[index + 1..tag_end].trim();
                let name = tag
                    .trim_start_matches('/')
                    .split(|character: char| character.is_ascii_whitespace() || character == '/')
                    .next()
                    .unwrap_or("");
                if name == "style" || name == "script" {
                    let closing = format!("</{name}");
                    if let Some(close_offset) = lower[tag_end + 1..].find(&closing) {
                        let close_start = tag_end + 1 + close_offset;
                        if let Some(gt_offset) = lower[close_start..].find('>') {
                            index = close_start + gt_offset + 1;
                            continue;
                        }
                    }
                }
                if matches!(
                    name,
                    "br" | "p" | "div" | "li" | "tr" | "h1" | "h2" | "h3" | "h4" | "h5" | "h6"
                        | "blockquote"
                        | "pre"
                        | "table"
                        | "hr"
                ) && !out.ends_with('\n')
                {
                    out.push('\n');
                }
                index = tag_end + 1;
                continue;
            }
        } else if bytes[index] == b'&' {
            let search_end = bytes.len().min(index + 36);
            if let Some(semicolon_offset) = bytes[index..search_end]
                .iter()
                .position(|&byte| byte == b';')
            {
                let entity = &html[index + 1..index + semicolon_offset];
                if let Some(decoded) = decode_entity(entity) {
                    if let DecodedEntity::Char(character) = decoded {
                        out.push(character);
                    }
                    index += semicolon_offset + 1;
                    continue;
                }
            }
        }
        let character = html[index..].chars().next().expect("valid char boundary");
        out.push(character);
        index += character.len_utf8();
    }

    let mut lines: Vec<String> = Vec::new();
    for raw_line in out.lines() {
        let line = raw_line.split_whitespace().collect::<Vec<_>>().join(" ");
        lines.push(line);
    }
    while lines.first().is_some_and(String::is_empty) {
        lines.remove(0);
    }
    while lines.last().is_some_and(String::is_empty) {
        lines.pop();
    }
    let mut normalized: Vec<String> = Vec::with_capacity(lines.len());
    let mut previous_blank = false;
    for line in lines {
        if line.is_empty() {
            if previous_blank {
                continue;
            }
            previous_blank = true;
        } else {
            previous_blank = false;
        }
        normalized.push(line);
    }
    normalized.join("\n")
}

enum DecodedEntity {
    Char(char),
    Empty,
}

fn decode_entity(entity: &str) -> Option<DecodedEntity> {
    if let Some(numeric) = entity.strip_prefix('#') {
        let value = if let Some(hex) = numeric
            .strip_prefix('x')
            .or_else(|| numeric.strip_prefix('X'))
        {
            u32::from_str_radix(hex, 16).ok()?
        } else {
            numeric.parse::<u32>().ok()?
        };
        let mapped = if (0x80..=0x9F).contains(&value) {
            cp1252_char(value as u8)
        } else {
            char::from_u32(value)?
        };
        return (!mapped.is_control() || matches!(mapped, '\n' | '\t'))
            .then_some(DecodedEntity::Char(mapped));
    }

    if let Some(decoded) = decode_named_entity(entity) {
        return Some(decoded);
    }

    // Keep case-insensitive matching for unambiguous XML/common entities.
    match entity.to_ascii_lowercase().as_str() {
        "amp" => Some(DecodedEntity::Char('&')),
        "lt" => Some(DecodedEntity::Char('<')),
        "gt" => Some(DecodedEntity::Char('>')),
        "quot" => Some(DecodedEntity::Char('"')),
        "apos" => Some(DecodedEntity::Char('\'')),
        "nbsp" => Some(DecodedEntity::Char(' ')),
        "copy" => Some(DecodedEntity::Char('\u{00A9}')),
        "reg" => Some(DecodedEntity::Char('\u{00AE}')),
        "trade" => Some(DecodedEntity::Char('\u{2122}')),
        _ => None,
    }
}

fn decode_named_entity(entity: &str) -> Option<DecodedEntity> {
    match entity {
        "shy" | "zwnj" | "zwj" | "lrm" | "rlm" => return Some(DecodedEntity::Empty),
        _ => {}
    }

    let character = match entity {
        "amp" => '&',
        "lt" => '<',
        "gt" => '>',
        "quot" => '"',
        "apos" => '\'',
        "nbsp" | "ensp" | "emsp" | "thinsp" => ' ',
        // Latin-1 Supplement (U+00A1..=U+00FF)
        "iexcl" => '\u{00A1}',
        "cent" => '\u{00A2}',
        "pound" => '\u{00A3}',
        "curren" => '\u{00A4}',
        "yen" => '\u{00A5}',
        "brvbar" => '\u{00A6}',
        "sect" => '\u{00A7}',
        "uml" => '\u{00A8}',
        "copy" => '\u{00A9}',
        "ordf" => '\u{00AA}',
        "laquo" => '\u{00AB}',
        "not" => '\u{00AC}',
        "reg" => '\u{00AE}',
        "macr" => '\u{00AF}',
        "deg" => '\u{00B0}',
        "plusmn" => '\u{00B1}',
        "sup2" => '\u{00B2}',
        "sup3" => '\u{00B3}',
        "acute" => '\u{00B4}',
        "micro" => '\u{00B5}',
        "para" => '\u{00B6}',
        "middot" => '\u{00B7}',
        "cedil" => '\u{00B8}',
        "sup1" => '\u{00B9}',
        "ordm" => '\u{00BA}',
        "raquo" => '\u{00BB}',
        "frac14" => '\u{00BC}',
        "frac12" => '\u{00BD}',
        "frac34" => '\u{00BE}',
        "iquest" => '\u{00BF}',
        "Agrave" => '\u{00C0}',
        "Aacute" => '\u{00C1}',
        "Acirc" => '\u{00C2}',
        "Atilde" => '\u{00C3}',
        "Auml" => '\u{00C4}',
        "Aring" => '\u{00C5}',
        "AElig" => '\u{00C6}',
        "Ccedil" => '\u{00C7}',
        "Egrave" => '\u{00C8}',
        "Eacute" => '\u{00C9}',
        "Ecirc" => '\u{00CA}',
        "Euml" => '\u{00CB}',
        "Igrave" => '\u{00CC}',
        "Iacute" => '\u{00CD}',
        "Icirc" => '\u{00CE}',
        "Iuml" => '\u{00CF}',
        "ETH" => '\u{00D0}',
        "Ntilde" => '\u{00D1}',
        "Ograve" => '\u{00D2}',
        "Oacute" => '\u{00D3}',
        "Ocirc" => '\u{00D4}',
        "Otilde" => '\u{00D5}',
        "Ouml" => '\u{00D6}',
        "times" => '\u{00D7}',
        "Oslash" => '\u{00D8}',
        "Ugrave" => '\u{00D9}',
        "Uacute" => '\u{00DA}',
        "Ucirc" => '\u{00DB}',
        "Uuml" => '\u{00DC}',
        "Yacute" => '\u{00DD}',
        "THORN" => '\u{00DE}',
        "szlig" => '\u{00DF}',
        "agrave" => '\u{00E0}',
        "aacute" => '\u{00E1}',
        "acirc" => '\u{00E2}',
        "atilde" => '\u{00E3}',
        "auml" => '\u{00E4}',
        "aring" => '\u{00E5}',
        "aelig" => '\u{00E6}',
        "ccedil" => '\u{00E7}',
        "egrave" => '\u{00E8}',
        "eacute" => '\u{00E9}',
        "ecirc" => '\u{00EA}',
        "euml" => '\u{00EB}',
        "igrave" => '\u{00EC}',
        "iacute" => '\u{00ED}',
        "icirc" => '\u{00EE}',
        "iuml" => '\u{00EF}',
        "eth" => '\u{00F0}',
        "ntilde" => '\u{00F1}',
        "ograve" => '\u{00F2}',
        "oacute" => '\u{00F3}',
        "ocirc" => '\u{00F4}',
        "otilde" => '\u{00F5}',
        "ouml" => '\u{00F6}',
        "divide" => '\u{00F7}',
        "oslash" => '\u{00F8}',
        "ugrave" => '\u{00F9}',
        "uacute" => '\u{00FA}',
        "ucirc" => '\u{00FB}',
        "uuml" => '\u{00FC}',
        "yacute" => '\u{00FD}',
        "thorn" => '\u{00FE}',
        "yuml" => '\u{00FF}',
        // Latin Extended and spacing modifiers
        "OElig" => '\u{0152}',
        "oelig" => '\u{0153}',
        "Scaron" => '\u{0160}',
        "scaron" => '\u{0161}',
        "Yuml" => '\u{0178}',
        "fnof" => '\u{0192}',
        "circ" => '\u{02C6}',
        "tilde" => '\u{02DC}',
        // Greek
        "Alpha" => '\u{0391}',
        "Beta" => '\u{0392}',
        "Gamma" => '\u{0393}',
        "Delta" => '\u{0394}',
        "Epsilon" => '\u{0395}',
        "Zeta" => '\u{0396}',
        "Eta" => '\u{0397}',
        "Theta" => '\u{0398}',
        "Iota" => '\u{0399}',
        "Kappa" => '\u{039A}',
        "Lambda" => '\u{039B}',
        "Mu" => '\u{039C}',
        "Nu" => '\u{039D}',
        "Xi" => '\u{039E}',
        "Omicron" => '\u{039F}',
        "Pi" => '\u{03A0}',
        "Rho" => '\u{03A1}',
        "Sigma" => '\u{03A3}',
        "Tau" => '\u{03A4}',
        "Upsilon" => '\u{03A5}',
        "Phi" => '\u{03A6}',
        "Chi" => '\u{03A7}',
        "Psi" => '\u{03A8}',
        "Omega" => '\u{03A9}',
        "alpha" => '\u{03B1}',
        "beta" => '\u{03B2}',
        "gamma" => '\u{03B3}',
        "delta" => '\u{03B4}',
        "epsilon" => '\u{03B5}',
        "zeta" => '\u{03B6}',
        "eta" => '\u{03B7}',
        "theta" => '\u{03B8}',
        "iota" => '\u{03B9}',
        "kappa" => '\u{03BA}',
        "lambda" => '\u{03BB}',
        "mu" => '\u{03BC}',
        "nu" => '\u{03BD}',
        "xi" => '\u{03BE}',
        "omicron" => '\u{03BF}',
        "pi" => '\u{03C0}',
        "rho" => '\u{03C1}',
        "sigmaf" => '\u{03C2}',
        "sigma" => '\u{03C3}',
        "tau" => '\u{03C4}',
        "upsilon" => '\u{03C5}',
        "phi" => '\u{03C6}',
        "chi" => '\u{03C7}',
        "psi" => '\u{03C8}',
        "omega" => '\u{03C9}',
        "thetasym" => '\u{03D1}',
        "upsih" => '\u{03D2}',
        "piv" => '\u{03D6}',
        // Punctuation, currency, arrows, math, symbols
        "ndash" => '\u{2013}',
        "mdash" => '\u{2014}',
        "lsquo" => '\u{2018}',
        "rsquo" => '\u{2019}',
        "sbquo" => '\u{201A}',
        "ldquo" => '\u{201C}',
        "rdquo" => '\u{201D}',
        "bdquo" => '\u{201E}',
        "dagger" => '\u{2020}',
        "Dagger" => '\u{2021}',
        "bull" => '\u{2022}',
        "hellip" => '\u{2026}',
        "permil" => '\u{2030}',
        "prime" => '\u{2032}',
        "Prime" => '\u{2033}',
        "lsaquo" => '\u{2039}',
        "rsaquo" => '\u{203A}',
        "oline" => '\u{203E}',
        "frasl" => '\u{2044}',
        "euro" => '\u{20AC}',
        "image" => '\u{2111}',
        "weierp" => '\u{2118}',
        "real" => '\u{211C}',
        "trade" => '\u{2122}',
        "alefsym" => '\u{2135}',
        "larr" => '\u{2190}',
        "uarr" => '\u{2191}',
        "rarr" => '\u{2192}',
        "darr" => '\u{2193}',
        "harr" => '\u{2194}',
        "crarr" => '\u{21B5}',
        "lArr" => '\u{21D0}',
        "uArr" => '\u{21D1}',
        "rArr" => '\u{21D2}',
        "dArr" => '\u{21D3}',
        "hArr" => '\u{21D4}',
        "forall" => '\u{2200}',
        "part" => '\u{2202}',
        "exist" => '\u{2203}',
        "empty" => '\u{2205}',
        "nabla" => '\u{2207}',
        "isin" => '\u{2208}',
        "notin" => '\u{2209}',
        "ni" => '\u{220B}',
        "prod" => '\u{220F}',
        "sum" => '\u{2211}',
        "minus" => '\u{2212}',
        "lowast" => '\u{2217}',
        "radic" => '\u{221A}',
        "prop" => '\u{221D}',
        "infin" => '\u{221E}',
        "ang" => '\u{2220}',
        "and" => '\u{2227}',
        "or" => '\u{2228}',
        "cap" => '\u{2229}',
        "cup" => '\u{222A}',
        "int" => '\u{222B}',
        "there4" => '\u{2234}',
        "sim" => '\u{223C}',
        "cong" => '\u{2245}',
        "asymp" => '\u{2248}',
        "ne" => '\u{2260}',
        "equiv" => '\u{2261}',
        "le" => '\u{2264}',
        "ge" => '\u{2265}',
        "sub" => '\u{2282}',
        "sup" => '\u{2283}',
        "nsub" => '\u{2284}',
        "sube" => '\u{2286}',
        "supe" => '\u{2287}',
        "oplus" => '\u{2295}',
        "otimes" => '\u{2297}',
        "perp" => '\u{22A5}',
        "sdot" => '\u{22C5}',
        "lceil" => '\u{2308}',
        "rceil" => '\u{2309}',
        "lfloor" => '\u{230A}',
        "rfloor" => '\u{230B}',
        "lang" => '\u{2329}',
        "rang" => '\u{232A}',
        "loz" => '\u{25CA}',
        "spades" => '\u{2660}',
        "clubs" => '\u{2663}',
        "hearts" => '\u{2665}',
        "diams" => '\u{2666}',
        "check" => '\u{2713}',
        "cross" => '\u{2717}',
        _ => return None,
    };
    Some(DecodedEntity::Char(character))
}

fn normalize_plain(text: &str) -> String {
    let text = text.replace("\r\n", "\n").replace('\r', "\n");
    let mut text = text.trim_matches('\n').to_string();
    let lines: Vec<&str> = text.lines().collect();
    let mut start = 0usize;
    let mut end = lines.len();
    while start < end && lines[start].trim().is_empty() {
        start += 1;
    }
    while end > start && lines[end - 1].trim().is_empty() {
        end -= 1;
    }
    text = lines[start..end]
        .iter()
        .map(|line| line.trim_end())
        .collect::<Vec<_>>()
        .join("\n");
    text.trim_end().to_string()
}

fn truncate_body(mut body: String, max_body_bytes: usize) -> String {
    let limit = max_body_bytes.max(1);
    if body.len() <= limit {
        return body;
    }
    let mut cut = limit;
    while cut > 0 && !body.is_char_boundary(cut) {
        cut -= 1;
    }
    body.truncate(cut);
    body.push_str("\n…");
    body
}

#[cfg(test)]
mod tests {
    use super::parse_mail;

    #[test]
    fn decodes_encoded_headers_folded_lines_and_plain_body() {
        let raw = concat!(
            "From: =?UTF-8?Q?Alice_Smith?= <alice@example.com>\r\n",
            "Subject: =?UTF-8?B?SGVsbG8g8J+Riw==?=\r\n",
            " =?UTF-8?Q?_world?=\r\n",
            "Content-Type: text/plain; charset=UTF-8\r\n",
            "\r\n",
            "First line\r\n",
            "Second line  \r\n\r\n"
        );
        let mail = parse_mail(raw.as_bytes(), 4096);
        assert_eq!(mail.subject, "Hello 👋 world");
        assert_eq!(mail.from, "Alice Smith <alice@example.com>");
        assert_eq!(mail.body, "First line\nSecond line");
    }

    #[test]
    fn prefers_text_plain_from_multipart_alternative_without_mime_dependency() {
        let raw = concat!(
            "Subject: Multipart\r\n",
            "From: sender@example.com\r\n",
            "Content-Type: multipart/alternative; boundary=\"alt-boundary\"\r\n",
            "\r\n",
            "--alt-boundary\r\n",
            "Content-Type: text/plain; charset=utf-8\r\n",
            "Content-Transfer-Encoding: quoted-printable\r\n",
            "\r\n",
            "Plain =E2=9C=93 body=\r\n",
            " joined\r\n",
            "--alt-boundary\r\n",
            "Content-Type: text/html; charset=utf-8\r\n",
            "Content-Transfer-Encoding: base64\r\n",
            "\r\n",
            "PGI+SFRNTDwvYj4=\r\n",
            "--alt-boundary--\r\n"
        );
        let mail = parse_mail(raw.as_bytes(), 4096);
        assert_eq!(mail.subject, "Multipart");
        assert_eq!(mail.body, "Plain ✓ body joined");
    }

    #[test]
    fn strips_html_when_no_plain_part_exists_and_skips_attachments() {
        let raw = concat!(
            "Subject: HTML\r\n",
            "From: sender@example.com\r\n",
            "Content-Type: multipart/mixed; boundary=mix\r\n",
            "\r\n",
            "--mix\r\n",
            "Content-Type: text/html; charset=utf-8\r\n",
            "\r\n",
            "<style>.hidden { color: red; }</style><p>Hello&nbsp;<b>world</b> &amp; friends</p>",
            "<script>alert(1)</script><div>Second&nbsp;line</div><br>Third\r\n",
            "--mix\r\n",
            "Content-Type: text/plain\r\n",
            "Content-Disposition: attachment; filename=notes.txt\r\n",
            "\r\n",
            "attachment text\r\n",
            "--mix--\r\n"
        );
        let mail = parse_mail(raw.as_bytes(), 4096);
        assert_eq!(mail.body, "Hello world & friends\nSecond line\nThird");
    }

    #[test]
    fn decodes_base64_body_and_truncates_at_a_char_boundary() {
        let raw = concat!(
            "Subject: \r\n",
            "From: \r\n",
            "Content-Type: text/plain; charset=utf-8\r\n",
            "Content-Transfer-Encoding: base64\r\n",
            "\r\n",
            "aGVsbG8gd29ybGQ=\r\n"
        );
        let mail = parse_mail(raw.as_bytes(), 4096);
        assert_eq!(mail.subject, "(no subject)");
        assert_eq!(mail.from, "(unknown sender)");
        assert_eq!(mail.body, "hello world");

        let long = format!(
            "Subject: Long\r\nFrom: x@example.com\r\n\r\n{}",
            "é".repeat(200)
        );
        let truncated = parse_mail(long.as_bytes(), 50);
        assert!(truncated.body.ends_with("\n…"));
        assert!(truncated.body.len() <= 50 + "\n…".len());
        assert!(truncated.body.starts_with('é'));
    }

    #[test]
    fn html_entity_scan_handles_utf8_boundary_and_skips_non_text_parts() {
        let raw = concat!(
            "Subject: Social UTF-8\r\n",
            "From: social@example.com\r\n",
            "Content-Type: multipart/mixed; boundary=b\r\n",
            "\r\n",
            "--b\r\n",
            "Content-Type: image/png\r\n",
            "Content-Transfer-Encoding: base64\r\n",
            "\r\n",
            "iVBORw0KGgoAAAANSUhEUgAAAAEAAAAB\r\n",
            "--b\r\n",
            "Content-Type: text/html; charset=utf-8\r\n",
            "\r\n",
            "<p>a & b 12345678 🎉&nbsp;ok</p>\r\n",
            "--b--\r\n"
        );
        let mail = parse_mail(raw.as_bytes(), 4096);
        assert!(mail.body.contains("a & b"));
        assert!(mail.body.contains("🎉 ok"));
        assert!(!mail.body.contains("iVBOR"));
    }

    #[test]
    fn decodes_html_named_case_sensitive_invisible_and_cp1252_numeric_entities() {
        let raw = concat!(
            "Subject: Entidades\r\n",
            "From: sender@example.com\r\n",
            "Content-Type: text/html; charset=utf-8\r\n",
            "\r\n",
            "<p>&Aacute;&aacute; &Eacute;&eacute; &Iacute;&iacute; &Oacute;&oacute; &Uacute;&uacute; &Ntilde;&ntilde; &Uuml;&uuml; &Ccedil;&ccedil;</p>",
            "<p>&iexcl;Hola&nbsp;se&ntilde;or!&nbsp;&iquest;C&oacute;mo est&aacute;? 1&ordm; 2&ordf; &laquo;ok&raquo; &acute; 10&euro; 20&deg; &bull; &OElig;&oelig; &Delta;&delta;</p>",
            "<p>re&shy;sume&zwnj;&zwj;&ensp;next</p>",
            "<p>&#233; &#x00C9; &#X00e1; &#146; &#150; &#128; &AMP;&COPY; &amp;aacute; &unknown; &#129; &#x; &#999999999;</p>"
        );
        let mail = parse_mail(raw.as_bytes(), 4096);
        assert_eq!(
            mail.body,
            concat!(
                "Áá Éé Íí Óó Úú Ññ Üü Çç\n",
                "¡Hola señor! ¿Cómo está? 1º 2ª «ok» ´ 10€ 20° • Œœ Δδ\n",
                "resume next\n",
                "é É á ’ – € &© &aacute; &unknown; &#129; &#x; &#999999999;"
            )
        );
    }
}
