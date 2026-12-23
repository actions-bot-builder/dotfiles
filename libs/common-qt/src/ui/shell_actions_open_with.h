#pragma once

#include <QString>

class QWidget;

namespace CommonUi::ShellActions {

/// Shows every installed desktop application that declares `path`'s MIME type
/// and launches the chosen one. False when no application matched, so the
/// caller can fall back to the desktop default association.
///
/// Declared here rather than in shell_actions.h: it only backs
/// ShellActions::openWithDialog() and is not part of the public contract.
bool showOpenWithMenu(const QString &path, QWidget *parent);

}
