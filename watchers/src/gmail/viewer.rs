//! Slint cached-mail viewer for `watchers mail view <account>`.
//!
//! The viewer process reads the account's local mail cache (the daemon already
//! fetched and stored it while idling), shows the first page of 10 messages and
//! appends another 10 on each Load more click. Closing the window ends this
//! process without touching the watcher daemon or its IMAP IDLE connections.

use super::store::Mail;
use slint::VecModel;
use std::rc::Rc;

slint::include_modules!();

pub const PAGE_SIZE: usize = 10;

fn fallback<'a>(value: &'a str, default: &'a str) -> &'a str {
    if value.is_empty() {
        default
    } else {
        value
    }
}

fn truncate_chars(value: &str, max_chars: usize) -> String {
    if value.chars().count() <= max_chars {
        return value.to_string();
    }
    let mut truncated: String = value.chars().take(max_chars.saturating_sub(1)).collect();
    truncated.push('…');
    truncated
}

pub fn mail_entry(mail: &Mail) -> MailEntry {
    let sender = fallback(mail.from.trim(), "(unknown sender)").to_string();
    let subject = fallback(mail.subject.trim(), "(no subject)").to_string();
    let snippet = mail
        .body
        .lines()
        .map(str::trim)
        .find(|line| !line.is_empty())
        .map(|line| truncate_chars(line, 120))
        .unwrap_or_default();
    let body = if mail.body.trim().is_empty() {
        "(no text content)".to_string()
    } else {
        mail.body.trim().to_string()
    };
    MailEntry {
        subject: subject.into(),
        sender: sender.into(),
        preview: snippet.into(),
        body: body.into(),
    }
}

/// Pair of indices for the next page: `(start, end)` within `total`.
pub fn page_bounds(total: usize, loaded: usize) -> (usize, usize) {
    let start = loaded.min(total);
    let end = start.saturating_add(PAGE_SIZE).min(total);
    (start, end)
}

pub fn status_text(loaded: usize, total: usize) -> String {
    if total == 0 {
        "No cached mail".to_string()
    } else {
        format!("Showing {loaded} of {total} cached")
    }
}

/// Build the next page of visible rows and return the new loaded count.
fn next_page_entries(mails: &[Mail], loaded: usize) -> (Vec<MailEntry>, usize) {
    let (start, end) = page_bounds(mails.len(), loaded);
    let entries = mails[start..end].iter().map(mail_entry).collect();
    (entries, end)
}

#[derive(Debug, PartialEq, Eq)]
struct SelectedMail {
    subject: String,
    sender: String,
    body: String,
}

fn selected_mail(mails: &[Mail], index: i32) -> Option<SelectedMail> {
    let mail = usize::try_from(index)
        .ok()
        .and_then(|index| mails.get(index))?;
    let subject = fallback(mail.subject.trim(), "(no subject)").to_string();
    let sender = fallback(mail.from.trim(), "(unknown sender)").to_string();
    let body = if mail.body.trim().is_empty() {
        "(no text content)".to_string()
    } else {
        mail.body.trim().to_string()
    };
    Some(SelectedMail {
        subject,
        sender,
        body,
    })
}

fn apply_selection(window: &MailViewerWindow, mails: &[Mail], index: i32) {
    match selected_mail(mails, index) {
        Some(selected) => {
            window.set_selected_index(index);
            window.set_selected_subject(selected.subject.into());
            window.set_selected_sender(selected.sender.into());
            window.set_selected_body(selected.body.into());
        }
        None => {
            window.set_selected_index(-1);
            window.set_selected_subject("".into());
            window.set_selected_sender("".into());
            window.set_selected_body("".into());
        }
    }
}

