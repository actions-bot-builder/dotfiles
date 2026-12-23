#pragma once

#include <QDialog>
#include <QJsonObject>
#include <QString>

namespace CommonUi {

/// Shows formatted, copyable text with syntax highlighting when available.
class CodeViewDialog : public QDialog {
  Q_OBJECT
public:
  static void showJson(const QJsonObject &json, const QString &title = QStringLiteral("Raw JSON"),
                       QWidget *parent = nullptr);
  static void showText(const QString &text, const QString &language, const QString &title,
                       QWidget *parent = nullptr);

private:
  CodeViewDialog(const QString &text, const QString &language, const QString &title,
                 QWidget *parent);
};

}