#pragma once

#include <QColor>
#include <QList>
#include <QString>

class QWidget;

namespace CommonUi {

/// The colour dialog every app uses: Qt's full HSV picker with RGB/HSV fields
/// and an optional alpha channel. Picked colours are remembered in
/// $XDG_CACHE_HOME/common-qt and offered as custom colours to every app.
namespace ColorPicker {

struct Options {
  QString title;
  /// Show the alpha channel controls (transparency).
  bool showAlpha = false;
};

/// Modal. Invalid colour when the user cancels.
QColor pick(const QColor &initial, QWidget *parent, const Options &options = {});

/// Remembered custom colours, most recent first.
QList<QColor> customColors();
void rememberCustomColor(const QColor &color);

/// $XDG_CACHE_HOME/common-qt/custom-colors.json, shared by all apps.
QString storePath();

}
}