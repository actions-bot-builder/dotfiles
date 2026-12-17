#include "fileeditorpane.h"
#include <common-qt/ui.h>
#include <common-qt/code.h>

#include "fileeditorpane_internal.h"

#include "gitquery.h"
#include "gitsnapshot.h"
#include "recovery_drafts.h"
#include <common-qt/file_backup.h>
#include <common-qt/widgets.h>
#include <QTime>
#include <QVector>
#include <sys/stat.h>
#include <unistd.h>

using namespace gitgui_editor;

namespace {

constexpr int kExternalChangeDebounceMs = 200;
constexpr int kDirtyCheckDebounceMs = 250;
constexpr int kDirtyDotSize = 10;

} // namespace

FileEditorPane::FileEditorPane(QWidget *parent) : QWidget(parent) {
  setObjectName(QStringLiteral("fileEditorPane"));
  m_externalDebounce.setSingleShot(true);
  m_externalDebounce.setInterval(kExternalChangeDebounceMs);
  connect(&m_externalDebounce, &QTimer::timeout, this, &FileEditorPane::onExternalChange);
  m_dirtyCheck.setSingleShot(true);
  m_dirtyCheck.setInterval(kDirtyCheckDebounceMs);
  connect(&m_dirtyCheck, &QTimer::timeout, this, [this]() {
    // Only the buffer's own state. A disk version that arrived while the buffer
    // had edits stays in the diff overlay for the user to load explicitly:
    // reloading it here, just because an undo happened to reach the baseline,
    // would swap the text underneath the redo they were about to use and clear
    // both undo stacks.
    setDirty(isDirty());
  });

  connect(&m_watcher, &QFileSystemWatcher::fileChanged, this,
          [this]() { m_externalDebounce.start(); });
  connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this,
          [this]() { m_externalDebounce.start(); });

  setupUi();
}

