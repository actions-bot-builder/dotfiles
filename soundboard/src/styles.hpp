#pragma once

#include <common-qt/theme.h>

#include <QString>

/// Rules for the widgets the shared style does not paint: the mapping table,
/// the per-row volume slider and the status bar. Colours are `@role` tokens from
/// libs/common-qt, so the shared palette is still the only place a colour is
/// spelled out. Covering a widget here overrides the style for it, so a rule
/// leaves the graded look only where it is genuinely custom.
inline QString applicationExtraRules() {
  return CommonUi::themedQss(QStringLiteral(R"QSS(
QTableWidget {
    background-color: @surface;
    border: 1px solid @border;
    border-radius: @radius;
    color: @text;
    gridline-color: @border-subtle;
    alternate-background-color: @alternate-row;
    selection-background-color: @selection;
    selection-color: @text;
}
QTableWidget:focus { border-color: @accent; }
QSlider::groove:horizontal { height: 5px; background: @border; border-radius: 2px; }
QSlider::handle:horizontal {
    width: 14px; margin: -5px 0; background: @accent;
    border: 1px solid @surface; border-radius: 7px;
}
QStatusBar { border-top: 1px solid @border; }
)QSS"));
}
