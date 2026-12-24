#include "bookmarks/view/bookmarkeditdialog.h"

#include <common-qt/dialog_helpers.h>
#include <common-qt/theme.h>

#include <common-qt/widgets.h>

#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QUrl>

BookmarkEditDialog::BookmarkEditDialog(QWidget *parent) : QDialog(parent) {
  auto *layout = CommonUi::initDialog(this, QStringLiteral("Add bookmark"), 540, 0);

  auto *note = new QLabel(
      QStringLiteral("Chrome creates the bookmark in Other bookmarks. Chrome Sync carries it to "
                     "your other devices; move it to a folder in Chrome afterwards if needed."),
      this);
  note->setWordWrap(true);
  CommonUi::setStyleVariant(note, CommonUi::StyleVariant::Muted);
  layout->addWidget(note);

  auto *form = new QFormLayout();
  form->setContentsMargins(0, 4, 0, 4);
  m_urlEdit = new QLineEdit(this);
  m_urlEdit->setObjectName(QStringLiteral("bookmarkEditUrl"));
  m_urlEdit->setPlaceholderText(QStringLiteral("https://example.com/page"));
  m_titleEdit = new QLineEdit(this);
  m_titleEdit->setObjectName(QStringLiteral("bookmarkEditTitle"));
  m_titleEdit->setPlaceholderText(QStringLiteral("Shown in Chrome; defaults to the URL"));
  form->addRow(QStringLiteral("URL"), m_urlEdit);
  form->addRow(QStringLiteral("Title"), m_titleEdit);
  layout->addLayout(form);
  layout->addStretch(1);

  auto *add = CommonUi::addDialogButtons(layout, this, QStringLiteral("Add bookmark"));
  add->setObjectName(QStringLiteral("bookmarkEditAdd"));
  connect(add, &QPushButton::clicked, this, &BookmarkEditDialog::accept);
  connect(m_urlEdit, &QLineEdit::returnPressed, this, &BookmarkEditDialog::accept);
  connect(m_titleEdit, &QLineEdit::returnPressed, this, &BookmarkEditDialog::accept);
  m_urlEdit->setFocus();
}

QString BookmarkEditDialog::url() const {
  return m_acceptedUrl.isEmpty() ? m_urlEdit->text().trimmed() : m_acceptedUrl;
}

QString BookmarkEditDialog::title() const {
  const QString title = m_titleEdit->text().trimmed();
  return title.isEmpty() ? url() : title;
}

void BookmarkEditDialog::accept() {
  const QString raw = m_urlEdit->text().trimmed();
  const QUrl parsed = QUrl::fromUserInput(raw);
  if (raw.isEmpty() || !parsed.isValid() || parsed.scheme().isEmpty()) {
    CommonUi::showWarning(this, QStringLiteral("Invalid bookmark"),
                          QStringLiteral("Enter an absolute URL, for example "
                                         "https://example.com/page."));
    m_urlEdit->setFocus();
    return;
  }
  m_acceptedUrl = parsed.toString();
  QDialog::accept();
}
