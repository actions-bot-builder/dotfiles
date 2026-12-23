#include "keycapwidget.h"
#include <common-qt/widgets.h>
#include "styles.h"
#include <common-qt/theme.h>

KeyCapWidget::KeyCapWidget(KeyDefinition keyDef, QString layerName, const KanataConfig *config,
                           double widthRatio, QWidget *parent)
    : QFrame(parent), m_keyDef(std::move(keyDef)), m_layerName(std::move(layerName)),
      m_config(config), m_widthRatio(std::max(1.0, widthRatio)) {

  const auto legends = getSpanishLegends(m_keyDef.srcName);
  m_primaryLegend = legends.first;
  m_secondaryLegend = legends.second;

  setMouseTracking(true);
  setCursor(Qt::PointingHandCursor);

  const int widthPx = static_cast<int>(BASE_UNIT_W * m_widthRatio);
  setFixedSize(widthPx, BASE_UNIT_H);

  m_presentation = getActionPresentation(m_keyDef, m_layerName, m_config);
  updateTooltip();
}

void KeyCapWidget::updateKeyDef(const KeyDefinition &keyDef, const QString &layerName) {
  m_keyDef = keyDef;
  m_layerName = layerName;
  m_presentation = getActionPresentation(m_keyDef, m_layerName, m_config);
  updateTooltip();
  update();
}

void KeyCapWidget::setSelected(bool selected) {
  m_isSelected = selected;
  update();
}

void KeyCapWidget::setHighlighted(bool highlighted) {
  m_isHighlighted = highlighted;
  update();
}

void KeyCapWidget::updateTooltip() {
  if (m_presentation.isTrans) {
    setToolTip(
        QStringLiteral("<b>%1</b> (Transparent — inherits base action)").arg(m_primaryLegend));
    return;
  }
  if (m_presentation.isNoop) {
    setToolTip(QStringLiteral("<b>%1</b> (Disabled / No-Op)").arg(m_primaryLegend));
    return;
  }
  if (m_presentation.isPassthrough) {
    QString tip = QStringLiteral("<b>%1</b>: Native keypress").arg(m_primaryLegend);
    if (!m_secondaryLegend.isEmpty()) {
      tip += QStringLiteral(" [%1]").arg(m_secondaryLegend);
    }
    setToolTip(tip);
    return;
  }

  QString tip =
      QStringLiteral("<div style='font-size: 13px;'><b>%1</b> → <b style='color: %2;'>%3</b>")
          .arg(m_primaryLegend, m_presentation.badgeColor, m_presentation.friendlyLabel);
  if (m_keyDef.actionRaw != m_presentation.friendlyLabel) {
    tip += QStringLiteral("<br><span style='color: %1;'>Token: %2</span>")
               .arg(CommonUi::themeColor(CommonUi::ColorRole::Accent).name(), m_keyDef.actionRaw);
  }

  if (!m_presentation.breakdownItems.isEmpty()) {
    tip += QStringLiteral("<br><br>");
    for (const auto &item : m_presentation.breakdownItems) {
      tip += QStringLiteral("<b>%1:</b> %2<br>").arg(item.first, item.second);
    }
  }
  if (!m_presentation.notes.isEmpty()) {
    tip += QStringLiteral("<br>");
    for (const QString &n : m_presentation.notes) {
      tip += QStringLiteral("<i>%1</i><br>").arg(n);
    }
  }
  tip += QStringLiteral("</div>");
  setToolTip(tip);
}

void KeyCapWidget::enterEvent(QEnterEvent *event) {
  m_isHovered = true;
  emit hovered(m_keyDef);
  update();
  QFrame::enterEvent(event);
}

void KeyCapWidget::leaveEvent(QEvent *event) {
  m_isHovered = false;
  update();
  QFrame::leaveEvent(event);
}

void KeyCapWidget::mousePressEvent(QMouseEvent *event) {
  if (event->button() == Qt::LeftButton) {
    emit clicked(m_keyDef);
  }
  QFrame::mousePressEvent(event);
}

