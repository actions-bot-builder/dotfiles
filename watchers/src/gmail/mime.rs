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
            let search_end = bytes.len().min(index + 16);
            if let Some(semicolon_offset) = bytes[index..search_end]
                .iter()
                .position(|&byte| byte == b';')
            {
                let entity = &html[index + 1..index + semicolon_offset];
                if let Some(decoded) = decode_entity(entity) {
                    out.push(decoded);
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

fn decode_entity(entity: &str) -> Option<char> {
    let lower = entity.to_ascii_lowercase();
    match lower.as_str() {
        "amp" => Some('&'),
        "lt" => Some('<'),
        "gt" => Some('>'),
        "quot" => Some('"'),
        "apos" => Some('\''),
        "nbsp" => Some(' '),
        "ndash" => Some('–'),
        "mdash" => Some('—'),
        "hellip" => Some('…'),
        "lsquo" => Some('‘'),
        "rsquo" => Some('’'),
        "ldquo" => Some('“'),
        "rdquo" => Some('”'),
        "copy" => Some('©'),
        "reg" => Some('®'),
        "trade" => Some('™'),
        _ => {
            let numeric = lower.strip_prefix('#')?;
            let value = if let Some(hex) = numeric.strip_prefix('x') {
                u32::from_str_radix(hex, 16).ok()?
            } else {
                numeric.parse::<u32>().ok()?
            };
            char::from_u32(value).filter(|character| {
                !character.is_control() || matches!(character, '\n' | '\t')
            })
        }
    }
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
}
