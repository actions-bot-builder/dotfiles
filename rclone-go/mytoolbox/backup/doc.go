// Package backup implements the OmniTray Backup plugin: it watches configured
// files and copies them to a destination when their comparison key changes.
//
// Each configured job chooses a comparison strategy (the root "checksum" field
// of a JSON document, as used by Chrome's Bookmarks file, or the SHA-256 digest
// of the file) and is copied only when the source and destination differ.
//
// A job may list the hostnames it runs on, and "{hostname}" in its source or
// destination is replaced with the local hostname, so one config entry gives
// every machine its own backup file. The config loader rejects jobs whose
// resolved destinations would overlap.
package backup
