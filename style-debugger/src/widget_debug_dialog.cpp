#include "widget_debug_dialog.h"
#include <common-qt/ui.h>

#include "widget_properties_dialog.h"


#include <common-qt/widgets.h>
#include <common-qt/window_chrome.h>

namespace {

/// Draws the outline over an inspected widget. Transparent to the mouse and to
/// painting everywhere but the border, so the widget stays usable underneath.
class HighlightOverlay : public QWidget {
public:
  explicit HighlightOverlay(QWidget *target) : QWidget(target) {
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setAttribute(Qt::WA_NoSystemBackground);
    setAutoFillBackground(false);
  }

protected:
  void paintEvent(QPaintEvent *) override {
    QPainter painter(this);
    // A 1px line on whole pixels: antialiasing would smear it over two.
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(WidgetDebugDialog::highlightColor(), 1));
    // Adjusted so the right and bottom lines land on the widget's last pixel.
    painter.drawRect(rect().adjusted(0, 0, -1, -1));
  }
};

/// A row title that can be found by reading: the object name when the widget
/// has one, otherwise the class plus the text the widget shows, so an unnamed
/// label or button is still recognisable instead of all being "(unnamed)".
void setSubtreeHidden(QTreeWidgetItem *item, bool hidden) {
  item->setHidden(hidden);
  for (int i = 0; i < item->childCount(); ++i) {
    setSubtreeHidden(item->child(i), hidden);
  }
}

QString widgetLabel(const QWidget *widget) {
  const QString objectName = widget->objectName();
  if (!objectName.isEmpty()) {
    return objectName;
  }

  const QString className = QString::fromLatin1(widget->metaObject()->className());
  QString detail;
  if (const auto *label = qobject_cast<const QLabel *>(widget)) {
    detail = label->text();
  } else if (const auto *button = qobject_cast<const QAbstractButton *>(widget)) {
    detail = button->text();
  } else if (const auto *edit = qobject_cast<const QLineEdit *>(widget)) {
    detail = edit->placeholderText();
  }
  if (detail.isEmpty()) {
    detail = widget->windowTitle();
  }
  detail.remove(QLatin1Char('&'));
  detail = detail.simplified();
  if (detail.size() > 40) {
    detail = detail.left(39) + QStringLiteral("…");
  }
  return detail.isEmpty() ? className : QStringLiteral("%1 — %2").arg(className, detail);
}

/// Depth-first lookup of the row that holds `widget`, or nullptr. A widget can
/// be missing when it is one of this dialog's own controls or was destroyed
/// between the picker's click and the tree rebuild.
QTreeWidgetItem *itemForWidget(QTreeWidgetItem *root, QWidget *widget) {
  if (!root || !widget) {
    return nullptr;
  }
  if (root->data(0, Qt::UserRole).value<QWidget *>() == widget) {
    return root;
  }
  for (int i = 0; i < root->childCount(); ++i) {
    if (QTreeWidgetItem *found = itemForWidget(root->child(i), widget)) {
      return found;
    }
  }
  return nullptr;
}

} // namespace

QColor WidgetDebugDialog::highlightColor() {
  return CommonUi::themeColor(CommonUi::ColorRole::ErrorText);
}

QString WidgetDebugDialog::overlayObjectName() {
  return QStringLiteral("widgetDebugHighlight");
}

WidgetDebugDialog::WidgetDebugDialog(QWidget *parent) : QDialog(parent) {
  setObjectName(QStringLiteral("widgetDebugDialog"));
  setWindowTitle(QStringLiteral("Component debug tree"));
  resize(720, 620);
  setupUi();
  refresh();
}

WidgetDebugDialog::~WidgetDebugDialog() {
  setPicking(false);
  clearOverlay();
}

