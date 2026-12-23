#include <common-qt/score_badge.h>

#include <common-qt/design_tokens.h>
#include <common-qt/proxy_style.h>
#include <common-qt/theme.h>

#include <QApplication>
#include <QMetaMethod>
#include <QStyle>

#include <algorithm>

namespace CommonUi {

ScoreBadge::ScoreBadge(QWidget *parent) : QLabel(parent) {
  setAlignment(Qt::AlignCenter);
  setTextInteractionFlags(Qt::TextSelectableByMouse);
  setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
  setInstanceRadius(this, std::max(0, currentThemeConfig().cornerRadiusPx - 2));
  setTextStyle(this, {ColorRole::PrimaryText, FontScale::Xs, true});
  // The sheet's `padding: 1px @space-4`, as the label's own text inset: the
  // style paints the panel over the whole widget rect.
  setContentsMargins(scalePx(DesignTokens::Badge::ScorePaddingX),
                     scalePx(DesignTokens::Badge::ScorePaddingY),
                     scalePx(DesignTokens::Badge::ScorePaddingX),
                     scalePx(DesignTokens::Badge::ScorePaddingY));
  applyPalette();

  if (auto *style = proxyStyle(qApp)) {
    connect(style, &ProxyStyle::themeChanged, this, &ScoreBadge::applyPalette);
  } else if (qApp && qApp->style()) {
    // A style loaded from the standalone plugin has its own ProxyStyle class
    // copy, so it cannot be cast to this module's C++ type. Keep a guarded
    // QMetaMethod connection for that boundary; the in-process style uses the
    // compile-time checked connection above.
    const QMetaObject *styleMetaObject = qApp->style()->metaObject();
    const int themeSignal = styleMetaObject->indexOfSignal("themeChanged()");
    const int paletteSlot = ScoreBadge::staticMetaObject.indexOfSlot("applyPalette()");
    if (themeSignal >= 0 && paletteSlot >= 0) {
      connect(qApp->style(), styleMetaObject->method(themeSignal), this,
              ScoreBadge::staticMetaObject.method(paletteSlot));
    }
  }
}

void ScoreBadge::setScore(double scoreOutOfTen, const QString &text) {
  m_score = scoreOutOfTen;
  setText(text);
  applyPalette();
}

void ScoreBadge::applyPalette() {
  QColor fill = scoreColor(m_score);
  QColor ink = scoreInkColor(m_score);
  if (qApp && qApp->style()) {
    const bool gotStyleFill = QMetaObject::invokeMethod(
        qApp->style(), "scoreBadgeFill", Q_RETURN_ARG(QColor, fill), Q_ARG(double, m_score));
    const bool gotStyleInk = QMetaObject::invokeMethod(
        qApp->style(), "scoreBadgeInk", Q_RETURN_ARG(QColor, ink), Q_ARG(double, m_score));
    if (!gotStyleFill) {
      fill = scoreColor(m_score);
    }
    if (!gotStyleInk) {
      ink = scoreInkColor(m_score);
    }
  }
  setInstanceColors(this, fill, QColor(), ink);
}

} // namespace CommonUi
