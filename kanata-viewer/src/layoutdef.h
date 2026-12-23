#pragma once

#include "models.h"
#include <QHash>
#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>

// Layout slot and key action presentation types.

struct LayoutSlot {
    int defsrcIndex = 0;
    QString section;
    int row = 0;
    int col = 0;
    double width = 1.0;
};

struct ActionPresentation {
    QString friendlyLabel;
    QString badgeLabel;
    QString badgeColor;
    bool isTrans = false;
    bool isNoop = false;
    bool isPassthrough = false;
    QString summary;
    QList<QPair<QString, QString>> breakdownItems;
    QStringList notes;
    QString rawDefinition;
};

QPair<QString, QString> getSpanishLegends(const QString &key);
QHash<int, LayoutSlot> buildV8MaxLayoutMap(const QStringList &defsrc = {});
ActionPresentation getActionPresentation(const KeyDefinition &keyDef,
                                        const QString &layerName,
                                        const KanataConfig *config = nullptr);