void WidgetDebugDialog::setupUi() {
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(8, 8, 8, 8);
  layout->setSpacing(6);

  m_hint = new QLabel(QStringLiteral("Pick a widget to outline it with the %1 debug border. "
                                     "Double-click a row for its live runtime values.")
                          .arg(highlightColor().name().toUpper()),
                      this);
  CommonUi::setStyleVariant(m_hint, CommonUi::StyleVariant::Hint);
  layout->addWidget(m_hint);

  m_filter = new QLineEdit(this);
  m_filter->setObjectName(QStringLiteral("widgetDebugFilter"));
  m_filter->setPlaceholderText(QStringLiteral("Filter by name, class or text…"));
  m_filter->setClearButtonEnabled(true);
  connect(m_filter, &QLineEdit::textChanged, this, &WidgetDebugDialog::applyFilter);
  layout->addWidget(m_filter);

  m_tree = new QTreeWidget(this);
  m_tree->setObjectName(QStringLiteral("widgetDebugTree"));
  m_tree->setColumnCount(3);
  m_tree->setHeaderLabels(
      {QStringLiteral("Widget"), QStringLiteral("Class"), QStringLiteral("Geometry")});
  m_tree->setAllColumnsShowFocus(true);
  m_tree->setUniformRowHeights(true);
  m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
  m_tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  m_tree->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);

  // The shared stylesheet draws trees at 10px to keep dense lists compact; this
  // diagnostic tree is read text, so it takes the next step up the type scale.
  CommonUi::setTextStyle(m_tree,
                         {CommonUi::ColorRole::PrimaryText, CommonUi::FontScale::Xs});

  connect(m_tree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *current) {
    highlight(current ? current->data(0, Qt::UserRole).value<QWidget *>() : nullptr);
  });
  connect(m_tree, &QTreeWidget::itemDoubleClicked, this,
          [this](QTreeWidgetItem *item, int) { showRuntimeValues(item); });
  layout->addWidget(m_tree, 1);

  auto *buttons = new QHBoxLayout();
  m_pickButton = new CommonUi::SmallButton(QStringLiteral("Pick component"), this);
  m_pickButton->setObjectName(QStringLiteral("widgetDebugPicker"));
  m_pickButton->setCheckable(true);
  m_pickButton->setToolTip(
      QStringLiteral("Click, then click any widget in the application to select it (Esc cancels)."));
  m_pickButton->setIcon(
      CommonUi::Icons::themeIcon({QStringLiteral("edit-find")}, QStyle::SP_FileDialogContentsView));
  connect(m_pickButton, &QPushButton::toggled, this, &WidgetDebugDialog::setPicking);
  buttons->addWidget(m_pickButton);
  buttons->addStretch(1);
  auto *refreshButton = new CommonUi::SmallButton(QStringLiteral("Refresh"), this);
  connect(refreshButton, &QPushButton::clicked, this, &WidgetDebugDialog::refresh);
  buttons->addWidget(refreshButton);
  auto *closeButton = new CommonUi::SmallButton(QStringLiteral("Close"), this);
  connect(closeButton, &QPushButton::clicked, this, &QDialog::close);
  buttons->addWidget(closeButton);
  layout->addLayout(buttons);
}

void WidgetDebugDialog::refresh() {
  clearOverlay();
  m_tree->clear();

  QHash<QWidget *, QTreeWidgetItem *> items;
  QList<QWidget *> listed;
  const QList<QWidget *> widgets = QApplication::allWidgets();
  for (QWidget *widget : widgets) {
    if (!widget || widget == this || isAncestorOf(widget)) {
      continue;
    }
    auto *item = new QTreeWidgetItem();
    item->setText(0, widgetLabel(widget));
    item->setText(1, QString::fromLatin1(widget->metaObject()->className()));
    const QRect geometry = widget->geometry();
    item->setText(2, QStringLiteral("%1x%2 at %3,%4")
                         .arg(geometry.width())
                         .arg(geometry.height())
                         .arg(geometry.x())
                         .arg(geometry.y()));
    item->setData(0, Qt::UserRole, QVariant::fromValue(widget));
    items.insert(widget, item);
    listed.append(widget);
  }

  // A second pass links the rows: allWidgets() is not in creation order, so a
  // child created before its parent would otherwise lose its place and show up
  // as a root, hiding where the component actually lives.
  for (QWidget *widget : listed) {
    QTreeWidgetItem *item = items.value(widget);
    // A widget whose parent was skipped (this dialog's own controls) becomes a
    // root rather than disappearing from the tree.
    if (QTreeWidgetItem *parentItem = items.value(widget->parentWidget())) {
      parentItem->addChild(item);
    } else {
      m_tree->addTopLevelItem(item);
    }
  }
  m_tree->expandToDepth(0);
  applyFilter(m_filter->text());
}

void WidgetDebugDialog::applyFilter(const QString &text) {
  const QString needle = text.trimmed();
  for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
    filterItem(m_tree->topLevelItem(i), needle);
  }
}

bool WidgetDebugDialog::filterItem(QTreeWidgetItem *item, const QString &needle) {
  bool childMatches = false;
  for (int i = 0; i < item->childCount(); ++i) {
    childMatches = filterItem(item->child(i), needle) || childMatches;
  }

  const bool selfMatches = needle.isEmpty() ||
                           item->text(0).contains(needle, Qt::CaseInsensitive) ||
                           item->text(1).contains(needle, Qt::CaseInsensitive);
  if (selfMatches) {
    // A matching container keeps its whole subtree: the rows inside it are part
    // of the component that was searched for.
    setSubtreeHidden(item, false);
    return true;
  }

  // Otherwise the row stays only when it leads to a match, so a hit deep in the
  // tree is still reachable.
  item->setHidden(!childMatches);
  if (childMatches) {
    item->setExpanded(true);
  }
  return childMatches;
}

