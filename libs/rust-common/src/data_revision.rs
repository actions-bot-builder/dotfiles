//! Shared `data_revision` / `schema_version` comparison helpers for JSON files.

use serde_json::{Map, Value};

/// Reads a numeric revision marker from a JSON object.
///
/// Missing keys return `0` (legacy/unversioned). Non-numeric, negative, float,
/// or out-of-range values return `u64::MAX` so older builds fail closed and do
/// not overwrite files written by newer or unrecognized formats.
pub fn revision_for_key(object: &Map<String, Value>, key: &str) -> u64 {
    match object.get(key) {
        None => 0,
        Some(value) => value.as_u64().unwrap_or(u64::MAX),
    }
}

/// Reads `data_revision` from a JSON value. Non-objects return `0`.
pub fn shared_data_revision(value: &Value) -> u64 {
    match value.as_object() {
        Some(object) => revision_for_key(object, "data_revision"),
        None => 0,
    }
}

#[cfg(test)]
mod tests {
    use super::{revision_for_key, shared_data_revision};
    use serde_json::json;

    #[test]
    fn handles_missing_valid_and_invalid_revisions() {
        assert_eq!(shared_data_revision(&json!({})), 0);
        assert_eq!(shared_data_revision(&json!([])), 0);
        assert_eq!(shared_data_revision(&json!({ "data_revision": 1 })), 1);
        assert_eq!(shared_data_revision(&json!({ "data_revision": 42 })), 42);
        for invalid in [
            json!({ "data_revision": true }),
            json!({ "data_revision": -1 }),
            json!({ "data_revision": 1.5 }),
            json!({ "data_revision": "future" }),
            json!({ "data_revision": null }),
        ] {
            assert_eq!(shared_data_revision(&invalid), u64::MAX);
        }

        let map = json!({ "schema_version": 2 }).as_object().unwrap().clone();
        assert_eq!(revision_for_key(&map, "schema_version"), 2);
        assert_eq!(revision_for_key(&map, "missing"), 0);
    }
}
