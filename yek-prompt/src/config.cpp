#include "config.h"
#include <common-qt/core.h>


#include <QUuid>

QString expandPath(const QString &input) {
    return CommonUi::PathUtils::expand(input);
}

QString configFilePath() {
    return CommonUi::JsonStore::configPath(QStringLiteral("yek-prompt"),
                                           QStringLiteral("config.json"));
}

void AppConfig::afterLoad() {
    QList<PathGroup> validGroups;
    for (PathGroup &group : groups) {
        if (group.id.isEmpty()) {
            group.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        }
        if (group.paths.isEmpty()) {
            continue;
        }
        if (group.name.isEmpty()) {
            group.name = groupNameForPaths(group.paths);
        }
        validGroups.append(group);
    }
    groups = std::move(validGroups);
}

AppConfig loadConfig() {
    return AppConfig::loadFrom(configFilePath());
}

void saveConfig(const AppConfig &config) {
    config.saveTo(configFilePath());
}
