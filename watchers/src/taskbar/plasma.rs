//! KDE Plasma scripting through native D-Bus (`org.kde.PlasmaShell.evaluateScript`).

use std::process::{Command, Stdio};

use serde::Deserialize;
use zbus::blocking::Connection;

use super::core::effective_launchers;
use super::model::TaskManager;
use super::state::State;

pub const SUPPORTED_PLUGINS: [&str; 2] = ["org.kde.plasma.icontasks", "org.kde.plasma.taskmanager"];

const QUERY_SCRIPT: &str = r#"
var supported = {
    "org.kde.plasma.icontasks": true,
    "org.kde.plasma.taskmanager": true
};
var result = [];
for (var panelIndex = 0; panelIndex < panelIds.length; ++panelIndex) {
    var panel = panelById(panelIds[panelIndex]);
    if (!panel) continue;
    var widgets = panel.widgets();
    for (var widgetIndex = 0; widgetIndex < widgets.length; ++widgetIndex) {
        var widget = widgets[widgetIndex];
        if (!supported[widget.type]) continue;
        widget.currentConfigGroup = [];
        var root = widget.readConfig("launchers", "");
        widget.currentConfigGroup = ["General"];
        var general = widget.readConfig("launchers", "");
        result.push({
            panel: panel.id,
            screen: panel.screen,
            widget: widget.id,
            plugin: widget.type,
            root: String(root || ""),
            general: String(general || "")
        });
    }
}
print(JSON.stringify(result));
"#;

#[derive(Debug, Deserialize)]
struct RawManagerRecord {
    panel: i64,
    screen: i64,
    widget: i64,
    plugin: String,
    root: String,
    general: String,
}

pub struct PlasmaClient {
    connection: Option<Connection>,
}

impl PlasmaClient {
    pub fn new() -> Result<Self, String> {
        let connection = crate::dbus::session()
            .ok_or_else(|| "could not connect to session bus".to_string())?;
        Ok(Self {
            connection: Some(connection),
        })
    }

    pub fn deferred() -> Self {
        Self { connection: None }
    }

    fn ensure_connection(&mut self) -> Result<Connection, String> {
        if self.connection.is_none() {
            *self = Self::new()?;
        }
        self.connection
            .clone()
            .ok_or_else(|| "Plasma D-Bus connection not ready".to_string())
    }

    pub fn evaluate(&mut self, script: &str) -> Result<String, String> {
        let conn = self.ensure_connection()?;
        let msg = conn
            .call_method(
                Some("org.kde.plasmashell"),
                "/PlasmaShell",
                Some("org.kde.PlasmaShell"),
                "evaluateScript",
                &(script),
            )
            .map_err(|e| {
                if matches!(e, zbus::Error::InputOutput(_)) {
                    self.connection = None;
                    crate::dbus::clear_session();
                }
                format!("evaluateScript call failed: {e}")
            })?;

        let output: String = msg
            .body()
            .deserialize()
            .map_err(|e| format!("could not decode evaluateScript output: {e}"))?;
        Ok(output.trim().to_string())
    }

    pub fn refresh_launcher_model(&self) -> Result<(), String> {
        let status = Command::new("kbuildsycoca6")
            .arg("--noincremental")
            .stdin(Stdio::null())
            .stdout(Stdio::piped())
            .stderr(Stdio::piped())
            .status()
            .map_err(|e| format!("failed to execute kbuildsycoca6: {e}"))?;

        if !status.success() {
            return Err(format!("kbuildsycoca6 returned exit code {status}"));
        }
        Ok(())
    }