pub fn run(account: &str, email: &str, mails: &[Mail]) -> Result<(), String> {
    let all = Rc::new(mails.to_vec());
    let (first_page, first_end) = next_page_entries(&all, 0);
    let model = Rc::new(VecModel::from(first_page));
    let loaded = Rc::new(std::cell::Cell::new(first_end));

    let window = MailViewerWindow::new().map_err(|error| format!("mail viewer: {error}"))?;
    window.set_account(account.into());
    window.set_email(email.into());
    window.set_mails(model.clone().into());
    window.set_total_count(all.len() as i32);
    window.set_has_more(first_end < all.len());
    window.set_status_text(status_text(first_end, all.len()).into());
    if !all.is_empty() {
        apply_selection(&window, &all, 0);
    }

    let weak = window.as_weak();
    let selection_mails = Rc::clone(&all);
    window.on_select_mail(move |index| {
        if let Some(window) = weak.upgrade() {
            apply_selection(&window, &selection_mails, index);
        }
    });

    let weak = window.as_weak();
    let page_mails = Rc::clone(&all);
    let page_model = Rc::clone(&model);
    window.on_load_more(move || {
        if let Some(window) = weak.upgrade() {
            let current = loaded.get().min(page_mails.len());
            let (entries, end) = next_page_entries(&page_mails, current);
            for entry in entries {
                page_model.push(entry);
            }
            loaded.set(end);
            window.set_has_more(end < page_mails.len());
            window.set_status_text(status_text(end, page_mails.len()).into());
        }
    });

    window
        .run()
        .map_err(|error| format!("mail viewer: {error}"))
}

#[cfg(test)]
mod tests {
    use super::{
        mail_entry, next_page_entries, page_bounds, selected_mail, status_text, MailEntry,
        MailViewerWindow, PAGE_SIZE,
    };
    use crate::gmail::store::Mail;
    use slint::ComponentHandle;

    fn mail(subject: &str, from: &str, body: &str) -> Mail {
        Mail {
            subject: subject.to_string(),
            from: from.to_string(),
            body: body.to_string(),
            ..Mail::default()
        }
    }

    #[test]
    fn mail_entry_has_fallbacks_preview_and_trimmed_body() {
        let entry = mail_entry(&mail(
            "  ",
            "",
            "\n  First line of the message\nSecond line  ",
        ));
        assert_eq!(entry.subject, "(no subject)");
        assert_eq!(entry.sender, "(unknown sender)");
        assert_eq!(entry.preview, "First line of the message");
        assert_eq!(entry.body, "First line of the message\nSecond line");

        let empty = mail_entry(&mail("Hello", "Alice <alice@example.com>", "  "));
        assert_eq!(empty.subject, "Hello");
        assert_eq!(empty.sender, "Alice <alice@example.com>");
        assert_eq!(empty.preview, "");
        assert_eq!(empty.body, "(no text content)");

        let long = "x".repeat(150);
        let truncated = mail_entry(&mail("Long", "Bob", &long));
        assert_eq!(truncated.preview.chars().count(), 120);
        assert!(truncated.preview.ends_with('…'));
    }

    #[test]
    fn paging_prefetches_ten_and_load_more_advances_in_tens() {
        assert_eq!(PAGE_SIZE, 10);
        assert_eq!(page_bounds(0, 0), (0, 0));
        assert_eq!(page_bounds(5, 0), (0, 5));
        assert_eq!(page_bounds(25, 0), (0, 10));
        assert_eq!(page_bounds(25, 10), (10, 20));
        assert_eq!(page_bounds(25, 20), (20, 25));
        assert_eq!(page_bounds(25, 25), (25, 25));
        assert_eq!(page_bounds(25, 99), (25, 25));
        assert_eq!(status_text(0, 0), "No cached mail");
        assert_eq!(status_text(10, 25), "Showing 10 of 25 cached");

        let mails: Vec<Mail> = (0..25)
            .map(|index| mail(&format!("Mail {index}"), "Sender", "Body"))
            .collect();
        let (first, loaded) = next_page_entries(&mails, 0);
        assert_eq!(first.len(), 10);
        assert_eq!(first[0].subject, "Mail 0");
        assert_eq!(loaded, 10);
        let (second, loaded) = next_page_entries(&mails, loaded);
        assert_eq!(second.len(), 10);
        assert_eq!(second[0].subject, "Mail 10");
        assert_eq!(loaded, 20);
        let (third, loaded) = next_page_entries(&mails, loaded);
        assert_eq!(third.len(), 5);
        assert_eq!(third[4].subject, "Mail 24");
        assert_eq!(loaded, 25);
        let (done, loaded) = next_page_entries(&mails, loaded);
        assert!(done.is_empty());
        assert_eq!(loaded, 25);
    }

