#pragma once

#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>

// Kanata configuration, layer and key definition models.

enum class KeyCategory {
    Default,
    Modifier,
    LayerNav,
    TapHold,
    Cmd,
    MediaHw,
    Special,
    Trans,
    Noop
};

inline QString categoryToString(KeyCategory cat) {
    switch (cat) {
    case KeyCategory::Default: return QStringLiteral("default");
    case KeyCategory::Modifier: return QStringLiteral("modifier");
    case KeyCategory::LayerNav: return QStringLiteral("layer_nav");
    case KeyCategory::TapHold: return QStringLiteral("tap_hold");
    case KeyCategory::Cmd: return QStringLiteral("cmd");
    case KeyCategory::MediaHw: return QStringLiteral("media_hw");
    case KeyCategory::Special: return QStringLiteral("special");
    case KeyCategory::Trans: return QStringLiteral("trans");
    case KeyCategory::Noop: return QStringLiteral("noop");
    }
    return QStringLiteral("default");
}

struct KeyDefinition {
    int index = 0;
    QString srcName;
    QString actionRaw;
    QString resolvedAction;
    KeyCategory category = KeyCategory::Default;
    QString comment;
    QString aliasComment;
    QString spanishPrimary;
    QString spanishSecondary;
    QString section = QStringLiteral("main");
    int row = 0;
    int col = 0;
    double width = 1.0;
};

struct Layer {
    QString name;
    QList<KeyDefinition> keys;
    bool isLayerMap = false;
    QString rawText;
};

struct KanataConfig {
    QStringList defsrc;
    QMap<int, QString> defsrcComments;
    QMap<QString, QString> aliases;
    QMap<QString, QString> aliasComments;
    QMap<QString, QString> vars;
    QMap<QString, Layer> layers;
};