void FileEditorPane::setupUi() {
  CommonUi::setStyleVariant(this, CommonUi::StyleVariant::Panel);

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(4, 4, 4, 4);
  layout->setSpacing(0);

  m_splitter = new CommonUi::GripSplitter(Qt::Horizontal, this);
  m_splitter->setObjectName(QStringLiteral("fileEditorSplitter"));
  m_splitter->setChildrenCollapsible(false);

  m_editorHost = new QWidget(m_splitter);
  m_editorHost->setObjectName(QStringLiteral("fileEditorHost"));
  auto *hostLayout = new QVBoxLayout(m_editorHost);
  hostLayout->setContentsMargins(0, 0, 0, 0);
  hostLayout->setSpacing(0);

  m_editor = new CommonUi::CodeTextEdit(m_editorHost);
  m_editor->setObjectName(QStringLiteral("fileEditorText"));
  m_editor->setReadOnly(false);
  m_editor->setLineWrapMode(QPlainTextEdit::NoWrap);
  m_editor->setWhitespaceVisible(true);
  CommonUi::applyCodeFont(m_editor);
  m_highlighter = new CommonUi::SyntaxHighlighter(m_editor->document());
  connect(m_editor, &QPlainTextEdit::textChanged, this, [this]() {
    if (m_loading) {
      return;
    }
    // Syntax highlighting formats the document through the same notification,
    // so textChanged also arrives with the text untouched. Compare with the
    // loaded baseline instead of assuming the buffer changed: the spurious
    // signal otherwise marked a clean file dirty and, because m_dirty was then
    // already set, the first real keystroke reported no unsaved state at all.
    const bool dirty = isDirty();
    if (dirty != m_dirty) {
      setDirty(dirty);
    }
    notifyUnsavedState();
    scheduleDirtyCheck();
    if (!m_externalBytes.isEmpty()) {
      refreshExternalDiff();
    }
  });
  hostLayout->addWidget(m_editor, 1);
  m_splitter->addWidget(m_editorHost);

  setupHistoryPanel();
  layout->addWidget(m_splitter, 1);
  m_splitter->setStretchFactor(0, 1);
  m_splitter->setStretchFactor(1, 0);

  m_dirtyDot = new QWidget(m_editorHost);
  m_dirtyDot->setObjectName(QStringLiteral("fileEditorDirtyDot"));
  m_dirtyDot->setFixedSize(kDirtyDotSize, kDirtyDotSize);
  m_dirtyDot->setAttribute(Qt::WA_TransparentForMouseEvents);
  CommonUi::setStyleVariant(m_dirtyDot, CommonUi::StyleVariant::Panel);
  CommonUi::setInstanceColors(m_dirtyDot, CommonUi::themeColor(CommonUi::ColorRole::Warning),
                              CommonUi::themeColor(CommonUi::ColorRole::Border));
  CommonUi::setInstanceRadius(m_dirtyDot, CommonUi::currentThemeConfig().cornerRadiusPx);
  m_dirtyDot->hide();

  m_diffPopup = new QWidget(m_editorHost);
  m_diffPopup->setObjectName(QStringLiteral("fileEditorExternalDiff"));
  m_diffPopup->setAttribute(Qt::WA_StyledBackground, true);
  CommonUi::setStyleVariant(m_diffPopup, CommonUi::StyleVariant::Panel);
  CommonUi::setInstanceColors(m_diffPopup,
                              CommonUi::themeColor(CommonUi::ColorRole::ElevatedSurface),
                              CommonUi::themeColor(CommonUi::ColorRole::Border));
  auto *popupLayout = new QVBoxLayout(m_diffPopup);
  popupLayout->setContentsMargins(8, 6, 8, 8);
  popupLayout->setSpacing(6);

  auto *headerRow = new QHBoxLayout();
  headerRow->setSpacing(6);
  m_diffHeader = new QLabel(QStringLiteral("File changed on disk"), m_diffPopup);
  m_diffHeader->setObjectName(QStringLiteral("fileEditorExternalDiffHeader"));
  CommonUi::setTextStyle(m_diffHeader, CommonUi::TextStyles::Section);
  headerRow->addWidget(m_diffHeader, 1);

  auto *closeButton = new QToolButton(m_diffPopup);
  closeButton->setObjectName(QStringLiteral("fileEditorExternalDiffClose"));
  closeButton->setText(QStringLiteral("\u2715"));
  closeButton->setToolTip(QStringLiteral("Keep editing (Esc)"));
  closeButton->setAutoRaise(true);
  closeButton->setCursor(Qt::PointingHandCursor);
  closeButton->setFocusPolicy(Qt::NoFocus);
  connect(closeButton, &QToolButton::clicked, this, &FileEditorPane::dismissExternalDiff);
  headerRow->addWidget(closeButton);
  popupLayout->addLayout(headerRow);

  m_diffView = new QPlainTextEdit(m_diffPopup);
  m_diffView->setObjectName(QStringLiteral("fileEditorExternalDiffText"));
  m_diffView->setReadOnly(true);
  m_diffView->setLineWrapMode(QPlainTextEdit::NoWrap);
  CommonUi::applyCodeFont(m_diffView);
  popupLayout->addWidget(m_diffView, 1);

  auto *buttonRow = new QHBoxLayout();
  buttonRow->setSpacing(6);
  buttonRow->addStretch(1);
  auto *loadButton = new QPushButton(QStringLiteral("Load disk version"), m_diffPopup);
  loadButton->setObjectName(QStringLiteral("fileEditorExternalDiskLoad"));
  loadButton->setCursor(Qt::PointingHandCursor);
  loadButton->setToolTip(QStringLiteral("Replace the buffer with the file on disk"));
  CommonUi::setStyleVariant(loadButton, CommonUi::StyleVariant::Muted);
  connect(loadButton, &QPushButton::clicked, this, &FileEditorPane::revert);
  buttonRow->addWidget(loadButton);

  m_overwriteButton = new QPushButton(QStringLiteral("Overwrite disk"), m_diffPopup);
  m_overwriteButton->setObjectName(QStringLiteral("fileEditorExternalDiskOverwrite"));
  m_overwriteButton->setCursor(Qt::PointingHandCursor);
  m_overwriteButton->setToolTip(QStringLiteral("Save the buffer over the external change"));
  CommonUi::setStyleVariant(m_overwriteButton, CommonUi::StyleVariant::Primary);
  connect(m_overwriteButton, &QPushButton::clicked, this, &FileEditorPane::saveOverDisk);
  buttonRow->addWidget(m_overwriteButton);
  popupLayout->addLayout(buttonRow);

  m_diffPopup->hide();

  // Only whole-pane actions live here. Undo/redo stay the text widget's own
  // (QPlainTextEdit handles Ctrl+Z / Ctrl+Shift+Z / Ctrl+Y while it has focus):
  // a pane-wide Ctrl+Z would edit the buffer invisibly while the read-only
  // history or diff view has focus, and a pane-wide Esc would take the press
  // away from MainWindow's escape handler, which owns dismissing overlays.
  auto *saveShortcut = new QShortcut(QKeySequence::Save, this);
  saveShortcut->setContext(Qt::WidgetWithChildrenShortcut);
  connect(saveShortcut, &QShortcut::activated, this, [this]() { save(); });
  auto *wrapShortcut = new QShortcut(QKeySequence(QStringLiteral("Alt+Z")), this);
  wrapShortcut->setContext(Qt::WidgetWithChildrenShortcut);
  connect(wrapShortcut, &QShortcut::activated, this, [this]() { toggleWrap(); });

  m_editor->setEnabled(false);
  m_overwriteButton->setEnabled(false);
}

