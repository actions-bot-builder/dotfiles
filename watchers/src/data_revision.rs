//! Revision handling for user-editable JSONC configuration shared between PCs.

use serde_json::Value;

pub const CONFIG_DATA_REVISION: u64 = 1;

pub fn shared_data_revision(value: &Value) -> u64 {
    let Some(revision) = value.get("data_revision") else {
        return 0;
    };
    revision.as_u64().unwrap_or(u64::MAX)
}

pub fn parse_jsonc(text: &str) -> Result<Value, String> {
    let value: Value = jsonc_parser::parse_to_serde_value(text, &Default::default())
        .map_err(|error| error.to_string())?;
    let revision = shared_data_revision(&value);
    if revision > CONFIG_DATA_REVISION {
        eprintln!(
            "watchers: configuration has data_revision {revision}; loading supported fields only"
        );
    }
    Ok(value)
}

#[cfg(test)]
mod tests {
    use super::{parse_jsonc, shared_data_revision, CONFIG_DATA_REVISION};
    use serde_json::json;

    #[test]
    fn shared_revision_treats_missing_as_legacy_and_invalid_as_newer() {
        assert_eq!(shared_data_revision(&json!({})), 0);
        assert_eq!(shared_data_revision(&json!({ "data_revision": 1 })), 1);
        for value in [
            json!({ "data_revision": true }),
            json!({ "data_revision": -1 }),
            json!({ "data_revision": 1.5 }),
            json!({ "data_revision": "future" }),
        ] {
            assert_eq!(shared_data_revision(&value), u64::MAX);
        }
    }

    #[test]
    fn future_configuration_revision_keeps_known_and_unknown_values_readable() {
        let value = parse_jsonc(
            r#"{
                "data_revision": 2,
                "known": "value",
                "future_setting": { "nested": true },
            }"#,
        )
        .expect("future configurations remain readable");
        assert_eq!(shared_data_revision(&value), CONFIG_DATA_REVISION + 1);
        assert_eq!(value["known"], "value");
        assert_eq!(value["future_setting"]["nested"], true);
    }
}
