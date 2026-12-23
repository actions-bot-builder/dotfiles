#include "common-qt/code_view_dialog.h"
#include "common-qt/code_text_edit.h"

#include <common-qt/widgets.h>

#ifdef COMMON_QT_HAS_SYNTAX_HIGHLIGHTING
#include "common-qt/syntax_highlighter.h"
#endif

namespace CommonUi {

CodeViewDialog::CodeViewDialog(const QString &text, const QString &language, const QString &title,
                               QWidget *parent)
    : QDialog(parent) {
  setObjectName(QStringLiteral("codeViewDialog"));
  setWindowTitle(title);
  resize(780, 560);
  setAttribute(Qt::WA_DeleteOnClose);

  auto *layout = new QVBoxLayout(this);
  auto *view = new CodeTextEdit(this);
  view->setObjectName(QStringLiteral("codeViewText"));
  view->setReadOnly(true);
  view->setLineWrapMode(QPlainTextEdit::NoWrap);
  view->setPlainText(text);
  layout->addWidget(view, 1);

#ifdef COMMON_QT_HAS_SYNTAX_HIGHLIGHTING
  auto *highlighter = new SyntaxHighlighter(view->document());
  if (language.isEmpty()) {
    highlighter->setText(text);
  } else {
    highlighter->setDefinitionName(language);
  }
#else
  Q_UNUSED(language);
#endif

  auto *buttons = new QHBoxLayout();
  auto *copy = new QPushButton(QStringLiteral("Copy"), this);
  auto *close = new QPushButton(QStringLiteral("Close"), this);
  copy->setObjectName(QStringLiteral("codeViewCopy"));
  close->setObjectName(QStringLiteral("codeViewClose"));
  connect(copy, &QPushButton::clicked, this,
          [view]() { QGuiApplication::clipboard()->setText(view->toPlainText()); });
  connect(close, &QPushButton::clicked, this, &QDialog::close);
  buttons->addStretch(1);
  buttons->addWidget(copy);
  buttons->addWidget(close);
  layout->addLayout(buttons);
}

void CodeViewDialog::showJson(const QJsonObject &json, const QString &title, QWidget *parent) {
  showText(QString::fromUtf8(QJsonDocument(json).toJson(QJsonDocument::Indented)),
           QStringLiteral("JSON"), title, parent);
}

void CodeViewDialog::showText(const QString &text, const QString &language, const QString &title,
                              QWidget *parent) {
  auto *dialog = new CodeViewDialog(text, language, title, parent);
  dialog->show();
  dialog->raise();
  dialog->activateWindow();
}

}