    pub fn task_managers(&mut self, state: &State) -> Result<Vec<TaskManager>, String> {
        let output = self.evaluate(QUERY_SCRIPT)?;
        if output.is_empty() {
            return Ok(Vec::new());
        }

        let records: Vec<RawManagerRecord> = serde_json::from_str(&output)
            .map_err(|e| format!("invalid task manager data returned by Plasma: {e}"))?;

        let mut managers = Vec::with_capacity(records.len());
        for rec in records {
            if !SUPPORTED_PLUGINS.contains(&rec.plugin.as_str()) {
                return Err(format!("unsupported task manager plugin: {}", rec.plugin));
            }
            let widget_id = rec.widget as i32;
            let previous = state.previous_for_widget(widget_id);
            let launchers = effective_launchers(&rec.root, &rec.general, previous.as_deref());

            managers.push(TaskManager {
                panel: rec.panel as i32,
                screen: rec.screen as i32,
                widget: widget_id,
                plugin: rec.plugin,
                root: rec.root,
                general: rec.general,
                launchers,
            });
        }

        managers.sort_by_key(|m| (m.screen, m.panel, m.widget));
        Ok(managers)
    }

    pub fn set_all_launchers(&mut self, launchers: &str) -> Result<(), String> {
        let target_items: Vec<&str> = launchers.split(',').filter(|s| !s.is_empty()).collect();
        let target_json = serde_json::to_string(&target_items).unwrap_or_else(|_| "[]".to_string());
        let plugins_json = serde_json::to_string(&serde_json::json!({
            "org.kde.plasma.icontasks": true,
            "org.kde.plasma.taskmanager": true
        }))
        .unwrap();

        let script = format!(
            r#"
var target = {target_json};
var supported = {plugins_json};
for (var panelIndex = 0; panelIndex < panelIds.length; ++panelIndex) {{
    var panel = panelById(panelIds[panelIndex]);
    if (!panel) continue;
    var widgets = panel.widgets();
    for (var widgetIndex = 0; widgetIndex < widgets.length; ++widgetIndex) {{
        var widget = widgets[widgetIndex];
        if (!supported[widget.type]) continue;
        widget.currentConfigGroup = [];
        widget.writeConfig("launchers", target);
        widget.currentConfigGroup = ["General"];
        widget.writeConfig("launchers", target);
        widget.currentConfigGroup = [];
        widget.reloadConfig();
    }}
}}
"#
        );

        self.evaluate(&script)?;
        self.refresh_launcher_model()
    }

    pub fn set_widget_keys(
        &mut self,
        widget_id: i32,
        root: &str,
        general: &str,
    ) -> Result<(), String> {
        let root_items: Vec<&str> = root.split(',').filter(|s| !s.is_empty()).collect();
        let general_items: Vec<&str> = general.split(',').filter(|s| !s.is_empty()).collect();
        let root_json = serde_json::to_string(&root_items).unwrap_or_else(|_| "[]".to_string());
        let general_json =
            serde_json::to_string(&general_items).unwrap_or_else(|_| "[]".to_string());
        let plugins_json = serde_json::to_string(&serde_json::json!({
            "org.kde.plasma.icontasks": true,
            "org.kde.plasma.taskmanager": true
        }))
        .unwrap();

        let script = format!(
            r#"
var targetWidget = {widget_id};
var rootTarget = {root_json};
var generalTarget = {general_json};
var supported = {plugins_json};
for (var panelIndex = 0; panelIndex < panelIds.length; ++panelIndex) {{
    var panel = panelById(panelIds[panelIndex]);
    if (!panel) continue;
    var widgets = panel.widgets();
    for (var widgetIndex = 0; widgetIndex < widgets.length; ++widgetIndex) {{
        var widget = widgets[widgetIndex];
        if (widget.id !== targetWidget) continue;
        if (!supported[widget.type]) continue;
        widget.currentConfigGroup = [];
        widget.writeConfig("launchers", rootTarget);
        widget.currentConfigGroup = ["General"];
        widget.writeConfig("launchers", generalTarget);
        widget.currentConfigGroup = [];
        widget.reloadConfig();
    }}
}}
"#
        );

        self.evaluate(&script)?;
        Ok(())
    }
}