void FileEditorPane::toggleWrap() {
  const bool wrapping = m_editor->lineWrapMode() != QPlainTextEdit::NoWrap;
  m_editor->setLineWrapMode(wrapping ? QPlainTextEdit::NoWrap : QPlainTextEdit::WidgetWidth);
  emit statusMessage(wrapping ? QStringLiteral("Line wrapping off.")
                              : QStringLiteral("Line wrapping on."));
}

QString FileEditorPane::editorText() const {
  if (!m_editor) {
    return {};
  }
  QString text = m_editor->document()->toRawText();
  // QTextDocument stores paragraph breaks as U+2029. Files use LF, so restore
  // those while retaining characters such as U+00A0 that toPlainText() changes.
  text.replace(QChar::ParagraphSeparator, QLatin1Char('\n'));
  return text;
}

bool FileEditorPane::isDirty() const {
  if (m_path.isEmpty() || m_loading || !m_editor) {
    return m_dirty;
  }
  // Typing and undo/redo are tracked by the document in O(1), which keeps a
  // keystroke in a file of up to 64 MiB from allocating a copy of the whole
  // buffer just to compare it. A close or file switch still gets the exact
  // answer, not the debounced flag.
  if (m_editor->document()->isModified()) {
    return true;
  }
  // setPlainText() (and clear()) reset that flag without the text returning to
  // the loaded baseline, so the clean case is decided by the text itself.
  return editorText() != m_savedText;
}

void FileEditorPane::offerRecoveryDraft(bool writable) {
  if (m_path.isEmpty()) {
    return;
  }
  const QString fileName = QFileInfo(m_path).fileName();
  RecoveryDrafts::Draft draft;
  if (!RecoveryDrafts::read(m_path, &draft)) {
    // No draft, or one that matches the file already: either way there is
    // nothing to recover, and the file should not prompt again.
    RecoveryDrafts::discard(m_path);
    return;
  }

  if (!writable) {
    // Restoring here would produce a buffer whose Ctrl+S is refused; keep the
    // draft on disk, where it can still be recovered once the file is writable.
    emit statusMessage(
        QStringLiteral("%1 is read-only, so its unsaved draft from %2 was not offered. Make the "
                       "file writable and reopen it to recover it.")
            .arg(fileName, draft.savedAt));
    return;
  }

  QString description =
      QStringLiteral("%1 had unsaved changes when the editor was terminated on %2. Restore them?")
          .arg(fileName, draft.savedAt);
  if (draft.diskChanged) {
    description += QStringLiteral(" The file changed on disk after that draft was written.");
  }
  const bool recover = CommonUi::confirmDestructiveAction(
      this, QStringLiteral("Unsaved changes were recovered"), description,
      QStringLiteral("Restore draft"),
      QStringLiteral("Declining keeps the file as it is on disk and drops the draft."));
  if (!recover) {
    RecoveryDrafts::discard(m_path);
    emit statusMessage(QStringLiteral("Dropped the recovery draft of %1.").arg(fileName));
    return;
  }

  // The text comes back as the buffer (so the next save writes it), while the
  // encoding and line endings stay those of the file that was just read.
  m_loading = true;
  m_editor->setPlainText(draft.text);
  m_editor->document()->setModified(true);
  m_loading = false;
  setDirty(true);
  recordHistory(QStringLiteral("Recovered draft"));
  emit statusMessage(QStringLiteral("Restored the unsaved %1 from %2; it is not saved yet.")
                         .arg(fileName, draft.savedAt));
}

