#pragma once

#include "keycapwidget.h"
#include "layoutdef.h"
#include "models.h"
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHash>
#include <QWidget>

// Interactive Kanata keyboard layout view.

class KeyboardViewWidget : public QWidget {
    Q_OBJECT
public:
    explicit KeyboardViewWidget(const KanataConfig *config, QWidget *parent = nullptr);

    void setConfig(const KanataConfig *config);
    void setLayer(const QString &layerName);
    void filterKeys(const QString &query);

signals:
    void keyClicked(const KeyDefinition &keyDef);
    void keyHovered(const KeyDefinition &keyDef);

private slots:
    void onKeyWidgetClicked(const KeyDefinition &keyDef);
    void onKeyWidgetHovered(const KeyDefinition &keyDef);

private:
    void initUi();
    void buildKeyWidgets();

    const KanataConfig *m_config = nullptr;
    QString m_currentLayerName = QStringLiteral("base");
    QHash<int, KeyCapWidget *> m_keyWidgets;
    int m_selectedKeyIndex = -1;
    QHash<int, LayoutSlot> m_layoutMap;

    QHBoxLayout *m_progButtonsLayout = nullptr;
    QList<QPair<QHBoxLayout *, QHBoxLayout *>> m_rowLayouts;
    QGridLayout *m_extrasGrid = nullptr;
};
