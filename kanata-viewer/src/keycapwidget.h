#pragma once

#include "layoutdef.h"
#include "models.h"
#include <QFrame>

// Widget rendering one keyboard keycap.

class KeyCapWidget : public QFrame {
    Q_OBJECT
public:
    static constexpr int BASE_UNIT_W = 58;
    static constexpr int BASE_UNIT_H = 56;

    explicit KeyCapWidget(KeyDefinition keyDef,
                          QString layerName = QStringLiteral("base"),
                          const KanataConfig *config = nullptr,
                          double widthRatio = 1.0,
                          QWidget *parent = nullptr);

    void updateKeyDef(const KeyDefinition &keyDef, const QString &layerName);
    void setSelected(bool selected);
    void setHighlighted(bool highlighted);

    const KeyDefinition &keyDef() const { return m_keyDef; }
    const ActionPresentation &presentation() const { return m_presentation; }
    QString primaryLegend() const { return m_primaryLegend; }
    QString secondaryLegend() const { return m_secondaryLegend; }

signals:
    void clicked(const KeyDefinition &keyDef);
    void hovered(const KeyDefinition &keyDef);

protected:
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

private:
    void updateTooltip();

    KeyDefinition m_keyDef;
    QString m_layerName;
    const KanataConfig *m_config = nullptr;
    double m_widthRatio = 1.0;
    bool m_isSelected = false;
    bool m_isHovered = false;
    bool m_isHighlighted = false;

    QString m_primaryLegend;
    QString m_secondaryLegend;
    ActionPresentation m_presentation;
};
