//! Lossless string representation for Linux paths kept in Rust/SQLite strings.
//!
//! Valid UTF-8 paths are unchanged. Invalid bytes are written as `~xHH`;
//! literal spellings that could be mistaken for an escape double the tilde.
//! Slashes remain separators, so matching and root-boundary checks keep their
//! normal path semantics. Convert back to an `OsStr` before filesystem calls.

use std::ffi::{OsStr, OsString};
use std::os::unix::ffi::{OsStrExt, OsStringExt};
use std::path::{Path, PathBuf};

fn hex_digit(value: u8) -> char {
    const HEX: &[u8; 16] = b"0123456789ABCDEF";
    HEX[(value & 0x0f) as usize] as char
}

fn parse_hex(byte: u8) -> Option<u8> {
    match byte {
        b'0'..=b'9' => Some(byte - b'0'),
        b'a'..=b'f' => Some(byte - b'a' + 10),
        b'A'..=b'F' => Some(byte - b'A' + 10),
        _ => None,
    }
}

fn marker_at(bytes: &[u8], at: usize) -> bool {
    bytes.get(at) == Some(&b'~')
        && bytes.get(at + 1) == Some(&b'x')
        && bytes.get(at + 2).and_then(|b| parse_hex(*b)).is_some()
        && bytes.get(at + 3).and_then(|b| parse_hex(*b)).is_some()
}

pub fn encode_bytes(bytes: &[u8]) -> String {
    let mut out = String::with_capacity(bytes.len());
    let mut offset = 0;
    while offset < bytes.len() {
        if bytes[offset] == b'~' {
            out.push_str("~~");
            offset += 1;
            continue;
        }
        if bytes[offset].is_ascii() {
            out.push(bytes[offset] as char);
            offset += 1;
            continue;
        }
        match std::str::from_utf8(&bytes[offset..]) {
            Ok(valid) => {
                let ch = valid.chars().next().unwrap();
                out.push(ch);
                offset += ch.len_utf8();
            }
            Err(error) if error.valid_up_to() > 0 => {
                let valid =
                    std::str::from_utf8(&bytes[offset..offset + error.valid_up_to()]).unwrap();
                let ch = valid.chars().next().unwrap();
                out.push(ch);
                offset += ch.len_utf8();
            }
            Err(_) => {
                let byte = bytes[offset];
                out.push_str("~x");
                out.push(hex_digit(byte >> 4));
                out.push(hex_digit(byte));
                offset += 1;
            }
        }
    }
    out
}

pub fn encode_os_str(value: &OsStr) -> String {
    encode_bytes(value.as_bytes())
}

pub fn encode_os_path(value: &Path) -> String {
    encode_os_str(value.as_os_str())
}

pub fn encode_text(value: &str) -> String {
    encode_bytes(value.as_bytes())
}

pub fn decode_bytes(value: &str) -> Vec<u8> {
    let bytes = value.as_bytes();
    let mut out = Vec::with_capacity(bytes.len());
    let mut offset = 0;
    while offset < bytes.len() {
        if bytes[offset] == b'~' {
            if bytes.get(offset + 1) == Some(&b'~') {
                out.push(b'~');
                offset += 2;
                continue;
            }
            if marker_at(bytes, offset) {
                let high = parse_hex(bytes[offset + 2]).unwrap();
                let low = parse_hex(bytes[offset + 3]).unwrap();
                out.push((high << 4) | low);
                offset += 4;
                continue;
            }
        }
        let ch = value[offset..].chars().next().unwrap();
        let width = ch.len_utf8();
        out.extend_from_slice(&bytes[offset..offset + width]);
        offset += width;
    }
    out
}

pub fn decode_path(value: &str) -> PathBuf {
    PathBuf::from(OsString::from_vec(decode_bytes(value)))
}

pub fn display_path(value: &str) -> String {
    String::from_utf8_lossy(&decode_bytes(value)).into_owned()
}

/// Escape marker-shaped spellings in values from a pre-encoding index.
pub fn escape_legacy_markers(value: &str) -> String {
    let mut out = String::with_capacity(value.len());
    for ch in value.chars() {
        if ch == '~' {
            out.push_str("~~");
        } else {
            out.push(ch);
        }
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn byte_paths_round_trip_without_collapsing_lossy_display_names() {
        let first = b"/tmp/same-\xff";
        let second = b"/tmp/same-\xfe";
        let first_encoded = encode_bytes(first);
        let second_encoded = encode_bytes(second);
        assert_ne!(first_encoded, second_encoded);
        assert_eq!(decode_bytes(&first_encoded), first);
        assert_eq!(decode_bytes(&second_encoded), second);
        assert_eq!(display_path(&first_encoded), display_path(&second_encoded));
    }

    #[test]
    fn literal_marker_spelling_is_not_decoded_as_a_byte() {
        let literal = "/tmp/name~xFF";
        let encoded = encode_text(literal);
        assert_eq!(decode_bytes(&encoded), literal.as_bytes());
        assert_ne!(encoded, literal);
    }

    #[test]
    fn repeated_tildes_round_trip_exactly() {
        for literal in ["~", "~~", "~~~", "~xFF", "~~xFE", "~~~xFD"] {
            assert_eq!(decode_bytes(&encode_text(literal)), literal.as_bytes());
        }
    }
}