void FileEditorPane::saveRecoveryDraft() {
  if (m_path.isEmpty()) {
    return;
  }
  if (m_historicalContent && !isDirty() && !m_deletedOnDisk) {
    RecoveryDrafts::discard(m_path);
    return;
  }
  // A deleted file counts even with a clean buffer: the pane is then the only
  // copy of the file's content, which is exactly what a draft is for. The file's
  // absence is checked directly because m_deletedOnDisk is only set once the
  // external change debounce fires.
  if (!isDirty() && !m_deletedOnDisk && QFileInfo::exists(m_path)) {
    // Nothing pending means whatever earlier draft this file had is obsolete.
    RecoveryDrafts::discard(m_path);
    return;
  }

  QString error;
  if (!RecoveryDrafts::write(m_path, editorText(), m_diskBytes, &error)) {
    emit statusMessage(QStringLiteral("Could not keep a recovery draft of %1: %2")
                           .arg(QFileInfo(m_path).fileName(), error));
  }
}

void FileEditorPane::discardUnsavedChanges() {
  if (!m_path.isEmpty()) {
    RecoveryDrafts::discard(m_path);
  }
  clear();
}

void FileEditorPane::clear(const QString &message) {
  const QStringList watched = m_watcher.files() + m_watcher.directories();
  if (!watched.isEmpty()) {
    m_watcher.removePaths(watched);
  }
  m_externalDebounce.stop();
  m_dirtyCheck.stop();
  m_path.clear();
  m_targetPath.clear();
  m_diskBytes.clear();
  m_externalBytes.clear();
  m_savedText.clear();
  m_codec = CommonUi::TextFileCodec();
  m_deletedOnDisk = false;
  m_historicalContent = false;
  m_history.clear();
  if (m_highlighter) {
    m_highlighter->setDefinition(KSyntaxHighlighting::Definition());
  }

  hideExternalDiff();
  m_loading = true;
  m_editor->clear();
  m_editor->document()->clearUndoRedoStacks();
  m_editor->document()->setModified(false);
  m_loading = false;
  setDirty(false);
  refreshHistoryUi();
  m_editor->setEnabled(false);
  m_overwriteButton->setEnabled(false);
  if (!message.isEmpty()) {
    emit statusMessage(message);
  }
}

void FileEditorPane::placeDirtyDot() {
  if (!m_dirtyDot || !m_editor) {
    return;
  }
  m_dirtyDot->move(m_editor->geometry().topLeft() + QPoint(7, 7));
  m_dirtyDot->raise();
}

void FileEditorPane::updateDirtyDot() {
  if (!m_dirtyDot) {
    return;
  }
  const bool dirty = (m_dirty || isDeletedOnDisk()) && !m_path.isEmpty();
  m_dirtyDot->setVisible(dirty);
  if (dirty) {
    placeDirtyDot();
  }
}

void FileEditorPane::resizeEvent(QResizeEvent *event) {
  QWidget::resizeEvent(event);
  placeExternalDiff();
  placeDirtyDot();
}

void FileEditorPane::setDirty(bool dirty) {
  if (m_dirty == dirty) {
    updateDirtyDot();
    notifyUnsavedState();
    return;
  }
  m_dirty = dirty;
  updateDirtyDot();
  emit dirtyChanged(dirty);
  notifyUnsavedState();
}

void FileEditorPane::notifyUnsavedState() {
  const bool unsaved = isDirty() || isDeletedOnDisk();
  if (unsaved == m_lastNotifiedUnsaved) {
    return;
  }
  m_lastNotifiedUnsaved = unsaved;
  emit unsavedStateChanged(unsaved);
}

void FileEditorPane::scheduleDirtyCheck() {
  m_dirtyCheck.start();
}