void WidgetDebugDialog::highlight(QWidget *widget) {
  if (widget == m_highlighted) {
    return;
  }
  clearOverlay();
  if (!widget || widget == this || isAncestorOf(widget)) {
    return;
  }

  auto *overlay = new HighlightOverlay(widget);
  overlay->setObjectName(overlayObjectName());
  overlay->setGeometry(widget->rect());
  overlay->show();
  overlay->raise();

  m_highlighted = widget;
  m_overlay = overlay;
  widget->installEventFilter(this);
}

void WidgetDebugDialog::clearOverlay() {
  if (m_highlighted) {
    m_highlighted->removeEventFilter(this);
  }
  delete m_overlay.data();
  m_highlighted = nullptr;
  m_overlay = nullptr;
}

QTreeWidgetItem *WidgetDebugDialog::itemForWidget(QWidget *widget) const {
  for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
    if (QTreeWidgetItem *found = ::itemForWidget(m_tree->topLevelItem(i), widget)) {
      return found;
    }
  }
  return nullptr;
}

void WidgetDebugDialog::setPicking(bool picking) {
  if (picking == m_picking) {
    m_pickButton->setChecked(picking);
    return;
  }
  m_picking = picking;
  m_pickButton->setChecked(picking);
  if (m_picking) {
    QApplication::setOverrideCursor(Qt::CrossCursor);
    qApp->installEventFilter(this);
    m_hint->setText(QStringLiteral("Click a component to inspect it — Esc cancels."));
  } else {
    QApplication::restoreOverrideCursor();
    qApp->removeEventFilter(this);
    m_hint->setText(
        QStringLiteral("Pick a widget to outline it with the %1 debug border. "
                       "Double-click a row for its live runtime values.")
            .arg(highlightColor().name().toUpper()));
  }
}

void WidgetDebugDialog::pickWidget(QWidget *widget) {
  setPicking(false);
  if (!widget || widget == this || isAncestorOf(widget)) {
    return;
  }
  // The tree may not include a widget created after it was last built.
  refresh();
  if (QTreeWidgetItem *item = itemForWidget(widget)) {
    m_tree->scrollToItem(item);
    m_tree->setCurrentItem(item);
    item->setExpanded(true);
  } else {
    highlight(widget);
  }
  raise();
  activateWindow();
}

void WidgetDebugDialog::showRuntimeValues(QTreeWidgetItem *item) {
  QWidget *widget = item ? item->data(0, Qt::UserRole).value<QWidget *>() : nullptr;
  if (!widget) {
    return;
  }
  if (!m_properties) {
    m_properties = new WidgetPropertiesDialog(widget, this);
  } else {
    m_properties->setInspectedWidget(widget);
  }
  m_properties->showAt(QCursor::pos());
}

bool WidgetDebugDialog::eventFilter(QObject *watched, QEvent *event) {
  // While the picker is armed it sees every application event before the
  // widgets do, so the click that selects a component never activates it (a
  // picked button must not fire, a picked line edit must not take focus).
  if (m_picking) {
    switch (event->type()) {
    case QEvent::KeyPress: {
      auto *key = static_cast<QKeyEvent *>(event);
      if (key->key() == Qt::Key_Escape) {
        setPicking(false);
        return true;
      }
      break;
    }
    case QEvent::MouseButtonPress:
    case QEvent::MouseButtonRelease: {
      auto *mouse = static_cast<QMouseEvent *>(event);
      if (mouse->button() != Qt::LeftButton) {
        break;
      }
      QWidget *hit = QApplication::widgetAt(mouse->globalPosition().toPoint());
      if (!hit) {
        // Platforms without hit testing (and tests that deliver an event
        // straight to a widget) still know which object was clicked.
        hit = qobject_cast<QWidget *>(watched);
      }
      while (hit && hit->objectName() == overlayObjectName()) {
        hit = hit->parentWidget();
      }
      if (!hit || hit == this || isAncestorOf(hit)) {
        // The dialog's own controls stay usable while picking: clicking one
        // cancels the pick and lets the click act normally.
        if (hit && (hit == this || isAncestorOf(hit))) {
          setPicking(false);
          return false;
        }
        break;
      }
      if (event->type() == QEvent::MouseButtonRelease) {
        pickWidget(hit);
      }
      // Swallow both press and release so the target never sees half a click.
      return true;
    }
    default:
      break;
    }
  }

  if (m_highlighted && watched == m_highlighted && m_overlay) {
    switch (event->type()) {
    case QEvent::Resize:
    case QEvent::Move:
      m_overlay->setGeometry(m_highlighted->rect());
      m_overlay->raise();
      break;
    case QEvent::Show:
      m_overlay->show();
      m_overlay->raise();
      break;
    case QEvent::Hide:
      m_overlay->hide();
      break;
    case QEvent::Destroy:
      // The widget is going away and takes the overlay with it.
      m_highlighted = nullptr;
      m_overlay = nullptr;
      return false;
    default:
      break;
    }
  }
  return QDialog::eventFilter(watched, event);
}
