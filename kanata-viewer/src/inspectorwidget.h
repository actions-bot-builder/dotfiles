#pragma once

#include "models.h"
#include <QFrame>
#include <QLabel>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QWidget>

// Inspector panel showing details for the selected key.

class InspectorWidget : public QWidget {
    Q_OBJECT
public:
    explicit InspectorWidget(QWidget *parent = nullptr);

    void setConfig(const KanataConfig *config) { m_config = config; }
    void inspectKey(const KeyDefinition *keyDef, const QString &layerName);

private:
    void initUi();

    const KanataConfig *m_config = nullptr;

    QScrollArea *m_scroll = nullptr;
    QWidget *m_container = nullptr;
    QVBoxLayout *m_cardLayout = nullptr;

    QFrame *m_headerCard = nullptr;
    QLabel *m_keyTitle = nullptr;
    QLabel *m_categoryBadge = nullptr;
    QLabel *m_keySub = nullptr;

    QFrame *m_actionCard = nullptr;
    QLabel *m_actionName = nullptr;
    QLabel *m_actionToken = nullptr;

    QFrame *m_breakdownCard = nullptr;
    QVBoxLayout *m_breakdownVBox = nullptr;
    QLabel *m_breakdownText = nullptr;

    QFrame *m_notesCard = nullptr;
    QLabel *m_notesLabel = nullptr;

    QFrame *m_rawCard = nullptr;
    QLabel *m_rawText = nullptr;
};
