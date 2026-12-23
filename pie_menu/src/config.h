#pragma once

#include <common-qt/app_config.h>

#include <QHash>
#include <QList>
#include <QString>
#include <optional>
#include <tuple>

// Persisted pie menu configuration and menu items.

struct MenuItem {
    QString label;
    QString icon;
    QString command;
    std::optional<QList<MenuItem>> submenu;
    QString color;
    bool isPreview = false;

    static const auto &jsonFields() {
        using CommonUi::JsonMapping::field;
        static const auto fields =
            std::tuple{field("label", &MenuItem::label), field("icon", &MenuItem::icon),
                       field("command", &MenuItem::command), field("submenu", &MenuItem::submenu),
                       field("color", &MenuItem::color)};
        return fields;
    }
};

/// True when the command runs the yek tool, either directly or through the
/// usual `bash -c 'yek … | wl-copy'` wrapper: those entries copy their prompt
/// to the clipboard, the one action that also has a preview mode.
bool isYekCommand(const QString &command);

/// `command` with yek's non-copying `--peek` preview flag inserted after yek's
/// arguments, before any pipe to the clipboard tool. Returns the command
/// unchanged when it is not a yek command.
QString peekCommand(const QString &command);

/// `command` with ignore patterns for tests appended to yek's arguments,
/// before any pipe to the clipboard tool. Returns the command unchanged when
/// it is not a yek command.
QString noTestsCommand(const QString &command);

struct Config : CommonUi::AppConfigBase<Config> {
    // Bump when the stored keys change: older builds then leave config.json alone.
    static constexpr int kDataRevision = 1;

    QHash<QString, QString> variables;
    QList<MenuItem> menu;

    static const auto &jsonFields() {
        using CommonUi::JsonMapping::field;
        static const auto fields = std::tuple{field("variables", &Config::variables),
                                              field("menu", &Config::menu)};
        return fields;
    }

    static QString getConfigPath();
    static Config loadConfig();
    static Config loadConfigOpt(bool *ok = nullptr);
    static bool saveConfig(const Config &config, QString *error = nullptr);
    static QString expandVars(const QString &text, const QHash<QString, QString> &vars);
};
