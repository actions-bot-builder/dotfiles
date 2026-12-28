//! Minimal TLS IMAP client: LOGIN, SELECT, UID SEARCH, literal message FETCH,
//! and IDLE notification handling for Gmail.

use rustls::pki_types::ServerName;
use rustls::{ClientConfig, ClientConnection, RootCertStore, StreamOwned};
use std::io::{self, Read, Write};
use std::net::TcpStream;
use std::sync::Arc;
use std::time::Duration;

pub const COMMAND_TIMEOUT: Duration = Duration::from_secs(60);

pub trait Transport: Read + Write {
    fn set_read_timeout(&mut self, timeout: Option<Duration>) -> io::Result<()>;
}

pub struct TlsTransport {
    stream: StreamOwned<ClientConnection, TcpStream>,
}

impl Read for TlsTransport {
    fn read(&mut self, buffer: &mut [u8]) -> io::Result<usize> {
        self.stream.read(buffer)
    }
}

impl Write for TlsTransport {
    fn write(&mut self, buffer: &[u8]) -> io::Result<usize> {
        self.stream.write(buffer)
    }

    fn flush(&mut self) -> io::Result<()> {
        self.stream.flush()
    }
}

impl Transport for TlsTransport {
    fn set_read_timeout(&mut self, timeout: Option<Duration>) -> io::Result<()> {
        self.stream.sock.set_read_timeout(timeout)
    }
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct MailboxInfo {
    pub exists: u64,
    pub uidvalidity: u64,
    pub uidnext: u64,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum IdleEvent {
    NewMail,
    Timeout,
}

pub struct ImapClient<T: Transport> {
    transport: T,
    buffer: Vec<u8>,
    next_tag: u32,
}

impl<T: Transport> ImapClient<T> {
    pub fn new(transport: T) -> Self {
        Self {
            transport,
            buffer: Vec::new(),
            next_tag: 0,
        }
    }

    pub fn read_greeting(&mut self) -> Result<(), String> {
        for _ in 0..16 {
            let line = self.read_line().map_err(|error| format!("IMAP greeting: {error}"))?;
            if is_bye(&line) {
                return Err(format!("IMAP server rejected connection: {line}"));
            }
            let upper = line.to_ascii_uppercase();
            if upper.starts_with("* OK") || upper.starts_with("* PREAUTH") {
                return Ok(());
            }
        }
        Err("IMAP greeting was not OK".to_string())
    }

    pub fn login(&mut self, email: &str, password: &str) -> Result<(), String> {
        let email = imap_quote(email).map_err(|error| format!("IMAP email {error}"))?;
        let password = imap_quote(password).map_err(|error| format!("IMAP password {error}"))?;
        self.send_command(&format!("LOGIN {email} {password}"))?;
        Ok(())
    }

    pub fn select(&mut self, mailbox: &str) -> Result<MailboxInfo, String> {
        let mailbox = imap_quote(mailbox).map_err(|error| format!("IMAP mailbox {error}"))?;
        let lines = self.send_command(&format!("SELECT {mailbox}"))?;
        let mut info = MailboxInfo::default();
        for line in &lines {
            let parts: Vec<&str> = line.split_whitespace().collect();
            if parts.len() >= 3
                && parts[0] == "*"
                && parts[2].eq_ignore_ascii_case("EXISTS")
            {
                if let Ok(exists) = parts[1].parse::<u64>() {
                    info.exists = exists;
                }
            }
            let upper = line.to_ascii_uppercase();
            if let Some(value) = bracket_u64(&upper, "UIDVALIDITY") {
                info.uidvalidity = value;
            }
            if let Some(value) = bracket_u64(&upper, "UIDNEXT") {
                info.uidnext = value;
            }
        }
        Ok(info)
    }

    pub fn search_uids_since(&mut self, last_uid: u64) -> Result<Vec<u64>, String> {
        let start = last_uid.saturating_add(1);
        let lines = self.send_command(&format!("UID SEARCH UID {start}:*"))?;
        let mut uids = search_result_uids(&lines);
        uids.retain(|uid| *uid > last_uid);
        Ok(uids)
    }

    pub fn search_all_uids(&mut self) -> Result<Vec<u64>, String> {
        let lines = self.send_command("UID SEARCH ALL")?;
        Ok(search_result_uids(&lines))
    }

    /// Find the first mailbox advertising an RFC 6154 SPECIAL-USE attribute
    /// such as `\All` via `LIST "" "*"`.
    pub fn find_special_mailbox(&mut self, attribute: &str) -> Result<Option<String>, String> {
        let tag = self.next_tag();
        self.send_line(&format!("{tag} LIST \"\" \"*\""))?;
        let mut found = None;
        loop {
            let line = self
                .read_line()
                .map_err(|error| format!("IMAP LIST: {error}"))?;
            if let Some(status) = tagged_status(&line, &tag) {
                status?;
                return Ok(found);
            }
            if is_bye(&line) {
                return Err(format!("IMAP server closed connection during LIST: {line}"));
            }
            let literal = match literal_size(&line) {
                Some(size) => {
                    let data = self
                        .read_literal(size, 4096)
                        .map_err(|error| format!("IMAP LIST literal: {error}"))?;
                    (size <= 4096).then_some(data)
                }
                None => None,
            };
            if found.is_none() {
                found = parse_list_mailbox_with_attr(&line, literal.as_deref(), attribute);
            }
        }
    }

    /// Run a Gmail search query with `X-GM-RAW` against the selected mailbox.
    pub fn search_raw(&mut self, query: &str) -> Result<Vec<u64>, String> {
        let is_ascii = query.is_ascii();
        let quoted = imap_quote(query).map_err(|error| format!("IMAP search query {error}"))?;
        let command = if is_ascii {
            format!("UID SEARCH X-GM-RAW {quoted}")
        } else {
            format!("UID SEARCH CHARSET UTF-8 X-GM-RAW {quoted}")
        };
        let lines = self.send_command(&command)?;
        Ok(search_result_uids(&lines))
    }

    /// Fetch the complete raw message. Responses are limited to `retain_limit`
    /// bytes; larger literals are still drained so the connection stays usable.
    pub fn fetch_message(&mut self, uid: u64, retain_limit: usize) -> Result<Vec<u8>, String> {
        let tag = self.next_tag();
        self.send_line(&format!("{tag} UID FETCH {uid} (BODY.PEEK[])"))
            .map_err(|error| format!("IMAP FETCH {uid}: {error}"))?;
        let mut message: Option<Vec<u8>> = None;
        loop {
            let line = self
                .read_line()
                .map_err(|error| format!("IMAP FETCH {uid}: {error}"))?;
            if let Some(status) = tagged_status(&line, &tag) {
                status?;
                break;
            }
            if is_bye(&line) {
                return Err(format!("IMAP server closed connection during FETCH: {line}"));
            }
            if let Some(size) = literal_size(&line) {
                let data = self
                    .read_literal(size, retain_limit)
                    .map_err(|error| format!("IMAP FETCH {uid} literal: {error}"))?;
                if line.to_ascii_uppercase().contains("FETCH") && message.is_none() {
                    message = Some(data);
                }
            }
        }
        message.ok_or_else(|| format!("IMAP FETCH {uid} returned no message literal"))
    }

    /// Fetch multiple messages in one round trip. Responses are limited to
    /// `retain_limit` bytes per message; larger literals are still drained so
    /// the connection stays synchronized.
    pub fn fetch_messages(
        &mut self,
        uids: &[u64],
        retain_limit: usize,
    ) -> Result<Vec<(u64, Vec<u8>)>, String> {
        if uids.is_empty() {
            return Ok(Vec::new());
        }
        let uid_set = uids
            .iter()
            .map(|uid| uid.to_string())
            .collect::<Vec<_>>()
            .join(",");
        let tag = self.next_tag();
        self.send_line(&format!("{tag} UID FETCH {uid_set} (UID BODY.PEEK[])"))
            .map_err(|error| format!("IMAP FETCH {uid_set}: {error}"))?;

        let mut results: Vec<(u64, Vec<u8>)> = Vec::with_capacity(uids.len());
        let mut current: Option<(Option<u64>, Vec<u8>)> = None;
        loop {
            let line = self
                .read_line()
                .map_err(|error| format!("IMAP FETCH {uid_set}: {error}"))?;
            if let Some(status) = tagged_status(&line, &tag) {
                if let Some((uid, data)) = current.take() {
                    if let Some(uid) = uid.or_else(|| (uids.len() == 1).then_some(uids[0])) {
                        results.push((uid, data));
                    }
                }
                status?;
                break;
            }
            if is_bye(&line) {
                return Err(format!("IMAP server closed connection during FETCH: {line}"));
            }
            if let Some(size) = literal_size(&line) {
                let data = self
                    .read_literal(size, retain_limit)
                    .map_err(|error| format!("IMAP FETCH literal: {error}"))?;
                if line.to_ascii_uppercase().contains("FETCH") {
                    if let Some((uid, prev)) = current.take() {
                        if let Some(uid) = uid.or_else(|| (uids.len() == 1).then_some(uids[0])) {
                            results.push((uid, prev));
                        }
                    }
                    current = Some((parse_fetch_uid(&line), data));
                }
            } else if let Some((ref mut uid_slot, _)) = current {
                if uid_slot.is_none() {
                    *uid_slot = parse_fetch_uid(&line);
                }
            }
        }
        Ok(results)
    }

    /// Release excess capacity from the internal read buffer after a fetch.
    pub fn shrink_buffer(&mut self) {
        if self.buffer.is_empty() {
            self.buffer.shrink_to(0);
        } else {
            self.buffer.shrink_to_fit();
        }
    }

    /// Enter IDLE, wait for EXISTS/RECENT or the re-IDLE timeout, then finish
    /// IDLE with DONE before returning.
    pub fn idle_wait(&mut self, timeout: Duration) -> Result<IdleEvent, String> {
        if timeout.is_zero() {
            return Err("IMAP IDLE timeout must be positive".to_string());
        }
        self.set_read_timeout(Some(timeout))?;
        let tag = self.next_tag();
        if let Err(error) = self.send_line(&format!("{tag} IDLE")) {
            let _ = self.set_read_timeout(Some(COMMAND_TIMEOUT));
            return Err(format!("IMAP IDLE: {error}"));
        }

        loop {
            match self.read_line() {
                Ok(line) => {
                    if line.starts_with('+') {
                        break;
                    }
                    if is_bye(&line) {
                        let _ = self.set_read_timeout(Some(COMMAND_TIMEOUT));
                        return Err(format!("IMAP server closed connection before IDLE: {line}"));
                    }
                    if let Some(status) = tagged_status(&line, &tag) {
                        let _ = self.set_read_timeout(Some(COMMAND_TIMEOUT));
                        status?;
                        return Ok(IdleEvent::Timeout);
                    }
                }
                Err(error) => {
                    let _ = self.set_read_timeout(Some(COMMAND_TIMEOUT));
                    return Err(format!("IMAP IDLE start: {error}"));
                }
            }
        }

        let mut new_mail = false;
        let mut read_error: Option<String> = None;
        let mut server_done: Option<Result<(), String>> = None;
        loop {
            match self.read_line() {
                Ok(line) => {
                    if let Some(status) = tagged_status(&line, &tag) {
                        server_done = Some(status);
                        break;
                    }
                    if is_bye(&line) {
                        read_error = Some(format!(
                            "IMAP server closed connection during IDLE: {line}"
                        ));
                        break;
                    }
                    if is_exists_or_recent(&line) {
                        new_mail = true;
                        break;
                    }
                }
                Err(error)
                    if error.kind() == io::ErrorKind::WouldBlock
                        || error.kind() == io::ErrorKind::TimedOut =>
                {
                    break;
                }
                Err(error) => {
                    read_error = Some(format!("IMAP IDLE read: {error}"));
                    break;
                }
            }
        }

        if let Some(error) = read_error {
            let _ = self.set_read_timeout(Some(COMMAND_TIMEOUT));
            return Err(error);
        }

        let done_status;
        if let Some(status) = server_done {
            done_status = status;
        } else {
            let status = if let Err(error) = self.send_line("DONE") {
                Err(format!("IMAP IDLE DONE: {error}"))
            } else if let Err(error) = self.set_read_timeout(Some(COMMAND_TIMEOUT)) {
                Err(format!("IMAP IDLE timeout: {error}"))
            } else {
                (|| -> Result<(), String> {
                    loop {
                        match self.read_line() {
                            Ok(line) => {
                                if let Some(response) = tagged_status(&line, &tag) {
                                    return response;
                                }
                                if is_bye(&line) {
                                    return Err(format!(
                                        "IMAP server closed connection ending IDLE: {line}"
                                    ));
                                }
                                if literal_size(&line).is_some() {
                                    return Err(
                                        "unexpected literal while ending IMAP IDLE".to_string()
                                    );
                                }
                            }
                            Err(error) => {
                                return Err(format!("IMAP IDLE finish: {error}"));
                            }
                        }
                    }
                })()
            };
            done_status = status;
        }
        let _ = self.set_read_timeout(Some(COMMAND_TIMEOUT));
        done_status?;
        Ok(if new_mail {
            IdleEvent::NewMail
        } else {
            IdleEvent::Timeout
        })
    }

    fn next_tag(&mut self) -> String {
        self.next_tag = self.next_tag.wrapping_add(1).max(1);
        format!("A{:04}", self.next_tag)
    }

    fn set_read_timeout(&mut self, timeout: Option<Duration>) -> Result<(), String> {
        self.transport
            .set_read_timeout(timeout)
            .map_err(|error| format!("IMAP timeout configuration: {error}"))
    }

    fn send_line(&mut self, line: &str) -> Result<(), String> {
        let wire = format!("{line}\r\n");
        self.transport
            .write_all(wire.as_bytes())
            .and_then(|_| self.transport.flush())
            .map_err(|error| format!("IMAP write: {error}"))
    }

    fn send_command(&mut self, command: &str) -> Result<Vec<String>, String> {
        let tag = self.next_tag();
        self.send_line(&format!("{tag} {command}"))?;
        let mut untagged = Vec::new();
        loop {
            let line = self.read_line().map_err(|error| format!("IMAP read: {error}"))?;
            if let Some(status) = tagged_status(&line, &tag) {
                status?;
                return Ok(untagged);
            }
            if is_bye(&line) {
                return Err(format!("IMAP server closed connection: {line}"));
            }
            if literal_size(&line).is_some() {
                return Err("unexpected literal in IMAP command response".to_string());
            }
            untagged.push(line);
        }
    }

    fn fill(&mut self) -> io::Result<usize> {
        let mut chunk = [0u8; 4096];
        let read = self.transport.read(&mut chunk)?;
        if read == 0 {
            return Err(io::Error::new(
                io::ErrorKind::UnexpectedEof,
                "IMAP server closed connection",
            ));
        }
        self.buffer.extend_from_slice(&chunk[..read]);
        Ok(read)
    }

    fn read_line(&mut self) -> io::Result<String> {
        loop {
            if let Some(position) = self.buffer.iter().position(|&byte| byte == b'\n') {
                let mut line: Vec<u8> = self.buffer.drain(..=position).collect();
                line.pop();
                if line.last() == Some(&b'\r') {
                    line.pop();
                }
                return Ok(String::from_utf8_lossy(&line).into_owned());
            }
            self.fill()?;
        }
    }

    fn read_literal(&mut self, size: usize, retain_limit: usize) -> io::Result<Vec<u8>> {
        let limit = retain_limit.max(1);
        let mut retained = Vec::with_capacity(size.min(limit));
        let mut remaining = size;
        while remaining > 0 {
            if self.buffer.is_empty() {
                self.fill()?;
            }
            let take = remaining.min(self.buffer.len());
            if retained.len() < limit {
                let keep = take.min(limit - retained.len());
                retained.extend_from_slice(&self.buffer[..keep]);
            }
            self.buffer.drain(..take);
            remaining -= take;
        }
        Ok(retained)
    }
}

pub(crate) fn tls_transport(
    host: &str,
    port: u16,
    timeout: Duration,
) -> Result<TlsTransport, String> {
    #[allow(deprecated)]
    let provider = Arc::new(rustls::crypto::ring::default_provider());
    let mut roots = RootCertStore::empty();
    roots.extend(webpki_roots::TLS_SERVER_ROOTS.iter().cloned());
    let config = ClientConfig::builder_with_provider(provider)
        .with_safe_default_protocol_versions()
        .map_err(|error| format!("could not configure TLS for {host}: {error}"))?
        .with_root_certificates(roots)
        .with_no_client_auth();
    let server_name = ServerName::try_from(host.to_string())
        .map_err(|error| format!("invalid TLS host {host:?}: {error}"))?;
    let tcp = TcpStream::connect((host, port))
        .map_err(|error| format!("could not connect to {host}:{port}: {error}"))?;
    tcp.set_read_timeout(Some(timeout))
        .and_then(|_| tcp.set_write_timeout(Some(COMMAND_TIMEOUT)))
        .map_err(|error| format!("could not configure timeouts for {host}: {error}"))?;
    let connection = ClientConnection::new(Arc::new(config), server_name)
        .map_err(|error| format!("could not start TLS for {host}: {error}"))?;
    Ok(TlsTransport {
        stream: StreamOwned::new(connection, tcp),
    })
}

pub fn connect_tls(
    host: &str,
    port: u16,
    timeout: Duration,
) -> Result<ImapClient<TlsTransport>, String> {
    let transport = tls_transport(host, port, timeout)?;
    let mut client = ImapClient::new(transport);
    client.read_greeting()?;
    Ok(client)
}

fn imap_quote(value: &str) -> Result<String, String> {
    if value.bytes().any(|byte| matches!(byte, 0 | b'\r' | b'\n')) {
        return Err("must not contain control characters".to_string());
    }
    let escaped = value.replace('\\', "\\\\").replace('"', "\\\"");
    Ok(format!("\"{escaped}\""))
}

fn tagged_status(line: &str, tag: &str) -> Option<Result<(), String>> {
    let rest = line.strip_prefix(tag)?;
    if !rest.is_empty() && !rest.starts_with(' ') {
        return None;
    }
    let status = rest.split_whitespace().next()?;
    match status.to_ascii_uppercase().as_str() {
        "OK" => Some(Ok(())),
        "NO" | "BAD" => Some(Err(format!("IMAP command failed: {line}"))),
        _ => Some(Err(format!("unexpected IMAP response: {line}"))),
    }
}

fn is_bye(line: &str) -> bool {
    let upper = line.to_ascii_uppercase();
    upper == "* BYE" || upper.starts_with("* BYE ")
}

fn is_exists_or_recent(line: &str) -> bool {
    let upper = line.to_ascii_uppercase();
    let parts: Vec<&str> = upper.split_whitespace().collect();
    parts.len() >= 3
        && parts[0] == "*"
        && parts[1].bytes().all(|byte| byte.is_ascii_digit())
        && matches!(parts[2], "EXISTS" | "RECENT")
}

fn literal_size(line: &str) -> Option<usize> {
    let trimmed = line.trim_end();
    let rest = trimmed.strip_suffix('}')?;
    let open = rest.rfind('{')?;
    let mut inner = &rest[open + 1..];
    if let Some(non_sync) = inner.strip_suffix('+') {
        inner = non_sync;
    }
    inner.parse::<usize>().ok()
}

fn bracket_u64(upper_line: &str, key: &str) -> Option<u64> {
    let needle = format!("[{key} ");
    let start = upper_line.find(&needle)? + needle.len();
    let digits: String = upper_line[start..]
        .chars()
        .take_while(|character| character.is_ascii_digit())
        .collect();
    if digits.is_empty() {
        return None;
    }
    digits.parse().ok()
}

fn parse_fetch_uid(line: &str) -> Option<u64> {
    let mut iter = line
        .split(|c: char| c.is_ascii_whitespace() || c == '(' || c == ')')
        .filter(|part| !part.is_empty());
    while let Some(token) = iter.next() {
        if token.eq_ignore_ascii_case("UID") {
            if let Some(value) = iter.next() {
                if let Ok(uid) = value.parse::<u64>() {
                    return Some(uid);
                }
            }
        }
    }
    None
}

fn skip_imap_astring(input: &str) -> Option<&str> {
    let input = input.trim_start();
    if let Some(rest) = input.strip_prefix('"') {
        let mut escaped = false;
        for (idx, ch) in rest.char_indices() {
            if escaped {
                escaped = false;
                continue;
            }
            match ch {
                '\\' => escaped = true,
                '"' => return Some(&rest[idx + 1..]),
                _ => {}
            }
        }
        return None;
    }
    let end = input
        .find(|ch: char| ch.is_ascii_whitespace())
        .unwrap_or(input.len());
    (end > 0).then_some(&input[end..])
}

fn parse_imap_quoted(input: &str) -> Option<String> {
    let rest = input.strip_prefix('"')?;
    let mut out = String::with_capacity(rest.len());
    let mut escaped = false;
    for ch in rest.chars() {
        if escaped {
            out.push(ch);
            escaped = false;
            continue;
        }
        match ch {
            '\\' => escaped = true,
            '"' => return Some(out),
            _ => out.push(ch),
        }
    }
    None
}

fn parse_list_mailbox_with_attr(
    line: &str,
    literal: Option<&[u8]>,
    attribute: &str,
) -> Option<String> {
    let prefix = line.get(..7)?;
    if !prefix.eq_ignore_ascii_case("* LIST ") {
        return None;
    }
    let rest = line[7..].trim_start().strip_prefix('(')?;
    let (flags, after_flags) = rest.split_once(')')?;
    if !flags
        .split_whitespace()
        .any(|flag| flag.eq_ignore_ascii_case(attribute))
    {
        return None;
    }
    let name_part = skip_imap_astring(after_flags)?.trim();
    if let Some(bytes) = literal {
        let decoded = String::from_utf8_lossy(bytes).into_owned();
        if decoded.is_empty() || decoded.bytes().any(|b| matches!(b, 0 | b'\r' | b'\n')) {
            return None;
        }
        return Some(decoded);
    }
    let mailbox = if name_part.starts_with('"') {
        parse_imap_quoted(name_part)?
    } else {
        name_part.to_string()
    };
    if mailbox.is_empty() || mailbox.bytes().any(|b| matches!(b, 0 | b'\r' | b'\n')) {
        return None;
    }
    Some(mailbox)
}

fn search_result_uids(lines: &[String]) -> Vec<u64> {
    let mut uids = Vec::new();
    for line in lines {
        let Some(rest) = line.strip_prefix("* SEARCH") else {
            continue;
        };
        for token in rest.split_whitespace() {
            if let Ok(uid) = token.parse::<u64>() {
                uids.push(uid);
            }
        }
    }
    uids.sort_unstable();
    uids.dedup();
    uids
}

#[cfg(test)]
pub(crate) mod testing {
    use super::Transport;
    use std::collections::VecDeque;
    use std::io::{self, Read, Write};
    use std::sync::{Arc, Mutex};
    use std::time::Duration;

    #[derive(Clone, Debug)]
    pub(crate) enum Chunk {
        Bytes(Vec<u8>),
        Timeout,
    }

    pub(crate) struct MockTransport {
        chunks: VecDeque<Chunk>,
        current: Vec<u8>,
        current_offset: usize,
        written: Arc<Mutex<String>>,
        timeouts: Arc<Mutex<Vec<Option<Duration>>>>,
    }

    impl MockTransport {
        pub(crate) fn new(chunks: Vec<Chunk>) -> Self {
            Self {
                chunks: chunks.into(),
                current: Vec::new(),
                current_offset: 0,
                written: Arc::new(Mutex::new(String::new())),
                timeouts: Arc::new(Mutex::new(Vec::new())),
            }
        }

        pub(crate) fn from_text(text: &str) -> Self {
            Self::new(vec![Chunk::Bytes(text.as_bytes().to_vec())])
        }

        pub(crate) fn written_handle(&self) -> Arc<Mutex<String>> {
            Arc::clone(&self.written)
        }

        pub(crate) fn timeouts_handle(&self) -> Arc<Mutex<Vec<Option<Duration>>>> {
            Arc::clone(&self.timeouts)
        }
    }

    impl Read for MockTransport {
        fn read(&mut self, buffer: &mut [u8]) -> io::Result<usize> {
            loop {
                if self.current_offset < self.current.len() {
                    let take = (self.current.len() - self.current_offset).min(buffer.len());
                    buffer[..take]
                        .copy_from_slice(&self.current[self.current_offset..self.current_offset + take]);
                    self.current_offset += take;
                    return Ok(take);
                }
                match self.chunks.pop_front() {
                    Some(Chunk::Bytes(bytes)) => {
                        self.current = bytes;
                        self.current_offset = 0;
                        if self.current.is_empty() {
                            continue;
                        }
                    }
                    Some(Chunk::Timeout) => {
                        return Err(io::Error::new(io::ErrorKind::WouldBlock, "mock timeout"));
                    }
                    None => return Ok(0),
                }
            }
        }
    }

    impl Write for MockTransport {
        fn write(&mut self, buffer: &[u8]) -> io::Result<usize> {
            self.written
                .lock()
                .expect("written lock")
                .push_str(&String::from_utf8_lossy(buffer));
            Ok(buffer.len())
        }

        fn flush(&mut self) -> io::Result<()> {
            Ok(())
        }
    }

    impl Transport for MockTransport {
        fn set_read_timeout(&mut self, timeout: Option<Duration>) -> io::Result<()> {
            self.timeouts.lock().expect("timeouts lock").push(timeout);
            Ok(())
        }
    }
}

#[cfg(test)]
mod tests {
    use super::testing::{Chunk, MockTransport};
    use super::{IdleEvent, ImapClient, MailboxInfo};
    use std::time::Duration;

    #[test]
    fn quoted_strings_escape_and_reject_controls() {
        assert_eq!(super::imap_quote("a\"b\\c").unwrap(), "\"a\\\"b\\\\c\"");
        assert!(super::imap_quote("bad\r\nLOGOUT").is_err());
    }

    #[test]
    fn login_select_search_parse_metadata_and_filter_seen_uids() {
        let script = concat!(
            "* OK [CAPABILITY IMAP4rev1] Gimap ready\r\n",
            "A0001 OK logged in\r\n",
            "* 3 EXISTS\r\n",
            "* OK [UIDVALIDITY 42] UIDs valid\r\n",
            "* OK [UIDNEXT 105] Predicted next UID\r\n",
            "A0002 OK [READ-WRITE] SELECT completed\r\n",
            "* SEARCH 99 101 103\r\n",
            "A0003 OK SEARCH completed\r\n",
            "* SEARCH 103\r\n",
            "A0004 OK SEARCH completed\r\n",
            "* SEARCH 99 101 103\r\n",
            "A0005 OK SEARCH completed\r\n",
        );
        let transport = MockTransport::from_text(script);
        let written = transport.written_handle();
        let mut client = ImapClient::new(transport);
        client.read_greeting().unwrap();
        client.login("user@gmail.com", "app\"pw").unwrap();
        let info = client.select("INBOX").unwrap();
        assert_eq!(info, MailboxInfo {
            exists: 3,
            uidvalidity: 42,
            uidnext: 105
        });
        assert_eq!(client.search_uids_since(100).unwrap(), vec![101, 103]);
        assert_eq!(client.search_uids_since(102).unwrap(), vec![103]);
        assert_eq!(client.search_all_uids().unwrap(), vec![99, 101, 103]);

        let commands = written.lock().unwrap().clone();
        assert!(commands.contains("A0001 LOGIN \"user@gmail.com\" \"app\\\"pw\"\r\n"));
        assert!(commands.contains("A0002 SELECT \"INBOX\"\r\n"));
        assert!(commands.contains("A0003 UID SEARCH UID 101:*\r\n"));
        assert!(commands.contains("A0004 UID SEARCH UID 103:*\r\n"));
        assert!(commands.contains("A0005 UID SEARCH ALL\r\n"));
    }

    #[test]
    fn raw_gmail_search_quotes_the_query_and_parses_uids() {
        let transport = MockTransport::from_text(
            "* SEARCH 12 4 9\r\nA0001 OK SEARCH completed\r\n",
        );
        let written = transport.written_handle();
        let mut client = ImapClient::new(transport);
        assert_eq!(
            client.search_raw("category:promotions").unwrap(),
            vec![4, 9, 12]
        );
        assert!(written
            .lock()
            .unwrap()
            .contains("A0001 UID SEARCH X-GM-RAW \"category:promotions\"\r\n"));
        assert!(client.search_raw("bad\r\nLOGOUT").is_err());

        let transport = MockTransport::from_text(
            "* SEARCH 3\r\nA0001 OK SEARCH completed\r\n",
        );
        let written = transport.written_handle();
        let mut client = ImapClient::new(transport);
        assert_eq!(client.search_raw("renovación").unwrap(), vec![3]);
        assert!(written
            .lock()
            .unwrap()
            .contains("A0001 UID SEARCH CHARSET UTF-8 X-GM-RAW \"renovación\"\r\n"));
    }

    #[test]
    fn find_special_mailbox_handles_localized_names_and_literals() {
        let script = concat!(
            "* LIST (\\HasNoChildren \\AllMail) \"/\" \"Other\"\r\n",
            "* LIST (\\HasNoChildren \\All) \"/\" \"[Gmail]/Todos\"\r\n",
            "A0001 OK LIST completed\r\n",
        );
        let mut client = ImapClient::new(MockTransport::from_text(script));
        assert_eq!(
            client.find_special_mailbox("\\All").unwrap().as_deref(),
            Some("[Gmail]/Todos")
        );

        let literal_script = concat!(
            "* LIST (\\HasNoChildren \\All) \"/\" {16}\r\n",
            "[Gmail]/All Mail\r\n",
            "A0001 OK LIST completed\r\n",
        );
        let mut client = ImapClient::new(MockTransport::from_text(literal_script));
        assert_eq!(
            client.find_special_mailbox("\\All").unwrap().as_deref(),
            Some("[Gmail]/All Mail")
        );

        let none_script = concat!(
            "* LIST (\\HasNoChildren \\Junk) \"/\" \"[Gmail]/Spam\"\r\n",
            "A0001 OK LIST completed\r\n",
        );
        let mut client = ImapClient::new(MockTransport::from_text(none_script));
        assert_eq!(client.find_special_mailbox("\\All").unwrap(), None);
    }

    #[test]
    fn fetch_reads_literal_and_drains_oversized_messages() {
        let script = concat!(
            "* 1 FETCH (BODY[] {14}\r\nHello,\r\nworld!)\r\n",
            "A0001 OK FETCH completed\r\n",
            "* 1 FETCH (BODY[] {10}\r\n0123456789)\r\n",
            "A0002 OK FETCH completed\r\n",
            "A0003 OK STILL SYNCED\r\n",
        );
        let transport = MockTransport::from_text(script);
        let written = transport.written_handle();
        let mut client = ImapClient::new(transport);
        assert_eq!(
            client.fetch_message(5, 1024).unwrap(),
            b"Hello,\r\nworld!".to_vec()
        );
        assert_eq!(client.fetch_message(6, 4).unwrap(), b"0123".to_vec());
        // A tiny protocol command proves the oversized literal was drained.
        assert_eq!(client.search_all_uids().unwrap(), Vec::<u64>::new());
        let commands = written.lock().unwrap().clone();
        assert!(commands.contains("A0001 UID FETCH 5 (BODY.PEEK[])\r\n"));
        assert!(commands.contains("A0003 UID SEARCH ALL\r\n"));
    }

    #[test]
    fn idle_returns_on_exists_and_sends_done() {
        let script = concat!(
            "+ idling\r\n",
            "* 2 EXISTS\r\n",
            "A0001 OK IDLE terminated\r\n",
        );
        let transport = MockTransport::from_text(script);
        let written = transport.written_handle();
        let timeouts = transport.timeouts_handle();
        let mut client = ImapClient::new(transport);
        let event = client.idle_wait(Duration::from_millis(50)).unwrap();
        assert_eq!(event, IdleEvent::NewMail);
        let commands = written.lock().unwrap().clone();
        assert!(commands.contains("A0001 IDLE\r\n"));
        assert!(commands.contains("DONE\r\n"));
        let timeouts = timeouts.lock().unwrap().clone();
        assert_eq!(timeouts.first(), Some(&Some(Duration::from_millis(50))));
        assert_eq!(timeouts.last(), Some(&Some(super::COMMAND_TIMEOUT)));
    }

    #[test]
    fn idle_timeout_reissues_idle_with_done() {
        let transport = MockTransport::new(vec![
            Chunk::Bytes(b"+ idling\r\n".to_vec()),
            Chunk::Timeout,
            Chunk::Bytes(b"A0001 OK IDLE terminated\r\n".to_vec()),
        ]);
        let written = transport.written_handle();
        let mut client = ImapClient::new(transport);
        let event = client.idle_wait(Duration::from_millis(10)).unwrap();
        assert_eq!(event, IdleEvent::Timeout);
        let commands = written.lock().unwrap().clone();
        assert!(commands.contains("DONE\r\n"));
    }

    #[test]
    fn idle_surfaces_bye_and_login_failure() {
        let mut client = ImapClient::new(MockTransport::from_text("+ idling\r\n* BYE shutting down\r\n"));
        let error = client.idle_wait(Duration::from_millis(10)).unwrap_err();
        assert!(error.contains("closing") || error.contains("closed"));

        let mut client = ImapClient::new(MockTransport::from_text(
            "A0001 NO [AUTHENTICATIONFAILED] Invalid credentials\r\n",
        ));
        let error = client.login("u@gmail.com", "wrong").unwrap_err();
        assert!(error.contains("NO"));

        let mut client = ImapClient::new(MockTransport::from_text("A0001 OK done\r\n"));
        assert!(client.fetch_message(9, 100).is_err());
    }

    #[test]
    fn fetch_messages_batches_uids_and_handles_uid_before_or_after_literal() {
        let script = concat!(
            "* 1 FETCH (UID 12 BODY[] {5}\r\nfirst)\r\n",
            "* 2 FETCH (BODY[] {6}\r\nsecond\r\n UID 9)\r\n",
            "A0001 OK FETCH completed\r\n",
        );
        let transport = MockTransport::from_text(script);
        let written = transport.written_handle();
        let mut client = ImapClient::new(transport);
        let messages = client.fetch_messages(&[12, 9], 1024).unwrap();
        assert_eq!(
            messages,
            vec![(12, b"first".to_vec()), (9, b"second".to_vec())]
        );
        assert!(written
            .lock()
            .unwrap()
            .contains("A0001 UID FETCH 12,9 (UID BODY.PEEK[])\r\n"));
        client.shrink_buffer();
        assert!(client.fetch_messages(&[], 1024).unwrap().is_empty());
    }
}
