#include <common-qt/column_persistence.h>

#include <common-qt/json_store.h>
#include <common-qt/theme.h>

#include <common-qt/widgets.h>
#include <QIcon>
#include <QMenu>
#include <QTableView>
#include <QVariant>

namespace CommonUi {

namespace {

constexpr const char *kStateFileName = "table_columns.json";
constexpr const char *kColumnCountKey = "columnCount";
constexpr const char *kHeaderStateKey = "header";
constexpr const char *kOrderKey = "order";
constexpr const char *kWidthsKey = "widths";
constexpr const char *kHiddenKey = "hidden";

}
ColumnPersistence::ColumnPersistence(QTableView *view, const QString &appName,
                                     const QString &tableKey, QObject *parent)
    : QObject(parent), m_view(view), m_appName(appName), m_tableKey(tableKey) {
  m_saveTimer.setSingleShot(true);
  m_saveTimer.setInterval(m_saveDelayMs);
  connect(&m_saveTimer, &QTimer::timeout, this, &ColumnPersistence::save);

  if (!m_view) {
    return;
  }

  QHeaderView *header = m_view->horizontalHeader();
  connect(header, &QHeaderView::sectionResized, this, [this](int column, int oldSize, int newSize) {
    if (m_restoring) {
      return;
    }
    if (newSize > 0) {
      m_knownWidths.insert(column, newSize);
    } else if (oldSize > 0) {
      m_knownWidths.insert(column, oldSize);
    }
    if (newSize == 0 || column != flexTargetColumn()) {
      updateFlexColumn();
      m_dirty = true;
      scheduleSave();
    }
  });
  connect(header, &QHeaderView::sectionMoved, this, [this](int, int, int) {
    if (!m_restoring) {
      m_dirty = true;
      scheduleSave();
    }
  });
  connect(header, &QHeaderView::sectionCountChanged, this, [this](int, int) {
    if (!m_restoring) {
      applyFixedWidths();
      updateFlexColumn();
      m_dirty = true;
      scheduleSave();
    }
  });
  m_view->viewport()->installEventFilter(this);
  // The view itself, for the Hide/Close flush in eventFilter().
  m_view->installEventFilter(this);
  // The view is a QObject parent of this helper, so its destructor deletes us.
  // By then QAbstractScrollArea's private data is gone and every member call on
  // m_view is undefined behaviour; cleared here (before children are deleted)
  // the destructor's flush is skipped instead of reading a dying widget.
  connect(m_view, &QObject::destroyed, this, [this] {
    m_saveTimer.stop();
    m_view = nullptr;
  });
  installHeaderMenu();
}

ColumnPersistence::~ColumnPersistence() {
  if (m_saveTimer.isActive()) {
    save();
  }
}

QString ColumnPersistence::statePath() const {
  return JsonStore::hostConfigPath(m_appName, QString::fromLatin1(kStateFileName));
}

void ColumnPersistence::setFlexColumn(int column) {
  m_flexColumn = column;
  updateFlexColumn();
}

void ColumnPersistence::setColumnLabel(int column, const QString &label) {
  m_columnLabels.insert(column, label);
}

void ColumnPersistence::setColumnLabels(const QHash<int, QString> &labels) {
  m_columnLabels = labels;
}

QString ColumnPersistence::columnLabel(int column) const {
  if (m_columnLabels.contains(column) && !m_columnLabels.value(column).isEmpty()) {
    return m_columnLabels.value(column);
  }
  if (m_view && m_view->model()) {
    QString label = m_view->model()->headerData(column, Qt::Horizontal, Qt::DisplayRole).toString();
    if (!label.isEmpty()) {
      return label;
    }
    label = m_view->model()->headerData(column, Qt::Horizontal, Qt::AccessibleTextRole).toString();
    if (!label.isEmpty()) {
      return label;
    }
    label = m_view->model()->headerData(column, Qt::Horizontal, Qt::ToolTipRole).toString();
    if (!label.isEmpty()) {
      return label;
    }
  }
  return tr("Column %1").arg(column + 1);
}

void ColumnPersistence::setDefaultWidths(const QHash<int, int> &widths) {
  m_defaultWidths = widths;
}

void ColumnPersistence::setFixedWidths(const QHash<int, int> &widths) {
  m_fixedWidths = widths;
  applyFixedWidths();
}

void ColumnPersistence::setMinimumFlexWidth(int width) {
  m_minimumFlexWidth = qMax(0, width);
  updateFlexColumn();
}

void ColumnPersistence::setHeaderMenuEnabled(bool enabled) {
  if (m_headerMenuEnabled == enabled) {
    return;
  }
  m_headerMenuEnabled = enabled;
  installHeaderMenu();
}

bool ColumnPersistence::isColumnVisible(int column) const {
  if (!m_view || column < 0 || column >= m_view->horizontalHeader()->count()) {
    return false;
  }
  return !m_view->isColumnHidden(column);
}

void ColumnPersistence::setColumnVisible(int column, bool visible) {
  if (!m_view || column < 0 || column >= m_view->horizontalHeader()->count()) {
    return;
  }
  if (isColumnVisible(column) == visible) {
    return;
  }
  if (!visible && visibleColumnCount() <= 1) {
    return;
  }
  if (!visible) {
    const int currentWidth = m_view->horizontalHeader()->sectionSize(column);
    if (currentWidth > 0) {
      m_knownWidths.insert(column, currentWidth);
    }
  }
  m_view->setColumnHidden(column, !visible);
  updateFlexColumn();
  m_dirty = true;
  scheduleSave();
  emit columnsChanged();
}

void ColumnPersistence::refreshFlexColumn() {
  updateFlexColumn();
}

void ColumnPersistence::setSaveDelayMs(int msec) {
  m_saveDelayMs = qMax(0, msec);
  m_saveTimer.setInterval(m_saveDelayMs);
}

bool ColumnPersistence::restoreFromDeterministicJson(const QJsonObject &stored, int columnCount) {
  if (!stored.contains(kWidthsKey) || !stored.contains(kOrderKey) || !stored.contains(kHiddenKey)) {
    return false;
  }
  const QJsonArray widthsArray = stored.value(kWidthsKey).toArray();
  const QJsonArray orderArray = stored.value(kOrderKey).toArray();
  const QJsonArray hiddenArray = stored.value(kHiddenKey).toArray();
  if (widthsArray.size() != columnCount || orderArray.size() != columnCount) {
    return false;
  }

  QVector<int> widths;
  widths.reserve(columnCount);
  for (const QJsonValue &val : widthsArray) {
    if (!val.isDouble()) {
      return false;
    }
    const int w = val.toInt(-1);
    if (w < 0) {
      return false;
    }
    widths.append(w);
  }

  QVector<int> order;
  order.reserve(columnCount);
  QVector<bool> seen(columnCount, false);
  for (const QJsonValue &val : orderArray) {
    if (!val.isDouble()) {
      return false;
    }
    const int col = val.toInt(-1);
    if (col < 0 || col >= columnCount || seen[col]) {
      return false;
    }
    seen[col] = true;
    order.append(col);
  }

  QSet<int> hiddenSet;
  for (const QJsonValue &val : hiddenArray) {
    if (!val.isDouble()) {
      return false;
    }
    const int col = val.toInt(-1);
    if (col < 0 || col >= columnCount) {
      return false;
    }
    hiddenSet.insert(col);
  }
  if (columnCount > 0 && hiddenSet.size() >= columnCount) {
    return false;
  }

  QHeaderView *header = m_view->horizontalHeader();
  for (int c = 0; c < columnCount; ++c) {
    m_view->setColumnHidden(c, false);
    if (widths.at(c) > 0) {
      header->resizeSection(c, widths.at(c));
      m_knownWidths.insert(c, widths.at(c));
    }
    if (hiddenSet.contains(c)) {
      m_view->setColumnHidden(c, true);
    }
  }
  for (int v = 0; v < columnCount; ++v) {
    const int logical = order.at(v);
    const int currentVisual = header->visualIndex(logical);
    if (currentVisual >= 0 && currentVisual != v) {
      header->moveSection(currentVisual, v);
    }
  }
  return true;
}

void ColumnPersistence::captureHiddenWidthsFromHeader() {
  if (!m_view) {
    return;
  }
  QHeaderView *header = m_view->horizontalHeader();
  const QSignalBlocker blocker(header);
  for (int c = 0; c < header->count(); ++c) {
    if (!header->isSectionHidden(c)) {
      const int w = header->sectionSize(c);
      if (w > 0) {
        m_knownWidths.insert(c, w);
      }
      continue;
    }
    header->setSectionHidden(c, false);
    const int w = header->sectionSize(c);
    header->setSectionHidden(c, true);
    if (w > 0) {
      m_knownWidths.insert(c, w);
    }
  }
}

ColumnPersistence::HeaderState ColumnPersistence::captureState() const {
  HeaderState state;
  if (!m_view) {
    return state;
  }
  QHeaderView *header = m_view->horizontalHeader();
  const int count = header->count();
  state.columnCount = count;
  state.order.reserve(count);
  state.widths.reserve(count);
  state.hidden.reserve(count);

  for (int v = 0; v < count; ++v) {
    state.order.append(header->logicalIndex(v));
  }
  for (int c = 0; c < count; ++c) {
    const bool isHidden = m_view->isColumnHidden(c);
    state.hidden.append(isHidden);
    if (!isHidden) {
      const int w = header->sectionSize(c);
      state.widths.append(w > 0 ? w : m_knownWidths.value(c, header->defaultSectionSize()));
    } else {
      state.widths.append(m_knownWidths.value(
          c, m_fixedWidths.value(c, m_defaultWidths.value(c, header->defaultSectionSize()))));
    }
  }
  return state;
}

bool ColumnPersistence::statesMatchIgnoringFlex(const HeaderState &lhs,
                                                const HeaderState &rhs) const {
  if (lhs.columnCount != rhs.columnCount || lhs.order != rhs.order || lhs.hidden != rhs.hidden) {
    return false;
  }
  const int flex = flexTargetColumn();
  for (int c = 0; c < lhs.columnCount; ++c) {
    if (c == flex) {
      continue;
    }
    if (lhs.widths.value(c) != rhs.widths.value(c)) {
      return false;
    }
  }
  return true;
}

void ColumnPersistence::restore() {
  if (!m_view || !m_view->model()) {
    return;
  }

  QHeaderView *header = m_view->horizontalHeader();
  const QJsonObject stored = JsonStore::read(statePath()).value(m_tableKey).toObject();
  const int columnCount = header->count();
  const bool countMatches = !stored.isEmpty() && stored.value(kColumnCountKey).toInt(-1) == columnCount;

  m_knownWidths.clear();
  m_restoring = true;
  bool usable = false;
  if (countMatches) {
    if (restoreFromDeterministicJson(stored, columnCount)) {
      usable = true;
    } else if (!stored.value(kHeaderStateKey).toString().isEmpty()) {
      usable = header->restoreState(
          QByteArray::fromBase64(stored.value(kHeaderStateKey).toString().toLatin1()));
      if (usable) {
        captureHiddenWidthsFromHeader();
      }
    }
  }
  if (!usable) {
    applyDefaults();
  }
  applyFixedWidths();
  m_restoring = false;
  m_restoredFromState = usable;
  m_dirty = false;
  if (usable) {
    m_savedState = captureState();
    m_hasSavedState = true;
  } else {
    m_savedState = HeaderState{};
    m_hasSavedState = false;
  }

  updateFlexColumn();
  emit columnsChanged();
}

void ColumnPersistence::save() {
  m_saveTimer.stop();
  if (!m_view || !m_view->model() || m_restoring) {
    return;
  }

  const HeaderState current = captureState();
  if (m_hasSavedState && statesMatchIgnoringFlex(current, m_savedState)) {
    m_dirty = false;
    return;
  }

  QJsonArray orderArray;
  for (int col : current.order) {
    orderArray.append(col);
  }
  QJsonArray widthsArray;
  for (int width : current.widths) {
    widthsArray.append(width);
  }
  QJsonArray hiddenArray;
  for (int c = 0; c < current.columnCount; ++c) {
    if (current.hidden.at(c)) {
      hiddenArray.append(c);
    }
  }

  QJsonObject entry;
  entry.insert(kColumnCountKey, current.columnCount);
  entry.insert(kOrderKey, orderArray);
  entry.insert(kWidthsKey, widthsArray);
  entry.insert(kHiddenKey, hiddenArray);

  const QString path = statePath();
  JsonStore::update(path, [this, &entry](QJsonObject &root) {
    root.insert(m_tableKey, entry);
  });

  m_savedState = current;
  m_hasSavedState = true;
  m_dirty = false;
}

void ColumnPersistence::clearState() {
  m_saveTimer.stop();
  m_savedState = HeaderState{};
  m_hasSavedState = false;
  m_dirty = false;
  const QString path = statePath();
  JsonStore::update(path, [this](QJsonObject &root) { root.remove(m_tableKey); });
}

void ColumnPersistence::applyDefaults() {
  if (!m_view) {
    return;
  }
  QHeaderView *header = m_view->horizontalHeader();
  for (auto it = m_defaultWidths.cbegin(); it != m_defaultWidths.cend(); ++it) {
    if (it.key() >= 0 && it.key() < header->count() && it.value() > 0) {
      header->resizeSection(it.key(), it.value());
      m_knownWidths.insert(it.key(), it.value());
    }
  }
}

void ColumnPersistence::applyFixedWidths() {
  if (!m_view || m_fixedWidths.isEmpty()) {
    return;
  }
  QHeaderView *header = m_view->horizontalHeader();
  const bool wasRestoring = m_restoring;
  m_restoring = true;
  for (auto it = m_fixedWidths.cbegin(); it != m_fixedWidths.cend(); ++it) {
    if (it.key() < 0 || it.key() >= header->count() || it.value() <= 0) {
      continue;
    }
    header->setSectionResizeMode(it.key(), QHeaderView::Fixed);
    header->resizeSection(it.key(), it.value());
    m_knownWidths.insert(it.key(), it.value());
  }
  m_restoring = wasRestoring;
}

void ColumnPersistence::installHeaderMenu() {
  if (!m_view) {
    return;
  }
  QHeaderView *header = m_view->horizontalHeader();
  if (m_headerMenuEnabled) {
    header->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(header, &QHeaderView::customContextMenuRequested, this,
            &ColumnPersistence::showHeaderMenu, Qt::UniqueConnection);
  } else {
    header->setContextMenuPolicy(Qt::DefaultContextMenu);
  }
}

void ColumnPersistence::showHeaderMenu(const QPoint &position) {
  if (!m_view || !m_view->model()) {
    return;
  }

  QHeaderView *header = m_view->horizontalHeader();
  QMenu menu(header);
  setCompact(&menu);
  setTextStyle(&menu, {ColorRole::PrimaryText, FontScale::Xs});
  menu.addSection(tr("Visible Columns"));

  const int visible = visibleColumnCount();
  for (int column = 0; column < header->count(); ++column) {
    const QString label = columnLabel(column);
    QAction *action = menu.addAction(label);
    const QVariant decoration = m_view->model()->headerData(
        column, Qt::Horizontal, Qt::DecorationRole);
    if (decoration.canConvert<QIcon>()) {
      action->setIcon(qvariant_cast<QIcon>(decoration));
    }
    action->setCheckable(true);
    action->setChecked(!m_view->isColumnHidden(column));
    // Hiding the only visible column would leave the table blank.
    action->setEnabled(!(action->isChecked() && visible <= 1));
    connect(action, &QAction::toggled, this,
            [this, column](bool checked) { setColumnVisible(column, checked); });
  }

  menu.addSeparator();
  QAction *reset = menu.addAction(tr("Reset Column Layout"));
  connect(reset, &QAction::triggered, this, [this]() {
    if (!m_view) {
      return;
    }
    clearState();
    m_knownWidths.clear();
    m_restoring = true;
    QHeaderView *header = m_view->horizontalHeader();
    for (int column = 0; column < header->count(); ++column) {
      m_view->setColumnHidden(column, false);
      header->moveSection(header->visualIndex(column), column);
    }

    applyDefaults();
    applyFixedWidths();
    m_restoring = false;
    updateFlexColumn();
    m_dirty = true;
    scheduleSave();
    emit columnsChanged();
  });

  menu.exec(header->mapToGlobal(position));
}

void ColumnPersistence::scheduleSave() {
  if (m_saveDelayMs <= 0) {
    save();
    return;
  }
  m_saveTimer.start();
}

int ColumnPersistence::visibleColumnCount() const {
  if (!m_view) {
    return 0;
  }
  int count = 0;
  for (int column = 0; column < m_view->horizontalHeader()->count(); ++column) {
    if (!m_view->isColumnHidden(column)) {
      ++count;
    }
  }
  return count;
}

int ColumnPersistence::flexTargetColumn() const {
  if (!m_view) {
    return -1;
  }
  const int count = m_view->horizontalHeader()->count();
  if (m_flexColumn >= 0 && m_flexColumn < count && !m_view->isColumnHidden(m_flexColumn)) {
    return m_flexColumn;
  }
  if (m_flexColumn != LastVisibleColumn) {
    return -1;
  }

  QHeaderView *header = m_view->horizontalHeader();
  for (int visual = count - 1; visual >= 0; --visual) {
    const int column = header->logicalIndex(visual);
    if (column >= 0 && !m_view->isColumnHidden(column)) {
      return column;
    }
  }
  return -1;
}

void ColumnPersistence::updateFlexColumn() {
  if (!m_view || m_restoring) {
    return;
  }
  const int flex = flexTargetColumn();
  if (flex < 0) {
    return;
  }

  QHeaderView *header = m_view->horizontalHeader();
  int usedWidth = 0;
  for (int column = 0; column < header->count(); ++column) {
    if (column == flex || m_view->isColumnHidden(column)) {
      continue;
    }
    usedWidth += header->sectionSize(column);
  }

  const int minimum = qMax(header->minimumSectionSize(), m_minimumFlexWidth);
  const int target = qMax(minimum, m_view->viewport()->width() - usedWidth);
  if (header->sectionSize(flex) == target) {
    return;
  }

  m_restoring = true;
  header->resizeSection(flex, target);
  m_restoring = false;
}

bool ColumnPersistence::eventFilter(QObject *watched, QEvent *event) {
  // A pending debounced save would otherwise be lost when the window closes.
  // Hide and Close are delivered while the view is still alive; QEvent::Destroy
  // is not, which is why the flush is not done from this helper's destructor in
  // that case.
  if (watched == m_view &&
      (event->type() == QEvent::Hide || event->type() == QEvent::Close) &&
      m_saveTimer.isActive()) {
    save();
  }

  // The event type comes first on purpose. A widget is handed events while it
  // is being destroyed, and calling viewport() on a QTableView whose dynamic
  // type is already QWidget is undefined behaviour; only a real resize of our
  // own viewport may read the view.
  if (event->type() == QEvent::Resize && m_view && watched == m_view->viewport()) {
    updateFlexColumn();
  }
  return QObject::eventFilter(watched, event);
}

}
