//! Calendar date detection and event links for Gmail messages.
//!
//! Finds `dd/mm/yyyy` dates in message subjects or bodies and builds the same
//! all-day "new event" URL as the Event Calendar plasmoid's
//! `Shared.js::openGoogleCalendarNewEventUrl`.

use rust_common::time::{civil_from_days, days_from_civil};
use std::process::{Command, Stdio};
use std::thread;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct CalendarDate {
    pub year: i64,
    pub month: u32,
    pub day: u32,
}

impl CalendarDate {
    pub fn new(year: i64, month: u32, day: u32) -> Option<Self> {
        if !(1..=9999).contains(&year) || !(1..=12).contains(&month) || !(1..=31).contains(&day) {
            return None;
        }
        if civil_from_days(days_from_civil(year, i64::from(month), i64::from(day)))
            != (year, month, day)
        {
            return None;
        }
        Some(Self { year, month, day })
    }

    pub fn next_day(self) -> Self {
        let days = days_from_civil(self.year, i64::from(self.month), i64::from(self.day));
        let (year, month, day) = civil_from_days(days + 1);
        Self { year, month, day }
    }

    pub fn label(self) -> String {
        format!("{:02}/{:02}/{:04}", self.day, self.month, self.year)
    }

    fn compact(self) -> String {
        format!("{:04}{:02}{:02}", self.year, self.month, self.day)
    }
}

fn two_digits(bytes: &[u8]) -> u32 {
    u32::from(bytes[0] - b'0') * 10 + u32::from(bytes[1] - b'0')
}

fn four_digits(bytes: &[u8]) -> i64 {
    let mut value = 0i64;
    for &byte in bytes {
        value = value * 10 + i64::from(byte - b'0');
    }
    value
}

/// Return the first valid `dd/mm/yyyy` date in `text`.
pub fn find_dd_mm_yyyy(text: &str) -> Option<CalendarDate> {
    let bytes = text.as_bytes();
    let mut index = 0usize;
    while index + 10 <= bytes.len() {
        let candidate = &bytes[index..index + 10];
        let digits =
            |range: std::ops::Range<usize>| candidate[range].iter().all(u8::is_ascii_digit);
        if digits(0..2)
            && candidate[2] == b'/'
            && digits(3..5)
            && candidate[5] == b'/'
            && digits(6..10)
        {
            let before_ok =
                index == 0 || !(bytes[index - 1].is_ascii_digit() || bytes[index - 1] == b'/');
            let after = index + 10;
            let after_ok =
                after == bytes.len() || !(bytes[after].is_ascii_digit() || bytes[after] == b'/');
            if before_ok && after_ok {
                let day = two_digits(&candidate[0..2]);
                let month = two_digits(&candidate[3..5]);
                let year = four_digits(&candidate[6..10]);
                if let Some(date) = CalendarDate::new(year, month, day) {
                    return Some(date);
                }
            }
        }
        index += 1;
    }
    None
}

/// Google Calendar's all-day new-event URL, matching the calendar plasmoid's
/// `openGoogleCalendarNewEventUrl(date)` helper.
pub fn google_calendar_event_url(date: CalendarDate) -> String {
    let next = date.next_day();
    format!(
        "https://calendar.google.com/calendar/render?action=TEMPLATE&dates={}/{}",
        date.compact(),
        next.compact()
    )
}

pub fn is_safe_open_url(url: &str) -> bool {
    let trimmed = url.trim();
    let lower = trimmed.to_ascii_lowercase();
    (lower.starts_with("https://") || lower.starts_with("http://") || lower.starts_with("mailto:"))
        && !trimmed
            .chars()
            .any(|ch| ch.is_control() || ch.is_whitespace())
}

/// Open a URL in the desktop browser through `xdg-open`.
pub fn open_url(url: &str) -> Result<(), String> {
    open_url_with("xdg-open", url)
}

