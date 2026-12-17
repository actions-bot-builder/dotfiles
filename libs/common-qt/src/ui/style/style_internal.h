#pragma once

#include <QString>

class QApplication;

namespace CommonUi {

/// The token source a themed snippet was expanded from, or nullptr when the
/// sheet was not produced by themedQss(). Used by applyTheme() to re-expand a
/// widget's own stylesheet after the palette changed.
const QString *themedStylesheetSource(const QString &expanded);

/// Overrides the theme file the store reads (empty restores the XDG path).
void setThemeConfigFile(const QString &path);
QString themeConfigFile();

}
