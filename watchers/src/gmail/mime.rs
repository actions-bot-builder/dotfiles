//! Lightweight RFC 822/MIME parsing for Gmail message notifications.
//!
//! This intentionally handles only what the quick viewer needs: decoded
//! Subject/From headers, the preferred text/plain (or stripped HTML) body, and
//! an optional CommonMark-subset rendering of the HTML part for Slint's
//! StyledText. Base64, quoted-printable, RFC 2047 encoded words,
//! multipart/alternative and multipart/mixed are covered without pulling in a
//! full mail parser.

use base64::Engine as _;
use std::collections::HashMap;

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct ParsedMail {
    pub subject: String,
    pub from: String,
    pub body: String,
    /// Styled-markup rendering of the HTML part (CommonMark plus the `<u>` and
    /// `<font>` tags Slint supports). `None` when the mail has no HTML part.
    pub body_markdown: Option<String>,
    pub date_ms: Option<u64>,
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
    let date_ms = header_value(&headers, "date").and_then(parse_rfc2822_date);

    let mut collected = PartText::default();
    collect_text(&headers, body_bytes, &mut collected, 0);
    let body = match collected.plain.as_deref() {
        Some(text) if !text.trim().is_empty() => normalize_plain(text),
        _ => collected
            .html
            .as_deref()
            .map(html_to_text)
            .unwrap_or_default(),
    };
    let body_markdown = collected
        .html
        .as_deref()
        .filter(|html| !html.trim().is_empty())
        .and_then(|html| html_to_markdown(html, max_body_bytes));
    ParsedMail {
        subject,
        from,
        body: truncate_body(body, max_body_bytes),
        body_markdown,
        date_ms,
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

#[derive(Clone, Debug, Default, PartialEq, Eq)]
struct HtmlStyle {
    strong: bool,
    emphasis: bool,
    underline: bool,
    strike: bool,
    code: bool,
    link: Option<String>,
}

#[derive(Clone, Debug, PartialEq, Eq)]
enum HtmlToken {
    Text(String, HtmlStyle),
    Literal(String),
    Break,
}

fn html_to_markdown(html: &str, max_body_bytes: usize) -> Option<String> {
    let blocks = parse_html_blocks(html);
    let rendered = render_markdown_blocks(&blocks, max_body_bytes);
    (!rendered.trim().is_empty()).then_some(rendered)
}

fn parse_html_blocks(html: &str) -> Vec<Vec<HtmlToken>> {
    let bytes = html.as_bytes();
    let lower = html.to_ascii_lowercase();
    let mut blocks: Vec<Vec<HtmlToken>> = Vec::new();
    let mut block: Vec<HtmlToken> = Vec::new();
    let mut styles: Vec<(String, HtmlStyle)> = Vec::new();
    let mut style = HtmlStyle::default();
    let mut list_stack: Vec<Option<u32>> = Vec::new();
    let mut skip_tag: Option<String> = None;
    let mut pre_depth = 0usize;
    let mut index = 0usize;
    let mut text_start = 0usize;

    while index < bytes.len() {
        if bytes[index] != b'<' {
            index += 1;
            continue;
        }
        if index > text_start && skip_tag.is_none() {
            push_html_text(&mut block, &html[text_start..index], &style, pre_depth > 0);
        }
        if lower[index..].starts_with("<!--") {
            let end = lower[index + 4..]
                .find("-->")
                .map(|offset| index + 4 + offset + 3)
                .unwrap_or(bytes.len());
            index = end;
            text_start = index;
            continue;
        }
        let Some(offset) = lower[index..].find('>') else {
            break;
        };
        let tag_end = index + offset;
        let raw_tag = html[index + 1..tag_end].trim();
        let tag_lower = raw_tag.to_ascii_lowercase();
        let closing = tag_lower.starts_with('/');
        let name = tag_lower
            .trim_start_matches('/')
            .split(|character: char| character.is_ascii_whitespace() || character == '/')
            .next()
            .unwrap_or("")
            .to_string();
        let self_closing = tag_lower.ends_with('/')
            || matches!(
                name.as_str(),
                "br" | "hr"
                    | "img"
                    | "meta"
                    | "link"
                    | "input"
                    | "wbr"
                    | "col"
                    | "area"
                    | "base"
                    | "embed"
                    | "param"
                    | "source"
                    | "track"
            );
        index = tag_end + 1;
        text_start = index;

        if let Some(skip) = skip_tag.as_deref() {
            if closing && name == skip {
                skip_tag = None;
            }
            continue;
        }
        if name.is_empty() || name.starts_with('!') || name.starts_with('?') {
            continue;
        }
        if !closing
            && !self_closing
            && matches!(
                name.as_str(),
                "script" | "style" | "head" | "title" | "template" | "noscript"
            )
        {
            skip_tag = Some(name);
            continue;
        }
        if !closing && name == "br" {
            block.push(HtmlToken::Break);
            continue;
        }
        if !closing && name == "hr" {
            flush_html_block(&mut blocks, &mut block);
            continue;
        }

        if closing {
            if matches!(
                name.as_str(),
                "b" | "strong"
                    | "i"
                    | "em"
                    | "u"
                    | "s"
                    | "strike"
                    | "del"
                    | "code"
                    | "tt"
                    | "kbd"
                    | "a"
                    | "h1"
                    | "h2"
                    | "h3"
                    | "h4"
                    | "h5"
                    | "h6"
            ) {
                pop_html_style(&mut styles, &mut style, &name);
                if name.starts_with('h') {
                    flush_html_block(&mut blocks, &mut block);
                }
            } else if matches!(name.as_str(), "ul" | "ol") {
                list_stack.pop();
                flush_html_block(&mut blocks, &mut block);
            } else if is_block_tag(&name) {
                if name == "pre" {
                    pre_depth = pre_depth.saturating_sub(1);
                }
                flush_html_block(&mut blocks, &mut block);
            }
            continue;
        }

        match name.as_str() {
            "b" | "strong" | "i" | "em" | "u" | "s" | "strike" | "del" | "code"
            | "tt" | "kbd" => start_html_style(&mut styles, &mut style, &name),
            "a" => {
                styles.push((name.clone(), style.clone()));
                style.link = html_attr(raw_tag, "href").and_then(|value| sanitize_link(&value));
            }
            "ul" => {
                flush_html_block(&mut blocks, &mut block);
                list_stack.push(None);
            }
            "ol" => {
                flush_html_block(&mut blocks, &mut block);
                list_stack.push(Some(0));
            }
            "li" => {
                flush_html_block(&mut blocks, &mut block);
                let prefix = match list_stack.last_mut() {
                    Some(Some(counter)) => {
                        *counter += 1;
                        format!("{}) ", *counter)
                    }
                    _ => "• ".to_string(),
                };
                block.push(HtmlToken::Literal(prefix));
            }
            "td" | "th" => {
                if !block.is_empty() {
                    block.push(HtmlToken::Literal("  ".to_string()));
                }
            }
            "h1" | "h2" | "h3" | "h4" | "h5" | "h6" => {
                flush_html_block(&mut blocks, &mut block);
                styles.push((name.clone(), style.clone()));
                style.strong = true;
            }
            "pre" => {
                flush_html_block(&mut blocks, &mut block);
                pre_depth += 1;
            }
            other if is_block_tag(other) => flush_html_block(&mut blocks, &mut block),
            _ => {}
        }
    }
    if text_start < bytes.len() && skip_tag.is_none() {
        push_html_text(&mut block, &html[text_start..], &style, pre_depth > 0);
    }
    flush_html_block(&mut blocks, &mut block);
    blocks
}

fn is_block_tag(name: &str) -> bool {
    matches!(
        name,
        "p" | "div"
            | "section"
            | "article"
            | "header"
            | "footer"
            | "main"
            | "aside"
            | "nav"
            | "h1"
            | "h2"
            | "h3"
            | "h4"
            | "h5"
            | "h6"
            | "blockquote"
            | "pre"
            | "table"
            | "thead"
            | "tbody"
            | "tfoot"
            | "tr"
            | "dt"
            | "dd"
            | "figure"
            | "figcaption"
            | "address"
            | "center"
    )
}

fn start_html_style(styles: &mut Vec<(String, HtmlStyle)>, style: &mut HtmlStyle, tag: &str) {
    styles.push((tag.to_string(), style.clone()));
    match tag {
        "b" | "strong" => style.strong = true,
        "i" | "em" => style.emphasis = true,
        "u" => style.underline = true,
        "s" | "strike" | "del" => style.strike = true,
        "code" | "tt" | "kbd" => style.code = true,
        _ => {}
    }
}

fn pop_html_style(styles: &mut Vec<(String, HtmlStyle)>, style: &mut HtmlStyle, tag: &str) {
    if let Some(position) = styles.iter().rposition(|(name, _)| name == tag) {
        let (_, previous) = styles.remove(position);
        styles.truncate(position);
        *style = previous;
    }
}

fn html_attr(tag: &str, attr: &str) -> Option<String> {
    let lower = tag.to_ascii_lowercase();
    let mut search = 0usize;
    while let Some(offset) = lower[search..].find(attr) {
        let start = search + offset;
        let before_ok = start == 0
            || matches!(
                lower.as_bytes()[start - 1],
                b' ' | b'\t' | b'\n' | b'\r' | b'/'
            );
        let after = start + attr.len();
        if before_ok && after < lower.len() {
            let rest = tag[after..].trim_start();
            if let Some(rest) = rest.strip_prefix('=') {
                let value = rest.trim_start();
                if let Some(rest) = value.strip_prefix('"') {
                    return rest.split('"').next().map(str::to_string);
                }
                if let Some(rest) = value.strip_prefix('\'') {
                    return rest.split('\'').next().map(str::to_string);
                }
                let value = value
                    .split(|character: char| character.is_ascii_whitespace() || character == '>')
                    .next()
                    .unwrap_or("");
                return Some(value.trim_end_matches('/').to_string());
            }
        }
        search = after;
    }
    None
}

fn sanitize_link(value: &str) -> Option<String> {
    let decoded = html_escape::decode_html_entities(value);
    let trimmed = decoded.trim();
    let lower = trimmed.to_ascii_lowercase();
    let safe_scheme = lower.starts_with("https://")
        || lower.starts_with("http://")
        || lower.starts_with("mailto:");
    let safe_chars = !trimmed.is_empty()
        && trimmed.len() <= 2048
        && !trimmed.chars().any(|character| {
            character.is_control()
                || character.is_whitespace()
                || matches!(
                    character,
                    '(' | ')' | '<' | '>' | '"' | '\'' | '`' | '[' | ']' | '\\'
                )
        });
    (safe_scheme && safe_chars).then(|| trimmed.to_string())
}

fn push_html_text(block: &mut Vec<HtmlToken>, text: &str, style: &HtmlStyle, preserve: bool) {
    if text.is_empty() {
        return;
    }
    let decoded = html_escape::decode_html_entities(text).replace('\u{a0}', " ");
    if preserve {
        let normalized = decoded.replace("\r\n", "\n").replace('\r', "\n");
        for (line_index, line) in normalized.split('\n').enumerate() {
            if line_index > 0 {
                block.push(HtmlToken::Break);
            }
            if !line.is_empty() {
                push_text_token(block, line, style);
            }
        }
        return;
    }
    let mut collapsed = String::new();
    let mut in_space = false;
    for character in decoded.chars() {
        if character.is_whitespace() {
            if !in_space {
                collapsed.push(' ');
                in_space = true;
            }
        } else {
            collapsed.push(character);
            in_space = false;
        }
    }
    if collapsed.is_empty() {
        return;
    }
    if collapsed == " " {
        if block
            .last()
            .and_then(html_token_last_char)
            .is_some_and(|last| last != '\n' && last != ' ')
        {
            push_text_token(block, " ", style);
        }
        return;
    }
    let leading = collapsed.starts_with(' ');
    let trailing = collapsed.ends_with(' ');
    let core = collapsed.trim_matches(' ');
    let mut text = String::new();
    if leading
        && block
            .last()
            .and_then(html_token_last_char)
            .is_some_and(|last| last != '\n' && last != ' ')
    {
        text.push(' ');
    }
    text.push_str(core);
    if trailing {
        text.push(' ');
    }
    push_text_token(block, &text, style);
}

fn push_text_token(block: &mut Vec<HtmlToken>, text: &str, style: &HtmlStyle) {
    if text.is_empty() {
        return;
    }
    if let Some(HtmlToken::Text(existing, existing_style)) = block.last_mut() {
        if existing_style == style {
            existing.push_str(text);
            return;
        }
    }
    block.push(HtmlToken::Text(text.to_string(), style.clone()));
}

fn html_token_last_char(token: &HtmlToken) -> Option<char> {
    match token {
        HtmlToken::Text(text, _) | HtmlToken::Literal(text) => text.chars().last(),
        HtmlToken::Break => Some('\n'),
    }
}

fn flush_html_block(blocks: &mut Vec<Vec<HtmlToken>>, block: &mut Vec<HtmlToken>) {
    while matches!(block.first(), Some(HtmlToken::Break)) {
        block.remove(0);
    }
    while matches!(block.last(), Some(HtmlToken::Break)) {
        block.pop();
    }
    if let Some(HtmlToken::Text(text, _)) = block.last_mut() {
        text.truncate(text.trim_end().len());
        if text.is_empty() {
            block.pop();
        }
    }
    if let Some(HtmlToken::Text(text, _)) = block.first_mut() {
        if text.is_empty() {
            block.remove(0);
        }
    }
    if !block.is_empty() {
        blocks.push(std::mem::take(block));
    }
}

fn render_markdown_blocks(blocks: &[Vec<HtmlToken>], max_body_bytes: usize) -> String {
    let limit = max_body_bytes.max(1);
    let mut out = String::new();
    let mut truncated = false;
    'blocks: for block in blocks {
        let separator_len = if out.is_empty() { 0 } else { 2 };
        if out.len() + separator_len >= limit {
            truncated = true;
            break;
        }
        let mut block_out = String::new();
        let mut budget = limit.saturating_sub(out.len() + separator_len);
        let mut block_truncated = false;
        for token in block {
            match token {
                HtmlToken::Literal(text) => {
                    if text.len() <= budget {
                        block_out.push_str(text);
                        budget -= text.len();
                    } else {
                        truncated = true;
                        block_truncated = true;
                        break;
                    }
                }
                HtmlToken::Break => {
                    if !block_out.ends_with('\n') {
                        if budget >= 1 {
                            block_out.push('\n');
                            budget -= 1;
                        } else {
                            truncated = true;
                            block_truncated = true;
                            break;
                        }
                    }
                }
                HtmlToken::Text(text, style) => {
                    let Some(rendered) = render_styled_text(text, style) else {
                        continue;
                    };
                    if rendered.len() <= budget {
                        block_out.push_str(&rendered);
                        budget -= rendered.len();
                    } else {
                        if let Some(fitted) = render_styled_text_fit(text, style, budget) {
                            block_out.push_str(&fitted);
                        }
                        truncated = true;
                        block_truncated = true;
                        break;
                    }
                }
            }
        }
        let trimmed = block_out.trim_end();
        if !trimmed.is_empty() {
            if !out.is_empty() {
                out.push_str("\n\n");
            }
            out.push_str(trimmed);
        }
        if block_truncated {
            break 'blocks;
        }
    }
    let mut result = out.trim().to_string();
    if truncated && !result.is_empty() {
        result.push_str("\n…");
    }
    result
}

fn render_styled_text_fit(text: &str, style: &HtmlStyle, budget: usize) -> Option<String> {
    let char_count = text.chars().count();
    let mut low = 0usize;
    let mut high = char_count;
    let mut best: Option<String> = None;
    while low <= high {
        let mid = low + (high - low) / 2;
        let candidate: String = text.chars().take(mid).collect();
        let rendered = render_styled_text(&candidate, style).unwrap_or_default();
        if rendered.len() <= budget {
            if !rendered.is_empty() {
                best = Some(rendered);
            }
            low = mid + 1;
        } else if mid == 0 {
            break;
        } else {
            high = mid - 1;
        }
    }
    best
}

fn render_styled_text(text: &str, style: &HtmlStyle) -> Option<String> {
    if text.is_empty() {
        return None;
    }
    if text.trim().is_empty() {
        return Some(text.to_string());
    }
    let leading_len = text.len() - text.trim_start().len();
    let trailing_len = text.len() - text.trim_end().len();
    let leading = &text[..leading_len];
    let trailing = &text[text.len() - trailing_len..];
    let core = &text[leading_len..text.len() - trailing_len];
    let mut inner = if style.code && !core.contains('`') {
        format!("`{core}`")
    } else {
        escape_markdown(core)
    };
    if style.strong {
        inner = format!("**{inner}**");
    }
    if style.emphasis {
        inner = format!("*{inner}*");
    }
    if style.strike {
        inner = format!("~~{inner}~~");
    }
    if style.underline {
        inner = format!("<u>{inner}</u>");
    }
    if let Some(link) = &style.link {
        inner = format!("[{inner}]({link})");
    }
    Some(format!("{leading}{inner}{trailing}"))
}

fn escape_markdown(text: &str) -> String {
    let mut out = String::with_capacity(text.len() + 8);
    for character in text.chars() {
        if character.is_ascii_punctuation() {
            out.push('\\');
        }
        out.push(character);
    }
    out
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
        }
        let character = html[index..].chars().next().expect("valid char boundary");
        out.push(character);
        index += character.len_utf8();
    }

    let decoded = html_escape::decode_html_entities(&out);
    let mut lines: Vec<String> = Vec::new();
    for raw_line in decoded.lines() {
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

/// Parse an RFC 2822/5322 `Date` header into Unix epoch milliseconds.
pub fn parse_rfc2822_date(value: &str) -> Option<u64> {
    let cleaned = strip_date_comments(value);
    let after_comma = match cleaned.split_once(',') {
        Some((_, rest)) => rest,
        None => cleaned.as_str(),
    };
    let tokens: Vec<&str> = after_comma.split_whitespace().collect();
    if tokens.len() < 4 {
        return None;
    }
    let day: u32 = tokens[0].parse().ok()?;
    let month: u32 = parse_month_name(tokens[1])?;
    let year: i64 = parse_year(tokens[2])?;
    let (hour, minute, second) = parse_time_hms(tokens[3])?;
    let offset_secs: i64 = tokens
        .get(4)
        .and_then(|tz| parse_tz_offset(tz))
        .unwrap_or(0);

    let days = rust_common::time::days_from_civil(year, i64::from(month), i64::from(day));
    if rust_common::time::civil_from_days(days) != (year, month, day) {
        return None;
    }
    let epoch_secs = days
        .checked_mul(86_400)?
        .checked_add(i64::from(hour) * 3600 + i64::from(minute) * 60 + i64::from(second))?
        .checked_sub(offset_secs)?;
    if epoch_secs < 0 {
        return None;
    }
    u64::try_from(epoch_secs).ok()?.checked_mul(1000)
}

fn strip_date_comments(value: &str) -> String {
    let mut out = String::with_capacity(value.len());
    let mut depth = 0usize;
    for ch in value.chars() {
        match ch {
            '(' => {
                depth += 1;
                out.push(' ');
            }
            ')' => {
                depth = depth.saturating_sub(1);
                out.push(' ');
            }
            _ if depth == 0 => out.push(ch),
            _ => {}
        }
    }
    out
}

fn parse_month_name(token: &str) -> Option<u32> {
    if token.len() != 3 {
        return None;
    }
    match token.to_ascii_lowercase().as_str() {
        "jan" => Some(1),
        "feb" => Some(2),
        "mar" => Some(3),
        "apr" => Some(4),
        "may" => Some(5),
        "jun" => Some(6),
        "jul" => Some(7),
        "aug" => Some(8),
        "sep" => Some(9),
        "oct" => Some(10),
        "nov" => Some(11),
        "dec" => Some(12),
        _ => None,
    }
}

fn parse_year(token: &str) -> Option<i64> {
    if !token.bytes().all(|byte| byte.is_ascii_digit()) {
        return None;
    }
    let year: i64 = token.parse().ok()?;
    match token.len() {
        4 if (1970..=9999).contains(&year) => Some(year),
        2 if year <= 49 => Some(2000 + year),
        2 if year <= 99 => Some(1900 + year),
        _ => None,
    }
}

fn parse_time_hms(token: &str) -> Option<(u32, u32, u32)> {
    let mut parts = token.split(':');
    let hour: u32 = parts.next()?.parse().ok()?;
    let minute: u32 = parts.next()?.parse().ok()?;
    let second: u32 = match parts.next() {
        Some(raw) => raw.parse().ok()?,
        None => 0,
    };
    if parts.next().is_some() || hour > 23 || minute > 59 || second > 60 {
        return None;
    }
    Some((hour, minute, second.min(59)))
}

fn parse_tz_offset(token: &str) -> Option<i64> {
    let sign = match token.as_bytes().first().copied() {
        Some(b'+') => 1i64,
        Some(b'-') => -1i64,
        _ => {
            return match token.to_ascii_uppercase().as_str() {
                "UT" | "UTC" | "GMT" | "Z" => Some(0),
                "EST" => Some(-5 * 3600),
                "EDT" => Some(-4 * 3600),
                "CST" => Some(-6 * 3600),
                "CDT" => Some(-5 * 3600),
                "MST" => Some(-7 * 3600),
                "MDT" => Some(-6 * 3600),
                "PST" => Some(-8 * 3600),
                "PDT" => Some(-7 * 3600),
                _ => None,
            };
        }
    };
    let rest = &token[1..];
    let (hh, mm) = if let Some((h, m)) = rest.split_once(':') {
        if h.len() != 2 || m.len() != 2 {
            return None;
        }
        (h, m)
    } else if rest.len() == 4 {
        (&rest[..2], &rest[2..])
    } else {
        return None;
    };
    if !hh.bytes().all(|b| b.is_ascii_digit()) || !mm.bytes().all(|b| b.is_ascii_digit()) {
        return None;
    }
    let hours: i64 = hh.parse().ok()?;
    let minutes: i64 = mm.parse().ok()?;
    if hours > 23 || minutes > 59 {
        return None;
    }
    Some(sign * (hours * 3600 + minutes * 60))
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
    fn renders_html_parts_as_slint_styled_markdown() {
        let raw = concat!(
            "Subject: Formatting\r\n",
            "From: sender@example.com\r\n",
            "Content-Type: multipart/alternative; boundary=alt\r\n",
            "\r\n",
            "--alt\r\n",
            "Content-Type: text/plain; charset=utf-8\r\n",
            "\r\n",
            "Plain fallback\r\n",
            "--alt\r\n",
            "Content-Type: text/html; charset=utf-8\r\n",
            "\r\n",
            "<html><head><style>p { color: red; }</style><title>Hidden</title></head><body>",
            "<h2>Newsletter</h2>",
            "<p>Hello <i>italic</i>, <b>bold</b>, <strong>strong</strong>, <em>emph</em>,",
            " <u>under</u>, <s>strike</s> and <code>x &lt; y</code>.</p>",
            "<p>Visit <a href=\"https://example.com/a?x=1&amp;y=2\">our site</a>",
            " or <a href=\"javascript:alert(1)\">bad</a>.</p>",
            "<ul><li>First</li><li>Second</li></ul>",
            "<p>Line one<br>Line two</p>",
            "<pre>  indented\n  code</pre>",
            "<p>Escapes: *not italic* _not_ [link](x) # heading &amp; &lt;b&gt; &nbsp; done</p>",
            "<script>alert('hidden')</script></body></html>\r\n",
            "--alt--\r\n"
        );
        let mail = parse_mail(raw.as_bytes(), 8192);
        assert_eq!(mail.body, "Plain fallback");
        let markdown = mail.body_markdown.expect("html part renders markdown");
        assert!(markdown.contains("**Newsletter**"), "{markdown}");
        assert!(markdown.contains("*italic*"), "{markdown}");
        assert!(markdown.contains("**bold**"), "{markdown}");
        assert!(markdown.contains("**strong**"), "{markdown}");
        assert!(markdown.contains("*emph*"), "{markdown}");
        assert!(markdown.contains("<u>under</u>"), "{markdown}");
        assert!(markdown.contains("~~strike~~"), "{markdown}");
        assert!(markdown.contains("`x < y`"), "{markdown}");
        assert!(
            markdown.contains("[our site](https://example.com/a?x=1&y=2)"),
            "{markdown}"
        );
        assert!(!markdown.contains("javascript:"), "{markdown}");
        assert!(markdown.contains("• First"), "{markdown}");
        assert!(markdown.contains("• Second"), "{markdown}");
        assert!(markdown.contains("Line one\nLine two"), "{markdown}");
        assert!(markdown.contains("  indented\n  code"), "{markdown}");
        assert!(markdown.contains("\\*not italic\\*"), "{markdown}");
        assert!(markdown.contains("\\# heading"), "{markdown}");
        assert!(!markdown.contains("hidden"), "{markdown}");
        assert!(!markdown.contains("color: red"), "{markdown}");

        let styled = slint::StyledText::from_markdown(&markdown)
            .unwrap_or_else(|error| panic!("markdown must parse in Slint: {error}\n{markdown}"));
        let debug = format!("{styled:?}");
        assert!(debug.contains("Emphasis"), "{debug}");
        assert!(debug.contains("Strong"), "{debug}");
        assert!(debug.contains("Underline"), "{debug}");
        assert!(debug.contains("Strikethrough"), "{debug}");
        assert!(debug.contains("Link"), "{debug}");
    }

    #[test]
    fn plain_and_plain_fallback_mails_have_no_html_markdown() {
        let plain = "Subject: Plain\r\nFrom: a@example.com\r\n\r\nHello *literal* world";
        let mail = parse_mail(plain.as_bytes(), 4096);
        assert_eq!(mail.body, "Hello *literal* world");
        assert_eq!(mail.body_markdown, None);

        let html = concat!(
            "Subject: Only HTML\r\n",
            "From: a@example.com\r\n",
            "Content-Type: text/html; charset=utf-8\r\n",
            "\r\n",
            "<p>Hello <i>world</i></p>"
        );
        let mail = parse_mail(html.as_bytes(), 4096);
        assert_eq!(mail.body, "Hello world");
        assert_eq!(mail.body_markdown.as_deref(), Some("Hello *world*"));
    }

    #[test]
    fn markdown_truncation_stays_valid_and_balanced() {
        let html = format!(
            "Subject: Long\r\nFrom: a@example.com\r\nContent-Type: text/html\r\n\r\n<p>{}</p>",
            "<b>é</b> ".repeat(40)
        );
        let mail = parse_mail(html.as_bytes(), 90);
        let markdown = mail.body_markdown.expect("markdown body");
        assert!(markdown.ends_with("\n…"), "{markdown}");
        assert!(markdown.len() <= 94, "{}", markdown.len());
        slint::StyledText::from_markdown(&markdown)
            .unwrap_or_else(|error| panic!("truncated markdown must parse: {error}\n{markdown}"));

        let single = format!(
            "Subject: Long\r\nFrom: a@example.com\r\nContent-Type: text/html\r\n\r\n<p><b>{}</b></p>",
            "é".repeat(100)
        );
        let mail = parse_mail(single.as_bytes(), 50);
        let markdown = mail.body_markdown.expect("single token markdown");
        assert!(markdown.starts_with("**"), "{markdown}");
        assert!(markdown.ends_with("**\n…"), "{markdown}");
        assert!(markdown.len() <= 54, "{}", markdown.len());
        slint::StyledText::from_markdown(&markdown)
            .unwrap_or_else(|error| panic!("truncated markdown must parse: {error}\n{markdown}"));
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
    fn decodes_html_entities_via_html_escape_including_acute_and_spanish_accents() {
        let raw = concat!(
            "Subject: Certificado\r\n",
            "From: fnmt@example.com\r\n",
            "Content-Type: text/html; charset=utf-8\r\n",
            "\r\n",
            "<p>Si el certificado es v&aacute;lido, solicita tu renovaci&oacute;n en nuestra Sede Electr&oacute;nica.</p>",
            "<p>Verifica el estado, as&iacute; como la Obtenci&oacute;n. F&aacute;brica Nacional.</p>",
            "<p>&Aacute;&aacute; &Eacute;&eacute; &Iacute;&iacute; &Oacute;&oacute; &Uacute;&uacute; &Ntilde;&ntilde; &acute; &iquest;ok? &euro; &mdash; &rsquo;</p>",
            "<p>&#233; &#x00C9; &#X00e1; &amp;aacute; &lt;b&gt; https://example.com/?a=1&times=2 &notanentity;</p>"
        );
        let mail = parse_mail(raw.as_bytes(), 4096);
        assert_eq!(
            mail.body,
            concat!(
                "Si el certificado es válido, solicita tu renovación en nuestra Sede Electrónica.\n",
                "Verifica el estado, así como la Obtención. Fábrica Nacional.\n",
                "Áá Éé Íí Óó Úú Ññ ´ ¿ok? € — ’\n",
                "é É á &aacute; <b> https://example.com/?a=1&times=2 &notanentity;"
            )
        );
    }

    #[test]
    fn parses_rfc2822_dates_and_rejects_invalid_headers() {
        let expected = |y: i64, m: i64, d: i64, hh: u64, mm: u64, ss: u64| -> u64 {
            (rust_common::time::days_from_civil(y, m, d) as u64 * 86_400
                + hh * 3600
                + mm * 60
                + ss)
                * 1000
        };

        assert_eq!(
            super::parse_rfc2822_date("Mon, 28 Dec 2026 14:30:00 +0000"),
            Some(expected(2026, 12, 28, 14, 30, 0))
        );
        assert_eq!(
            super::parse_rfc2822_date("28 Dec 2026 14:30:00 +0100"),
            Some(expected(2026, 12, 28, 13, 30, 0))
        );
        assert_eq!(
            super::parse_rfc2822_date("Mon, 5 Jan 2026 09:05:12 -0500 (EST)"),
            Some(expected(2026, 1, 5, 14, 5, 12))
        );
        assert_eq!(
            super::parse_rfc2822_date("Thu, 28 Dec 2026 14:30 GMT"),
            Some(expected(2026, 12, 28, 14, 30, 0))
        );
        assert_eq!(
            super::parse_rfc2822_date("Thu, 29 Feb 2024 12:00:00 +0000"),
            Some(expected(2024, 2, 29, 12, 0, 0))
        );
        assert_eq!(super::parse_rfc2822_date("Thu, 29 Feb 2026 12:00:00 +0000"), None);
        assert_eq!(super::parse_rfc2822_date("not a date"), None);
        assert_eq!(super::parse_rfc2822_date(""), None);

        let raw = concat!(
            "From: Alice <alice@example.com>\r\n",
            "Subject: Dated\r\n",
            "Date: Mon, 28 Dec 2026 12:00:00 +0000\r\n",
            "\r\n",
            "Hello"
        );
        let mail = parse_mail(raw.as_bytes(), 4096);
        assert_eq!(mail.date_ms, Some(expected(2026, 12, 28, 12, 0, 0)));
    }
}
