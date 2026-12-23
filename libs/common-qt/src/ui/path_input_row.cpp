#include "common-qt/path_input_row.h"

#include <common-qt/path_utils.h>

#include <common-qt/widgets.h>

namespace CommonUi {

PathInputRow::PathInputRow(QWidget *parent) : QWidget(parent) {
  auto *layout = new QHBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(6);

  m_edit = new QLineEdit(this);
  m_browseButton = new QPushButton(tr("Browse..."), this);
  m_browseButton->setCursor(Qt::PointingHandCursor);

  layout->addWidget(m_edit, 1);
  layout->addWidget(m_browseButton);

  connect(m_edit, &QLineEdit::textChanged, this, [this](const QString &text) {
    if (!m_settingPath) {
      emit pathChanged(text.trimmed());
    }
  });
  connect(m_browseButton, &QPushButton::clicked, this, &PathInputRow::browse);
}

PathInputRow::PathInputRow(const QString &browseDialogTitle, QWidget *parent)
    : PathInputRow(parent) {
  setBrowseDialogTitle(browseDialogTitle);
}

QString PathInputRow::path() const { return m_edit->text().trimmed(); }

void PathInputRow::setPath(const QString &path) {
  m_settingPath = true;
  m_edit->setText(path);
  m_settingPath = false;
}

void PathInputRow::setPlaceholderText(const QString &text) {
  m_edit->setPlaceholderText(text);
}

void PathInputRow::setBrowseDialogTitle(const QString &title) {
  m_browseDialogTitle = title.trimmed().isEmpty() ? QStringLiteral("Select Folder") : title;
}

void PathInputRow::setFileFilter(const QString &filter) { m_fileFilter = filter.trimmed(); }

void PathInputRow::setFallbackDirectory(const QString &path) { m_fallbackDirectory = path; }

void PathInputRow::browse() {
  QString current = PathUtils::expandHome(path());
  if (!current.isEmpty() && !QFileInfo(current).isDir()) {
    current = QFileInfo(current).absolutePath();
  }
  if (current.isEmpty() || !QFileInfo(current).isDir()) {
    current = m_fallbackDirectory;
  }
  if (current.isEmpty() || !QFileInfo(current).isDir()) {
    current = QDir::homePath();
  }

  const QString selected =
      m_fileFilter.isEmpty()
          ? QFileDialog::getExistingDirectory(this, m_browseDialogTitle, current)
          : QFileDialog::getOpenFileName(this, m_browseDialogTitle, current, m_fileFilter);
  if (!selected.isEmpty()) {
    setPath(selected);
    emit pathChanged(m_edit->text().trimmed());
  }
}

}