void KeyCapWidget::paintEvent(QPaintEvent *) {
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);

  KeyColorScheme palette = getKeyColorScheme(m_keyDef.category);
  QColor bgColor = palette.bg;
  QColor borderColor = palette.border;
  QColor actionColor = palette.action;
  QColor primaryColor = palette.primary;
  QColor subColor = palette.sub;

  if (m_presentation.isTrans) {
    const KeyColorScheme muted = KanataStyle::muted(0.04);
    bgColor = muted.bg;
    borderColor = muted.border;
    primaryColor = muted.primary;
    subColor = muted.sub;
  } else if (m_presentation.isNoop) {
    const KeyColorScheme muted = KanataStyle::muted(0.02);
    bgColor = muted.bg;
    borderColor = muted.border;
    primaryColor = muted.primary;
    subColor = muted.sub;
  } else if (m_presentation.isPassthrough) {
    bgColor = CommonUi::themeColor(CommonUi::ColorRole::Surface);
    borderColor = CommonUi::themeColor(CommonUi::ColorRole::Border);
    primaryColor = CommonUi::themeColor(CommonUi::ColorRole::PrimaryText);
    subColor = CommonUi::themeColor(CommonUi::ColorRole::SecondaryText);
  }

  if (m_isHovered) {
    bgColor = bgColor.lighter(130);
    borderColor = borderColor.lighter(135);
  }

  if (m_isHighlighted) {
    bgColor = bgColor.lighter(145);
    borderColor = CommonUi::themeColor(CommonUi::ColorRole::Accent);
  }

  const qreal borderWidth = m_isSelected ? 2.5 : 1.0;
  if (m_isSelected) {
    borderColor = CommonUi::themeColor(CommonUi::ColorRole::PrimaryText);
  }

  const QRectF rect(1.0, 1.0, width() - 2.0, height() - 2.0);
  painter.setBrush(bgColor);
  painter.setPen(QPen(borderColor, borderWidth));
  painter.drawRoundedRect(rect, 5.0, 5.0);

  const qreal usableW = width() - 10.0;

  // 1. Transparent
  if (m_presentation.isTrans) {
    QFont fontTrans = font();
    fontTrans.setPointSize(10);
    fontTrans.setBold(false);
    painter.setFont(fontTrans);
    painter.setPen(primaryColor);
    painter.drawText(rect, Qt::AlignCenter, m_primaryLegend);

    if (!m_secondaryLegend.isEmpty()) {
      QFont fontSub = font();
      fontSub.setPointSize(7);
      painter.setFont(fontSub);
      painter.setPen(subColor);
      painter.drawText(QRectF(width() - 32.0, 4.0, 26.0, 12.0), Qt::AlignRight | Qt::AlignVCenter,
                       m_secondaryLegend.left(6));
    }
    return;
  }

  // 2. Disabled / NoOp
  if (m_presentation.isNoop) {
    QFont fontDot = font();
    fontDot.setPointSize(10);
    painter.setFont(fontDot);
    painter.setPen(primaryColor);
    painter.drawText(rect, Qt::AlignCenter, QStringLiteral("·"));
    return;
  }

  // 3. Native Passthrough
  if (m_presentation.isPassthrough) {
    QFont fontMain = font();
    fontMain.setPointSize(11);
    fontMain.setBold(true);
    painter.setFont(fontMain);
    painter.setPen(primaryColor);
    painter.drawText(rect, Qt::AlignCenter, m_primaryLegend);

    if (!m_secondaryLegend.isEmpty()) {
      QFont fontSub = font();
      fontSub.setPointSize(7);
      fontSub.setBold(false);
      painter.setFont(fontSub);
      painter.setPen(subColor);
      painter.drawText(QRectF(width() - 36.0, 4.0, 30.0, 12.0), Qt::AlignRight | Qt::AlignVCenter,
                       m_secondaryLegend.left(8));
    }
    return;
  }

  // 4. Remapped Action Key
  QFont fontCorner = font();
  fontCorner.setPointSize(7);
  fontCorner.setBold(false);
  painter.setFont(fontCorner);
  painter.setPen(CommonUi::themeColor(CommonUi::ColorRole::SecondaryText));
  painter.drawText(QRectF(5.0, 4.0, usableW / 2.0, 12.0), Qt::AlignLeft | Qt::AlignVCenter,
                   m_primaryLegend.left(8));

  if (!m_secondaryLegend.isEmpty()) {
    painter.drawText(QRectF(width() - 36.0, 4.0, 30.0, 12.0), Qt::AlignRight | Qt::AlignVCenter,
                     m_secondaryLegend.left(6));
  }

  const QString label = m_presentation.friendlyLabel;
  int fontSize = 9;
  if (m_widthRatio >= 1.75) {
    fontSize = (label.length() > 13) ? 9 : 10;
  } else {
    fontSize = (label.length() > 9) ? 8 : ((label.length() > 7) ? 8 : 9);
  }

  QFont fontAction = font();
  fontAction.setPointSize(fontSize);
  fontAction.setBold(true);
  painter.setFont(fontAction);
  painter.setPen(actionColor);

  const QRectF actionRect(4.0, 15.0, width() - 8.0, height() - 20.0);
  painter.drawText(actionRect, Qt::AlignCenter | Qt::TextWordWrap, label);
}