pub fn open_url_with(program: &str, url: &str) -> Result<(), String> {
    if !is_safe_open_url(url) {
        return Err("refusing to open unsafe URL".to_string());
    }
    let mut child = Command::new(program)
        .arg(url)
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .spawn()
        .map_err(|error| format!("could not start {program}: {error}"))?;
    let _ = thread::Builder::new()
        .name("mail-url-opener".to_string())
        .spawn(move || {
            let _ = child.wait();
        });
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::{
        find_dd_mm_yyyy, google_calendar_event_url, is_safe_open_url, open_url_with, CalendarDate,
    };
    use std::fs;
    use std::os::unix::fs::PermissionsExt;
    use std::path::PathBuf;
    use std::sync::atomic::{AtomicU64, Ordering};
    use std::time::{Duration, Instant};

    static NEXT_ID: AtomicU64 = AtomicU64::new(0);

    struct TempDir(PathBuf);
    impl TempDir {
        fn new() -> Self {
            let path = std::env::temp_dir().join(format!(
                "watchers-gmail-calendar-{}-{}",
                std::process::id(),
                NEXT_ID.fetch_add(1, Ordering::Relaxed)
            ));
            fs::create_dir_all(&path).unwrap();
            Self(path)
        }
    }
    impl Drop for TempDir {
        fn drop(&mut self) {
            let _ = fs::remove_dir_all(&self.0);
        }
    }

    #[test]
    fn finds_valid_dd_mm_yyyy_dates_with_boundaries() {
        assert_eq!(
            find_dd_mm_yyyy("Meeting on 28/12/2026 at 10:00"),
            Some(CalendarDate {
                year: 2026,
                month: 12,
                day: 28
            })
        );
        assert_eq!(
            find_dd_mm_yyyy("05/01/2026"),
            Some(CalendarDate {
                year: 2026,
                month: 1,
                day: 5
            })
        );
        assert_eq!(
            find_dd_mm_yyyy("29/02/2024"),
            Some(CalendarDate {
                year: 2024,
                month: 2,
                day: 29
            })
        );
        assert_eq!(find_dd_mm_yyyy("29/02/2026"), None);
        assert_eq!(find_dd_mm_yyyy("31/02/2026"), None);
        assert_eq!(find_dd_mm_yyyy("32/01/2026"), None);
        assert_eq!(find_dd_mm_yyyy("28/13/2026"), None);
        assert_eq!(find_dd_mm_yyyy("128/12/2026"), None);
        assert_eq!(find_dd_mm_yyyy("28/12/20265"), None);
        assert_eq!(find_dd_mm_yyyy("28/12/202"), None);
        assert_eq!(find_dd_mm_yyyy("1/2/2026"), None);
        assert_eq!(
            find_dd_mm_yyyy("Try 31/02/2026, then 05/01/2026 and 06/01/2026"),
            Some(CalendarDate {
                year: 2026,
                month: 1,
                day: 5
            })
        );
    }

    #[test]
    fn builds_calendar_event_url_for_the_next_day() {
        let date = find_dd_mm_yyyy("28/12/2026").unwrap();
        assert_eq!(date.label(), "28/12/2026");
        assert_eq!(
            google_calendar_event_url(date),
            "https://calendar.google.com/calendar/render?action=TEMPLATE&dates=20261228/20261229"
        );

        let rollover = CalendarDate::new(2026, 12, 31).unwrap();
        assert_eq!(
            google_calendar_event_url(rollover),
            "https://calendar.google.com/calendar/render?action=TEMPLATE&dates=20261231/20270101"
        );
        let leap = CalendarDate::new(2024, 2, 29).unwrap();
        assert_eq!(
            google_calendar_event_url(leap),
            "https://calendar.google.com/calendar/render?action=TEMPLATE&dates=20240229/20240301"
        );
    }

    #[test]
    fn validates_urls_before_opening_them() {
        for url in [
            "https://calendar.google.com/calendar/render?action=TEMPLATE",
            "http://example.com/",
            "mailto:alice@example.com",
        ] {
            assert!(is_safe_open_url(url), "{url} should be allowed");
        }
        for url in [
            "",
            "javascript:alert(1)",
            "file:///etc/passwd",
            "https://example.com/a b",
            "https://example.com/\nnext",
        ] {
            assert!(!is_safe_open_url(url), "{url} should be refused");
        }
        assert!(open_url_with("/bin/true", "file:///etc/passwd")
            .unwrap_err()
            .contains("unsafe"));

        let directory = TempDir::new();
        let capture = directory.0.join("url");
        let opener = directory.0.join("fake-opener");
        fs::write(
            &opener,
            format!(
                "#!/bin/sh\nprintf '%s\\n' \"$1\" > \"{}\"\n",
                capture.display()
            ),
        )
        .unwrap();
        fs::set_permissions(&opener, fs::Permissions::from_mode(0o700)).unwrap();
        let url =
            "https://calendar.google.com/calendar/render?action=TEMPLATE&dates=20261228/20261229";
        let mut spawn_error = None;
        for _ in 0..50 {
            match open_url_with(opener.to_str().unwrap(), url) {
                Ok(()) => {
                    spawn_error = None;
                    break;
                }
                Err(error) if error.contains("Text file busy") => {
                    spawn_error = Some(error);
                    std::thread::sleep(Duration::from_millis(10));
                }
                Err(error) => panic!("unexpected opener error: {error}"),
            }
        }
        assert!(spawn_error.is_none(), "opener failed: {spawn_error:?}");
        let deadline = Instant::now() + Duration::from_secs(5);
        let mut captured = String::new();
        while Instant::now() < deadline {
            if let Ok(text) = fs::read_to_string(&capture) {
                if !text.is_empty() {
                    captured = text;
                    break;
                }
            }
            std::thread::sleep(Duration::from_millis(10));
        }
        assert_eq!(captured, format!("{url}\n"));
    }
}
