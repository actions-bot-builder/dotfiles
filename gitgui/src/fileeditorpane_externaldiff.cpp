#include "fileeditorpane.h"

#include "fileeditorpane_internal.h"

#include "gitquery.h"
#include "gitsnapshot.h"
#include "recovery_drafts.h"
#include <common-qt/ui.h>
#include <common-qt/code.h>
#include <common-qt/file_backup.h>
#include <common-qt/widgets.h>
#include <QTime>
#include <QVector>
#include <sys/stat.h>
#include <unistd.h>

using namespace gitgui_editor;

// External changes: the side-by-side diff shown over the editor.

bool FileEditorPane::isExternalDiffVisible() const {
  return m_diffPopup && !m_diffPopup->isHidden();
}

QString FileEditorPane::externalDiffText() const {
  return m_diffView ? m_diffView->toPlainText() : QString();
}

void FileEditorPane::showExternalDiff(const QByteArray &bytes, bool reveal) {
  if (!m_diffPopup) {
    return;
  }
  if (bytes != m_externalBytes || reveal) {
    m_externalDiffDismissed = false;
  }
  m_externalBytes = bytes;
  refreshExternalDiff();
  if (m_externalDiffDismissed) {
    return;
  }
  placeExternalDiff();
  m_diffPopup->show();
  m_diffPopup->raise();
}

void FileEditorPane::refreshExternalDiff() {
  if (!m_diffView || m_externalBytes.isEmpty()) {
    return;
  }
  m_diffView->setPlainText(formatExternalDiff(m_externalBytes, editorText()));
}

void FileEditorPane::hideExternalDiff() {
  if (m_diffPopup) {
    m_diffPopup->hide();
  }
  m_externalDiffDismissed = false;
}

void FileEditorPane::dismissExternalDiff() {
  m_externalDiffDismissed = true;
  if (m_diffPopup) {
    m_diffPopup->hide();
  }
  if (m_editor) {
    m_editor->setFocus();
  }
}

void FileEditorPane::placeExternalDiff() {
  if (!m_diffPopup || !m_editor) {
    return;
  }
  const QRect area = m_editor->geometry().adjusted(10, 10, -10, -10);
  if (area.width() <= 0 || area.height() <= 0) {
    return;
  }
  const int width = qMin(area.width(), 720);
  const int height = qMin(area.height(), 380);
  m_diffPopup->setGeometry(area.right() - width + 1, area.top(), width, height);
}
