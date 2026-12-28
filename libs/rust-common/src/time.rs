//! Dependency-free civil calendar and UTC/local wall-clock timestamp helpers.

use std::time::{SystemTime, UNIX_EPOCH};

/// Days since 1970-01-01 for a proleptic Gregorian calendar date.
pub fn days_from_civil(year: i64, month: i64, day: i64) -> i64 {
    let adjusted_year = year - i64::from(month <= 2);
    let era = if adjusted_year >= 0 {
        adjusted_year
    } else {
        adjusted_year - 399
    } / 400;
    let year_of_era = adjusted_year - era * 400;
    let adjusted_month = month + if month > 2 { -3 } else { 9 };
    let day_of_year = (153 * adjusted_month + 2) / 5 + day - 1;
    let day_of_era = year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
    era * 146_097 + day_of_era - 719_468
}

/// Inverse of [`days_from_civil`]: returns `(year, month, day)` in the proleptic Gregorian calendar.
pub fn civil_from_days(days: i64) -> (i64, u32, u32) {
    let z = days + 719_468;
    let era = if z >= 0 { z } else { z - 146_096 } / 146_097;
    let doe = (z - era * 146_097) as u64;
    let yoe = (doe - doe / 1460 + doe / 36_524 - doe / 146_096) / 365;
    let year = yoe as i64 + era * 400;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let day = doy - (153 * mp + 2) / 5 + 1;
    let month = if mp < 10 { mp + 3 } else { mp - 9 };
    (year + i64::from(month <= 2), month as u32, day as u32)
}

/// Formats Unix seconds as `YYYY-MM-DDTHH:MM:SSZ` without `unsafe` libc calls.
pub fn format_utc_iso(epoch_secs: i64) -> String {
    let days = epoch_secs.div_euclid(86_400);
    let secs_of_day = epoch_secs.rem_euclid(86_400);
    let (year, month, day) = civil_from_days(days);
    let hour = secs_of_day / 3600;
    let minute = (secs_of_day % 3600) / 60;
    let second = secs_of_day % 60;
    format!("{year:04}-{month:02}-{day:02}T{hour:02}:{minute:02}:{second:02}Z")
}

/// Formats Unix milliseconds as `YYYY-MM-DDTHH:MM:SSZ`.
pub fn format_utc_iso_ms(epoch_ms: u64) -> String {
    format_utc_iso((epoch_ms / 1000) as i64)
}

pub fn now_epoch_secs() -> i64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|duration| duration.as_secs() as i64)
        .unwrap_or(0)
}

pub fn now_epoch_ms() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .unwrap_or_default()
        .as_millis()
        .min(u64::MAX as u128) as u64
}

/// Broken-down local wall-clock time with the UTC offset in seconds.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct LocalDateTime {
    pub year: i32,
    pub month: u32,
    pub day: u32,
    pub hour: u32,
    pub minute: u32,
    pub second: u32,
    pub offset_secs: i64,
}

impl LocalDateTime {
    /// Formats as local ISO-8601 with numeric UTC offset, e.g. `2026-12-28T09:05:07+05:30`.
    pub fn iso_string(&self) -> String {
        let sign = if self.offset_secs >= 0 { '+' } else { '-' };
        let abs = self.offset_secs.unsigned_abs();
        format!(
            "{:04}-{:02}-{:02}T{:02}:{:02}:{:02}{sign}{:02}:{:02}",
            self.year,
            self.month,
            self.day,
            self.hour,
            self.minute,
            self.second,
            abs / 3600,
            (abs % 3600) / 60
        )
    }
}

/// Local wall-clock time at `epoch_secs`, or `None` when libc cannot represent it.
pub fn local_datetime(epoch_secs: i64) -> Option<LocalDateTime> {
    let t = epoch_secs as libc::time_t;
    let mut tm: libc::tm = unsafe { std::mem::zeroed() };
    if unsafe { libc::localtime_r(&t, &mut tm) }.is_null() {
        return None;
    }
    Some(LocalDateTime {
        year: tm.tm_year + 1900,
        month: (tm.tm_mon + 1) as u32,
        day: tm.tm_mday as u32,
        hour: tm.tm_hour as u32,
        minute: tm.tm_min as u32,
        second: tm.tm_sec as u32,
        offset_secs: tm.tm_gmtoff as i64,
    })
}

