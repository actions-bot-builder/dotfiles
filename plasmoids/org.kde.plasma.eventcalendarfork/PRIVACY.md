# Privacy Policy for Event Calendar

A privacy policy is required for Google to authorize access to sensitive API scopes like the Google Calendar and Google Tasks APIs.

This plasmoid is open-source software that runs locally on your computer.

---

## 1. Overview & Data Ownership

- **Private by design:** All network communications take place directly between your local machine and the respective service providers (Google, your weather provider, or remote iCalendar feeds).
- **No intermediary servers:** There are no developer-owned proxy servers, telemetry endpoints, or relay services in between. Your personal schedule, tasks, credentials, and settings never pass through or get stored on any third-party developer server.

---

## 2. Google Calendar and Tasks Integration

By default, the widget will not connect to Google. Connection only occurs if you explicitly sign in through the widget settings.

### Data Accessed
When authenticated, the widget accesses:
- **Calendar metadata:** List of your calendars and their display colors.
- **Calendar events:** Event summaries, dates, times, locations, and descriptions.
- **Tasks:** Task titles, notes, due dates, and completion status.

### How Data Is Used
- Event and task data are displayed in your KDE Plasma panel, calendar pop-up, and agenda view.
- When requested by you (e.g. creating, editing, or deleting an event/task or checking off a task), the widget sends those modifications to the Google Calendar or Google Tasks API.
- The widget periodically synchronizes data in the background to keep your agenda up to date.

### Local Storage & Credentials
- **Events & Tasks Cache:** A local cache of your calendars and events is stored on your computer so the widget continues to function when offline.
- **Tokens & Credentials:** Refresh tokens and client secrets are stored securely in your system keyring (`KWallet` or Secret Service via `secret-tool` / `secret_store.py`). Non-sensitive account identifiers and local cache entries are saved in your user configuration (`~/.config/plasma-org.kde.plasma.desktop-appletsrc`).
- You can revoke access at any time through the widget settings by removing the account, or by visiting [Google Account Permissions](https://myaccount.google.com/permissions).

### Developer Metrics
When using the built-in Google Cloud client, Google provides the project maintainer with aggregated API usage statistics (e.g., daily request counts, percentage of HTTP 200 responses vs. HTTP errors). These metrics are strictly anonymous totals across all users, do not identify individuals, and contain no calendar content or personal data. When you use your own Google Cloud Client ID and Secret, even these aggregate metrics remain entirely within your own Google Cloud console.

You may also review [Google's Privacy Policy](https://policies.google.com/privacy).

---

## 4. iCalendar (.ics) and Local PIM Calendars

- **iCalendar feeds:** If you add custom `.ics` URLs, requests are made directly to the host serving the feed.
- **KDE PIM / Akonadi:** If enabled, the widget communicates with your local Akonadi calendar services via the Plasma Calendar subsystem. No local PIM data leaves your computer.

---

## 5. Software Distribution & Updates

- **GitHub / AUR:** If cloned or installed via GitHub or the Arch Linux AUR, transactions are governed by [GitHub's Privacy Statement](https://docs.github.com/en/site-policy/privacy-policies/github-privacy-statement).
- Release download statistics provided by GitHub are aggregate counts and do not expose user identities or origins to the developer.

---

## 6. Contact

For questions or issues regarding this widget open an issue in the [GitHub repository](https://github.com/actions-bot-builder/dotfiles).
