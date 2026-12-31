#include "common-qt/path_list_editor.h"

#include "common-qt/compact_line_edit.h"

#include "common-qt/design_tokens.h"
#include "common-qt/icons.h"

#include <QPainterPath>
#include "common-qt/panel.h"
#include "common-qt/path_completer.h"
#include "common-qt/path_utils.h"
#include "common-qt/theme.h"

#include <common-qt/widgets.h>

#include <common-qt/splitter.h>

#include <QAction>
#include <QIcon>
#include <QPainter>
#include <QPixmap>

#include <cmath>

namespace CommonUi {

namespace {

constexpr int kMaxUndoStates = 100;

// The rows list: margin inside the scroll area, gap between rows, and how many
// rows the field reserves before anyone drags its splitter.
constexpr int kReservedRows = 2;

int rowsMargin() {
  return scalePx(DesignTokens::Spacing::Space4);
}

int rowsSpacing() {
  return scalePx(DesignTokens::Spacing::Space2);
}

/// Floor for the list area: two rows, enough to see what is in the field. Taller
/// lists grow by dragging the splitter above the add row - reserving their full
/// height would make a short list hold a tall pane next to the other fields.
int rowsViewMinimumHeight() {
  return kReservedRows * smallControlHeight() + (kReservedRows - 1) * rowsSpacing() +
         2 * rowsMargin();
}

bool isExistingDirectory(const QString &path) {
  const QString expanded = PathUtils::expandHome(path.trimmed());
  return !expanded.isEmpty() && QFileInfo(expanded).isDir();
}

/// The row's delete affordance: a red X inside a filled red circle, with the X
/// color chosen by accessibility computation against the red background.
QIcon trailingRemoveIcon() {
  const int slot = smallControlHeight();
  // The circle occupies 14 of the 16 artwork units. Shrink its visible
  // diameter by four pixels while keeping the action's full click target.
  const qreal glyph = std::round(slot * 0.75) - scalePx(4) * 16.0 / 14.0;
  constexpr qreal kDpr = 2.0;
  QPixmap chip(int(slot * kDpr), int(slot * kDpr));
  chip.setDevicePixelRatio(kDpr);
  chip.fill(Qt::transparent);

  QPainter painter(&chip);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.translate((slot - glyph) / 2.0, (slot - glyph) / 2.0);
  painter.scale(glyph / 16.0, glyph / 16.0);

  const QColor circleColor = themeColor(ColorRole::Error);
  painter.setPen(Qt::NoPen);
  painter.setBrush(circleColor);
  painter.drawEllipse(QRectF(1.0, 1.0, 14.0, 14.0));

  const QColor xColor = contrastTextColor(circleColor);
  QPen xPen(xColor, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
  painter.setPen(xPen);
  painter.drawLine(QPointF(5.0, 5.0), QPointF(11.0, 11.0));
  painter.drawLine(QPointF(11.0, 5.0), QPointF(5.0, 11.0));
  painter.end();
  return QIcon(chip);
}

}
PathListEditor::PathListEditor(QWidget *parent) : QWidget(parent) {
  initUi(QString(), QString());
}

PathListEditor::PathListEditor(const QString &title, const QString &hint, QWidget *parent)
    : QWidget(parent) {
  initUi(title, hint);
}

void PathListEditor::initUi(const QString &title, const QString &hint) {
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(scalePx(DesignTokens::Spacing::Space4));

  // Both labels are shared theme variants, so their colour, size and help
  // indentation stay in one place for every settings dialog.
  m_titleLabel = new QLabel(this);
  setStyleVariant(m_titleLabel, StyleVariant::Section);
  layout->addWidget(m_titleLabel);

  m_hintLabel = new QLabel(this);
  setStyleVariant(m_hintLabel, StyleVariant::Hint);
  m_hintLabel->setWordWrap(true);
  layout->addWidget(m_hintLabel);

  m_listContainer = new QWidget(this);
  auto *listContainerLayout = new QVBoxLayout(m_listContainer);
  listContainerLayout->setContentsMargins(0, 0, 0, 0);
  listContainerLayout->setSpacing(0);

  m_rowsPanel = new Panel(m_listContainer);
  m_rowsPanel->setObjectName(QStringLiteral("pathListRowsPanel"));
  m_scroll = new QScrollArea(m_rowsPanel);
  m_scroll->setWidgetResizable(true);
  m_scroll->setMinimumHeight(rowsViewMinimumHeight());
  makeFlat(m_scroll);

  m_rowsContainer = new QWidget(m_scroll);
  m_rowsContainer->setObjectName(QStringLiteral("pathListRows"));
  m_rowsLayout = new QVBoxLayout(m_rowsContainer);
  m_rowsLayout->setContentsMargins(rowsMargin(), rowsMargin(), rowsMargin(), rowsMargin());
  m_rowsLayout->setSpacing(rowsSpacing());
  m_rowsLayout->addStretch(1);
  m_scroll->setWidget(m_rowsContainer);
  makeFlat(m_rowsContainer);
  m_rowsPanel->contentLayout()->addWidget(m_scroll);
  listContainerLayout->addWidget(m_rowsPanel);

  m_listPanel = new Panel(m_listContainer);
  m_listPanel->setObjectName(QStringLiteral("pathListItemsPanel"));
  m_list = new QListWidget(m_listPanel);
  m_list->setMinimumHeight(rowsViewMinimumHeight());
  makeFlat(m_list);
  m_listPanel->contentLayout()->addWidget(m_list);
  listContainerLayout->addWidget(m_listPanel);

  // Splitter between the list area and the add row. The list area gets
  // the stretch so it expands by default; the add row stays compact. It is a
  // thin invisible handle: the tab's field splitter above already paints a grip
  // for this pane, and a dotted handle a few pixels under it looked like a
  // stray divider between the rows and the add field.
  m_splitter = new GripSplitter(Qt::Vertical, this);
  m_splitter->setHandleWidth(scalePx(DesignTokens::Card::SplitterHandleWidthCompact));
  m_splitter->setGripVisible(false);
  m_splitter->setChildrenCollapsible(false);
  m_splitter->addWidget(m_listContainer);
  m_splitter->setStretchFactor(0, 1);

  auto *addRow = new QWidget(this);
  auto *addLayout = new QHBoxLayout(addRow);
  // The splitter handle already separates the field from the rows above it; a
  // second margin here left a band of dead space under the list.
  addLayout->setContentsMargins(0, 1, 0, 0);
  addLayout->setSpacing(scalePx(DesignTokens::Spacing::Space4));

  // Dense field: it lines up with the compact Browse and Add buttons beside
  // it. Those buttons follow the themed control height and UI scale instead of
  // keeping a hardcoded pixel size that drifts away from the input.
  m_input = new CompactLineEdit(addRow);
  m_input->setPlaceholderText(QStringLiteral("Enter folder path (e.g. ~/Videos)…"));
  auto *completer = new PathCompleter(this);
  completer->attachTo(m_input);
  connect(m_input, &QLineEdit::returnPressed, this, &PathListEditor::onAddClicked);

  const int actionSize = smallControlHeight();
  const QSize actionIconSize(scalePx(14), scalePx(14));

  auto *browseBtn = new QPushButton(addRow);
  setCompact(browseBtn);
  browseBtn->setIcon(Icons::openFolder());
  browseBtn->setIconSize(actionIconSize);
  browseBtn->setFixedSize(actionSize, actionSize);
  browseBtn->setToolTip(QStringLiteral("Browse filesystem for folder…"));
  browseBtn->setCursor(Qt::PointingHandCursor);
  connect(browseBtn, &QPushButton::clicked, this, &PathListEditor::onBrowseClicked);

  auto *addBtn = new QPushButton(addRow);
  setCompact(addBtn);
  addBtn->setIcon(Icons::plus());
  addBtn->setIconSize(actionIconSize);
  addBtn->setFixedSize(actionSize, actionSize);
  addBtn->setToolTip(QStringLiteral("Add folder to the list"));
  addBtn->setCursor(Qt::PointingHandCursor);
  connect(addBtn, &QPushButton::clicked, this, &PathListEditor::onAddClicked);

  m_removeBtn = new QPushButton(QStringLiteral("- Remove"), addRow);
  setCompact(m_removeBtn);
  m_removeBtn->setFixedHeight(actionSize);
  m_removeBtn->setToolTip(QStringLiteral("Remove the selected folder"));
  m_removeBtn->setCursor(Qt::PointingHandCursor);
  connect(m_removeBtn, &QPushButton::clicked, this, &PathListEditor::removeCurrentItem);

  addLayout->addWidget(m_input, 1);
  addLayout->addWidget(browseBtn);
  addLayout->addWidget(addBtn);
  addLayout->addWidget(m_removeBtn);
  m_splitter->addWidget(addRow);
  m_splitter->setStretchFactor(1, 0);
  if (QWidget *handle = m_splitter->handle(1)) {
    handle->installEventFilter(this);
  }

  layout->addWidget(m_splitter, 1);

  // Every consumer of this widget gets history without wiring anything up.
  const auto addHistoryShortcut = [this](const QKeySequence &sequence,
                                         void (PathListEditor::*slot)()) {
    auto *shortcut = new QShortcut(sequence, this);
    shortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(shortcut, &QShortcut::activated, this, slot);
  };
  addHistoryShortcut(QKeySequence::Undo, &PathListEditor::undo);
  addHistoryShortcut(QKeySequence::Redo, &PathListEditor::redo);
  addHistoryShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+Z")), &PathListEditor::redo);

  setTitle(title);
  setHint(hint);
  rebuildView();
  resetHistory();
}

void PathListEditor::setTitle(const QString &title) {
  m_titleLabel->setText(title);
  m_titleLabel->setVisible(!title.isEmpty());
}

void PathListEditor::setHint(const QString &hint) {
  m_hintLabel->setText(hint);
  m_hintLabel->setVisible(!hint.isEmpty());
}

void PathListEditor::setPlaceholderText(const QString &placeholder) {
  m_input->setPlaceholderText(placeholder);
}

void PathListEditor::setBrowseDialogTitle(const QString &title) {
  m_browseDialogTitle = title;
}

void PathListEditor::setDisplayMode(DisplayMode mode) {
  if (m_mode == mode) {
    return;
  }
  const QStringList current = paths();
  m_mode = mode;
  rebuildView();
  setPaths(current);
}

void PathListEditor::setViewHeight(int height) {
  for (QWidget *view : {static_cast<QWidget *>(m_scroll), static_cast<QWidget *>(m_list)}) {
    if (height > 0) {
      view->setFixedHeight(height);
    } else {
      view->setMinimumHeight(rowsViewMinimumHeight());
      view->setMaximumHeight(QWIDGETSIZE_MAX);
    }
  }

  // Fixed viewport height needs Fixed vertical policy so parent layouts do not stretch slack below
  // the add row.
  QSizePolicy policy = sizePolicy();
  policy.setVerticalPolicy(height > 0 ? QSizePolicy::Fixed : QSizePolicy::Expanding);
  setSizePolicy(policy);
  updateGeometry();
}

void PathListEditor::setResizeWindowWithView(bool enabled) {
  m_resizeWindowWithView = enabled;
}

void PathListEditor::rebuildView() {
  for (const Row &row : m_rows) {
    delete row.widget;
  }
  m_rows.clear();
  m_list->clear();

  const bool rowsMode = m_mode == DisplayMode::Rows;
  m_rowsPanel->setVisible(rowsMode);
  m_listPanel->setVisible(!rowsMode);
  m_removeBtn->setVisible(!rowsMode);
}

QStringList PathListEditor::paths() const {
  QStringList result;
  if (m_mode == DisplayMode::Rows) {
    for (const Row &row : m_rows) {
      const QString path = row.edit->text().trimmed();
      if (!path.isEmpty()) {
        result.append(path);
      }
    }
  } else {
    for (int i = 0; i < m_list->count(); ++i) {
      result.append(m_list->item(i)->text());
    }
  }
  return result;
}

void PathListEditor::setPaths(const QStringList &paths) {
  if (!m_restoring) {
    ++m_historyApplySequence;
  }
  rebuildView();
  for (const QString &path : paths) {
    const QString trimmed = path.trimmed();
    if (trimmed.isEmpty()) {
      continue;
    }
    if (m_mode == DisplayMode::Rows) {
      appendRow(trimmed);
    } else {
      appendItem(trimmed);
    }
  }
  if (!m_restoring) {
    resetHistory();
  }
}

void PathListEditor::addPath(const QString &path) {
  const QString trimmed = path.trimmed();
  if (trimmed.isEmpty() || paths().contains(trimmed)) {
    return;
  }
  if (m_mode == DisplayMode::Rows) {
    appendRow(trimmed);
  } else {
    appendItem(trimmed);
  }
  recordHistory();
  emit pathsChanged(paths());
}

void PathListEditor::appendRow(const QString &path) {
  Row row;
  row.widget = new QWidget(m_rowsContainer);
  auto *rowLayout = new QHBoxLayout(row.widget);
  rowLayout->setContentsMargins(0, 0, 0, 0);
  rowLayout->setSpacing(scalePx(DesignTokens::Spacing::Space4));

  // Dense field: the 24px row height, tight padding, and the pointing hand over
  // the bin action it is about to get.
  row.edit = new CompactLineEdit(path, row.widget);
  row.edit->installEventFilter(this);
  connect(row.edit, &QLineEdit::textChanged, this, [this, edit = row.edit]() {
    updateRowValidation(edit);
    recordHistory();
    emit pathsChanged(paths());
  });

  QAction *remove = row.edit->addAction(trailingRemoveIcon(), QLineEdit::TrailingPosition);
  remove->setObjectName(QStringLiteral("pathListRemoveAction"));
  remove->setToolTip(QStringLiteral("Remove this folder"));
  connect(remove, &QAction::triggered, this,
          [this, edit = row.edit]() { removeRowFor(edit); });

  rowLayout->addWidget(row.edit, 1);

  m_rows.append(row);
  m_rowsLayout->insertWidget(m_rowsLayout->count() - 1, row.widget);
  updateRowValidation(row.edit);
}

void PathListEditor::appendItem(const QString &path) {
  auto *item = new QListWidgetItem(path, m_list);
  updateItemValidation(item);
}

void PathListEditor::removeRowFor(QLineEdit *edit) {
  for (const Row &row : m_rows) {
    if (row.edit == edit) {
      removeRow(row);
      return;
    }
  }
}

void PathListEditor::removeRow(Row row) {
  m_rows.removeAll(row);
  m_rowsLayout->removeWidget(row.widget);
  row.widget->deleteLater();
  recordHistory();
  emit pathsChanged(paths());
}

void PathListEditor::removeCurrentItem() {
  const int current = m_list->currentRow();
  if (current < 0) {
    return;
  }
  delete m_list->takeItem(current);
  recordHistory();
  emit pathsChanged(paths());
}

void PathListEditor::updateRowValidation(QLineEdit *edit) {
  const QString path = PathUtils::expandHome(edit->text().trimmed());
  const bool valid = isExistingDirectory(path);
  setStyleVariant(edit, StyleVariant::Compact);
  setValidationError(edit, !valid);
  edit->setToolTip(valid ? QStringLiteral("Valid directory:\n%1").arg(path)
                         : QStringLiteral("Path does not exist on disk:\n%1").arg(path));
  if (QStyle *style = edit->style()) {
    style->unpolish(edit);
    style->polish(edit);
  }
  edit->update();
}

void PathListEditor::updateItemValidation(QListWidgetItem *item) {
  const QString path = PathUtils::expandHome(item->text());
  if (isExistingDirectory(path)) {
    item->setForeground(themeColor(ColorRole::PrimaryText));
    item->setToolTip(QStringLiteral("Valid directory:\n%1").arg(path));
  } else {
    item->setForeground(themeColor(ColorRole::ErrorText));
    item->setToolTip(QStringLiteral("Path does not exist on disk:\n%1").arg(path));
  }
}

void PathListEditor::onAddClicked() {
  const QString path = m_input->text().trimmed();
  if (path.isEmpty()) {
    return;
  }
  addPath(path);
  m_input->clear();
}

void PathListEditor::onBrowseClicked() {
  const QString start = PathUtils::expandHome(m_input->text().trimmed());
  const QString dir = QFileDialog::getExistingDirectory(this, m_browseDialogTitle,
                                                        start.isEmpty() ? QDir::homePath() : start);
  if (!dir.isEmpty()) {
    addPath(dir);
    m_input->clear();
  }
}

bool PathListEditor::eventFilter(QObject *watched, QEvent *event) {
  if (m_splitter && watched == m_splitter->handle(1)) {
    if (event->type() == QEvent::MouseButtonPress && m_resizeWindowWithView) {
      m_splitterDragging = true;
      auto *mouse = static_cast<QMouseEvent *>(event);
      m_dragStartGlobalY = mouse->globalPosition().toPoint().y();
      const QList<int> sizes = m_splitter->sizes();
      m_dragStartListHeight = sizes.value(0);
      m_dragStartAddRowHeight = sizes.value(1);
      m_dragStartEditorHeight = height();
      m_dragStartWindowHeight = window()->height();
      m_dragStartWindowMinimumHeight = window()->minimumHeight();
    } else if (event->type() == QEvent::MouseMove && m_resizeWindowWithView && m_splitterDragging) {
      auto *mouse = static_cast<QMouseEvent *>(event);
      const int delta = mouse->globalPosition().toPoint().y() - m_dragStartGlobalY;
      const int editorHeight = m_dragStartEditorHeight + delta;
      QWidget *host = window();
      if (host->isMaximized() || host->isFullScreen()) {
        return QWidget::eventFilter(watched, event);
      }
      setMinimumHeight(qMax(0, editorHeight));
      host->setMinimumHeight(qMax(0, m_dragStartWindowMinimumHeight + delta));
      host->resize(host->width(), m_dragStartWindowHeight + delta);
      m_splitter->setSizes(
          {qMax(0, m_dragStartListHeight + delta), qMax(0, m_dragStartAddRowHeight)});
      event->accept();
      return true;
    } else if (event->type() == QEvent::MouseButtonRelease) {
      if (m_resizeWindowWithView && m_splitterDragging) {
        // Give the window its pre-drag minimum back. The editor's own minimum
        // stays so the pane keeps the height it was dragged to, but pinning the
        // window at the grown height would make it impossible to resize
        // smaller afterwards.
        if (QWidget *host = window()) {
          host->setMinimumHeight(m_dragStartWindowMinimumHeight);
        }
      }
      m_splitterDragging = false;
    }
  }
  if (event->type() == QEvent::KeyPress) {
    auto *keyEvent = static_cast<QKeyEvent *>(event);
    if (keyEvent->matches(QKeySequence::Undo)) {
      undo();
      return true;
    }
    if (keyEvent->matches(QKeySequence::Redo) ||
        (keyEvent->key() == Qt::Key_Z &&
         keyEvent->modifiers() == (Qt::ControlModifier | Qt::ShiftModifier))) {
      redo();
      return true;
    }
  }
  return QWidget::eventFilter(watched, event);
}

bool PathListEditor::canUndo() const {
  return m_historyIndex > 0;
}

bool PathListEditor::canRedo() const {
  return m_historyIndex >= 0 && m_historyIndex + 1 < m_history.size();
}

void PathListEditor::resetHistory() {
  m_history = {paths()};
  m_historyIndex = 0;
}

void PathListEditor::recordHistory() {
  if (m_restoring) {
    return;
  }
  ++m_historyApplySequence;
  const QStringList current = paths();
  if (m_history.isEmpty()) {
    m_history = {current};
    m_historyIndex = 0;
    return;
  }
  if (m_history.at(m_historyIndex) == current) {
    return;
  }

  // A fresh change after undoing discards the abandoned redo branch.
  m_history.resize(m_historyIndex + 1);
  m_history.append(current);
  ++m_historyIndex;
  if (m_history.size() > kMaxUndoStates) {
    m_history.removeFirst();
    --m_historyIndex;
  }
}

void PathListEditor::undo() {
  if (!canUndo()) {
    return;
  }
  --m_historyIndex;
  applyHistoryState(m_history.at(m_historyIndex));
}

void PathListEditor::redo() {
  if (!canRedo()) {
    return;
  }
  ++m_historyIndex;
  applyHistoryState(m_history.at(m_historyIndex));
}

void PathListEditor::applyHistoryState(const QStringList &paths) {
  const quint64 sequence = ++m_historyApplySequence;
  m_restoring = true;
  const bool sameStructure =
      m_mode == DisplayMode::Rows ? paths.size() == m_rows.size() : paths.size() == m_list->count();
  if (sameStructure) {
    // Only text changed: keep the widgets (and the focused editor) alive.
    if (m_mode == DisplayMode::Rows) {
      for (int i = 0; i < paths.size(); ++i) {
        QLineEdit *edit = m_rows.at(i).edit;
        const QSignalBlocker blocker(edit);
        edit->setText(paths.at(i));
        updateRowValidation(edit);
      }
    } else {
      for (int i = 0; i < paths.size(); ++i) {
        QListWidgetItem *item = m_list->item(i);
        item->setText(paths.at(i));
        updateItemValidation(item);
      }
    }
    m_restoring = false;
    emit pathsChanged(paths);
    return;
  }

  m_restoring = false;
  QTimer::singleShot(0, this, [this, paths, sequence]() {
    if (sequence != m_historyApplySequence) {
      return;
    }
    m_restoring = true;
    setPaths(paths);
    m_restoring = false;
    emit pathsChanged(paths);
  });
}

}