/// UTC offset in seconds for local time at `epoch_secs`, falling back to zero.
pub fn local_tz_offset_secs(epoch_secs: i64) -> i64 {
    local_datetime(epoch_secs).map_or(0, |local| local.offset_secs)
}

/// Formats local wall-clock time as ISO-8601 with its numeric UTC offset.
pub fn format_local_iso(epoch_secs: i64) -> String {
    local_datetime(epoch_secs)
        .map(|local| local.iso_string())
        .unwrap_or_else(|| "1970-01-01T00:00:00+00:00".to_owned())
}

/// Local calendar day as days since 1970-01-01.
pub fn local_day(epoch_secs: i64) -> Option<i64> {
    local_datetime(epoch_secs).map(|local| {
        days_from_civil(
            i64::from(local.year),
            i64::from(local.month),
            i64::from(local.day),
        )
    })
}

/// Local calendar day for Unix epoch milliseconds.
pub fn local_day_from_millis(epoch_ms: i64) -> Option<i64> {
    local_day(epoch_ms / 1_000)
}

/// Local wall-clock hour in `0..=23`.
pub fn local_hour(epoch_secs: i64) -> Option<u32> {
    local_datetime(epoch_secs).map(|local| local.hour)
}

#[cfg(test)]
mod tests {
    use super::{
        civil_from_days, days_from_civil, format_local_iso, format_utc_iso, format_utc_iso_ms,
        local_datetime, local_day, local_day_from_millis, local_hour, local_tz_offset_secs,
        LocalDateTime,
    };

    #[test]
    fn civil_and_days_round_trip() {
        assert_eq!(days_from_civil(1970, 1, 1), 0);
        assert_eq!(days_from_civil(2024, 2, 29), 19_782);
        assert_eq!(days_from_civil(2026, 12, 10), 20_797);
        for date in [
            (1969, 12, 31),
            (1970, 1, 1),
            (2000, 2, 29),
            (2024, 2, 29),
            (2026, 12, 10),
        ] {
            assert_eq!(civil_from_days(days_from_civil(date.0, date.1 as i64, date.2 as i64)), date);
        }
    }

    #[test]
    fn formats_utc_iso_timestamps() {
        assert_eq!(format_utc_iso(0), "1970-01-01T00:00:00Z");
        assert_eq!(format_utc_iso(-1), "1969-12-31T23:59:59Z");
        assert_eq!(
            format_utc_iso(19_782 * 86_400 + 3661),
            "2024-02-29T01:01:01Z"
        );
        assert_eq!(format_utc_iso_ms(1_500), "1970-01-01T00:00:01Z");
    }

    #[test]
    fn formats_local_iso_with_signed_offsets() {
        let plus = LocalDateTime {
            year: 2026,
            month: 12,
            day: 28,
            hour: 9,
            minute: 5,
            second: 7,
            offset_secs: 19_800,
        };
        assert_eq!(plus.iso_string(), "2026-12-28T09:05:07+05:30");

        let minus = LocalDateTime {
            year: 2026,
            month: 1,
            day: 2,
            hour: 0,
            minute: 0,
            second: 0,
            offset_secs: -18_000,
        };
        assert_eq!(minus.iso_string(), "2026-01-02T00:00:00-05:00");

        let utc = LocalDateTime {
            offset_secs: 0,
            ..plus
        };
        assert_eq!(utc.iso_string(), "2026-12-28T09:05:07+00:00");
    }

    #[test]
    fn local_time_helpers_share_local_datetime() {
        let epoch_secs = 1_700_000_000;
        let local = local_datetime(epoch_secs).expect("localtime_r supports modern epochs");
        assert_eq!(local_tz_offset_secs(epoch_secs), local.offset_secs);
        assert_eq!(local_hour(epoch_secs), Some(local.hour));
        assert_eq!(
            local_day(epoch_secs),
            Some(days_from_civil(
                i64::from(local.year),
                i64::from(local.month),
                i64::from(local.day),
            ))
        );
        assert_eq!(
            local_day_from_millis(epoch_secs * 1_000 + 999),
            local_day(epoch_secs)
        );
        assert_eq!(format_local_iso(epoch_secs), local.iso_string());
    }
}