    #[test]
    fn selection_is_bounds_checked_and_uses_fallbacks() {
        let mails = vec![mail("  ", "", "  "), mail("Hello", "Alice", "\n  Body  ")];
        let selected = selected_mail(&mails, 0).expect("first mail");
        assert_eq!(selected.subject, "(no subject)");
        assert_eq!(selected.sender, "(unknown sender)");
        assert_eq!(selected.body, "(no text content)");
        let selected = selected_mail(&mails, 1).expect("second mail");
        assert_eq!(selected.subject, "Hello");
        assert_eq!(selected.sender, "Alice");
        assert_eq!(selected.body, "Body");
        assert!(selected_mail(&mails, -1).is_none());
        assert!(selected_mail(&mails, 2).is_none());
        assert!(selected_mail(&mails, i32::MAX).is_none());
    }

    #[test]
    fn slint_sources_use_shared_design_token_components() {
        let viewer = include_str!("../../ui/mail_viewer.slint");
        let components = include_str!("../../../libs/common-qt-slint/ui/components.slint");
        assert!(viewer
            .contains("import { DesignTokens } from \"@common-qt-slint/DesignTokens.slint\";"));
        for component in [
            "Badge",
            "Button",
            "Caption",
            "Card",
            "Divider",
            "EmptyState",
            "ListRow",
            "PaneHeader",
            "SectionTitle",
        ] {
            assert!(
                components.contains(&format!("export component {component} ")),
                "missing shared component {component}"
            );
            assert!(
                viewer.contains(&format!("    {component},")),
                "mail viewer does not import {component}"
            );
        }
        assert!(components.contains("import { DesignTokens } from \"DesignTokens.slint\";"));
        assert!(viewer.contains("preview: mail.preview;"));
        assert!(components.contains("in property <string> preview:"));
        assert!(!viewer.contains('#'), "viewer must use design tokens");
        assert!(
            !components.contains('#'),
            "components must use design tokens"
        );
    }

    #[test]
    fn viewer_renders_selected_and_empty_states_headlessly() {
        use i_slint_backend_testing::{TestingBackend, TestingBackendOptions};

        slint::platform::set_platform(Box::new(TestingBackend::new(TestingBackendOptions {
            renderer_name: Some("software".into()),
            ..Default::default()
        })))
        .expect("testing backend must be the first platform");

        let window = MailViewerWindow::new().expect("create viewer window");
        window.set_account("pushkaflow".into());
        window.set_email("pushkaflow@gmail.com".into());
        window.set_total_count(12);
        window.set_has_more(true);
        window.set_status_text("Showing 2 of 12 cached".into());
        let entries = vec![
            MailEntry {
                subject: "Invoice ready".into(),
                sender: "Alice <alice@example.com>".into(),
                preview: "First line of the message".into(),
                body: "First line of the message\nSecond line".into(),
            },
            MailEntry {
                subject: "Hello".into(),
                sender: "Bob".into(),
                preview: "Short preview".into(),
                body: "Short preview".into(),
            },
        ];
        window.set_mails(std::rc::Rc::new(slint::VecModel::from(entries)).into());
        window.set_selected_index(0);
        window.set_selected_subject("Invoice ready".into());
        window.set_selected_sender("Alice <alice@example.com>".into());
        window.set_selected_body("First line of the message\nSecond line".into());

        window.window().set_size(slint::PhysicalSize::new(960, 640));
        window.show().expect("show viewer");
        slint::platform::update_timers_and_animations();
        let selected = window
            .window()
            .take_snapshot()
            .expect("viewer did not render");
        assert_eq!(
            (selected.width(), selected.height()),
            (960, 640),
            "viewer layout size"
        );
        let selected_pixels = selected.as_bytes().as_chunks::<4>().0;
        let first = selected_pixels[0];
        assert!(selected_pixels.iter().any(|pixel| pixel[..3] != first[..3]));

        window.set_mails(std::rc::Rc::new(slint::VecModel::<MailEntry>::from(Vec::new())).into());
        window.set_selected_index(-1);
        window.set_total_count(0);
        window.set_has_more(false);
        window.set_status_text("No cached mail".into());
        window.set_selected_subject("".into());
        window.set_selected_sender("".into());
        window.set_selected_body("".into());
        slint::platform::update_timers_and_animations();
        let empty = window
            .window()
            .take_snapshot()
            .expect("empty viewer did not render");
        assert_eq!((empty.width(), empty.height()), (960, 640));
        let empty_pixels = empty.as_bytes().as_chunks::<4>().0;
        let first = empty_pixels[0];
        assert!(empty_pixels.iter().any(|pixel| pixel[..3] != first[..3]));
        assert_ne!(
            selected.as_bytes(),
            empty.as_bytes(),
            "empty state must differ from selected mail state"
        );
    }
}
