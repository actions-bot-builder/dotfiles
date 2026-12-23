#include "keyboardview.h"
#include <common-qt/widgets.h>

KeyboardViewWidget::KeyboardViewWidget(const KanataConfig *config, QWidget *parent)
    : QWidget(parent),
      m_config(config),
      m_layoutMap(buildV8MaxLayoutMap(config ? config->defsrc : QStringList())) {
    initUi();
}

void KeyboardViewWidget::initUi() {
    auto *mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(8, 8, 8, 8);
    mainLayout->setSpacing(10);

    // 1. Programmable Keys M1 - M4
    auto *topContainer = new QFrame(this);
    auto *topHLayout = new QHBoxLayout(topContainer);
    topHLayout->setContentsMargins(0, 0, 0, 0);
    topHLayout->setSpacing(8);

    m_progButtonsLayout = new QHBoxLayout();
    m_progButtonsLayout->setSpacing(8);
    topHLayout->addLayout(m_progButtonsLayout);
    topHLayout->addStretch();
    mainLayout->addWidget(topContainer);

    // 2. Alice 65% Spanish Layout (Rows 1 to 5)
    auto *aliceContainer = new QFrame(this);
    auto *aliceVLayout = new QVBoxLayout(aliceContainer);
    aliceVLayout->setContentsMargins(0, 0, 0, 0);
    aliceVLayout->setSpacing(4);

    for (int r = 0; r < 5; ++r) {
        auto *rowBox = new QHBoxLayout();
        rowBox->setSpacing(0);
        auto *leftHalf = new QHBoxLayout();
        leftHalf->setSpacing(4);
        auto *rightHalf = new QHBoxLayout();
        rightHalf->setSpacing(4);

        rowBox->addLayout(leftHalf);
        rowBox->addSpacing(28); // Alice Ergonomic Split Gap
        rowBox->addLayout(rightHalf);
        rowBox->addStretch();

        aliceVLayout->addLayout(rowBox);
        m_rowLayouts.append(QPair<QHBoxLayout *, QHBoxLayout *>(leftHalf, rightHalf));
    }
    mainLayout->addWidget(aliceContainer);

    // 3. Extra controls & mouse functions
    auto *extrasContainer = new QFrame(this);
    m_extrasGrid = new QGridLayout(extrasContainer);
    m_extrasGrid->setContentsMargins(0, 8, 0, 0);
    m_extrasGrid->setSpacing(6);
    mainLayout->addWidget(extrasContainer);

    mainLayout->addStretch();
    buildKeyWidgets();
}

void KeyboardViewWidget::buildKeyWidgets() {
    if (!m_config || !m_config->layers.contains(m_currentLayerName)) {
        return;
    }

    const Layer layer = m_config->layers.value(m_currentLayerName);
    for (int idx = 0; idx < layer.keys.size(); ++idx) {
        const KeyDefinition &kd = layer.keys[idx];
        const LayoutSlot slot = m_layoutMap.value(idx, {idx, QStringLiteral("extras"), idx / 4, idx % 4, 1.0});
        const double widthRatio = (slot.width > 0.0) ? slot.width : 1.0;

        auto *widget = new KeyCapWidget(kd, m_currentLayerName, m_config, widthRatio, this);
        connect(widget, &KeyCapWidget::clicked, this, &KeyboardViewWidget::onKeyWidgetClicked);
        connect(widget, &KeyCapWidget::hovered, this, &KeyboardViewWidget::onKeyWidgetHovered);
        m_keyWidgets.insert(idx, widget);

        if (slot.section == QStringLiteral("main_left")) {
            const int rIdx = slot.row - 1;
            if (rIdx >= 0 && rIdx < m_rowLayouts.size()) {
                m_rowLayouts[rIdx].first->addWidget(widget);
            }
        } else if (slot.section == QStringLiteral("main_right")) {
            const int rIdx = slot.row - 1;
            if (rIdx >= 0 && rIdx < m_rowLayouts.size()) {
                m_rowLayouts[rIdx].second->addWidget(widget);
            }
        } else if (slot.section == QStringLiteral("programmable")) {
            m_progButtonsLayout->addWidget(widget);
        } else if (slot.section == QStringLiteral("extras")) {
            m_extrasGrid->addWidget(widget, slot.row, slot.col, 1, 1);
        }
    }
}

void KeyboardViewWidget::setConfig(const KanataConfig *config) {
    m_config = config;
    if (m_config) {
        m_layoutMap = buildV8MaxLayoutMap(m_config->defsrc);
    }
    setLayer(m_currentLayerName);
}

void KeyboardViewWidget::setLayer(const QString &layerName) {
    m_currentLayerName = layerName;
    if (!m_config || !m_config->layers.contains(m_currentLayerName)) {
        return;
    }

    const Layer layer = m_config->layers.value(m_currentLayerName);
    for (int idx = 0; idx < layer.keys.size(); ++idx) {
        if (m_keyWidgets.contains(idx)) {
            m_keyWidgets[idx]->updateKeyDef(layer.keys[idx], m_currentLayerName);
        }
    }

    if (m_selectedKeyIndex != -1 && m_keyWidgets.contains(m_selectedKeyIndex)) {
        emit keyClicked(m_keyWidgets[m_selectedKeyIndex]->keyDef());
    }
}

void KeyboardViewWidget::filterKeys(const QString &query) {
    const QString q = query.trimmed().toLower();
    for (auto *widget : m_keyWidgets) {
        if (q.isEmpty()) {
            widget->setHighlighted(false);
            continue;
        }

        const KeyDefinition &kd = widget->keyDef();
        const ActionPresentation &pres = widget->presentation();
        const bool matches =
            kd.srcName.toLower().contains(q) ||
            kd.actionRaw.toLower().contains(q) ||
            kd.resolvedAction.toLower().contains(q) ||
            kd.comment.toLower().contains(q) ||
            kd.aliasComment.toLower().contains(q) ||
            widget->primaryLegend().toLower().contains(q) ||
            widget->secondaryLegend().toLower().contains(q) ||
            pres.friendlyLabel.toLower().contains(q) ||
            pres.summary.toLower().contains(q);

        widget->setHighlighted(matches);
    }
}

void KeyboardViewWidget::onKeyWidgetClicked(const KeyDefinition &keyDef) {
    if (m_selectedKeyIndex != -1 && m_keyWidgets.contains(m_selectedKeyIndex)) {
        m_keyWidgets[m_selectedKeyIndex]->setSelected(false);
    }

    m_selectedKeyIndex = keyDef.index;
    if (m_keyWidgets.contains(keyDef.index)) {
        m_keyWidgets[keyDef.index]->setSelected(true);
    }

    emit keyClicked(keyDef);
}

void KeyboardViewWidget::onKeyWidgetHovered(const KeyDefinition &keyDef) {
    emit keyHovered(keyDef);
}

