#pragma once

#include "model.h"

#include <common-qt/app_config.h>
#include <QList>
#include <QString>
#include <QStringList>
#include <tuple>

// Persisted Yek Prompt presets and application config.

struct Preset {
    QString name;
    QStringList paths;

    static const auto &jsonFields() {
        using CommonUi::JsonMapping::field;
        static const auto fields =
            std::tuple{field("name", &Preset::name), field("paths", &Preset::paths)};
        return fields;
    }
};

struct AppConfig : CommonUi::AppConfigBase<AppConfig> {
    // Bump when the stored keys change: older builds then leave config.json alone.
    static constexpr int kDataRevision = 1;

    QList<Preset> presets;
    QStringList knownPaths;
    /// Path groups, so a collapsed set of files stays grouped across restarts.
    QList<PathGroup> groups;
    QString customYekArgs;

    static const auto &jsonFields() {
        using CommonUi::JsonMapping::field;
        static const auto fields =
            std::tuple{field("presets", &AppConfig::presets),
                       field("known_paths", &AppConfig::knownPaths),
                       field("groups", &AppConfig::groups),
                       field("custom_yek_args", &AppConfig::customYekArgs)};
        return fields;
    }

    void afterLoad();
};

QString expandPath(const QString &input);
QString configFilePath();
AppConfig loadConfig();
void saveConfig(const AppConfig &config);
