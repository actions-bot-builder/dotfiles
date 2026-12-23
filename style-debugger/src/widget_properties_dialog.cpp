#include "widget_properties_dialog.h"

#include <common-qt/theme.h>

#include <common-qt/widgets.h>
#include <common-qt/window_chrome.h>
#include <QMetaProperty>
#include <QSizePolicy>


namespace {

QString rectText(const QRect &rect) {
  return QStringLiteral("%1,%2 %3×%4")
      .arg(rect.x())
      .arg(rect.y())
      .arg(rect.width())
      .arg(rect.height());
}

QString pointText(const QPoint &point) {
  return QStringLiteral("%1,%2").arg(point.x()).arg(point.y());
}

QString colourText(const QColor &colour) {
  if (!colour.isValid()) {
    return QStringLiteral("—");
  }
  if (colour.alpha() == 255) {
    return colour.name(QColor::HexArgb).toUpper();
  }
  return QStringLiteral("%1 (%2% alpha)")
      .arg(colour.name(QColor::HexRgb).toUpper())
      .arg(qRound(colour.alphaF() * 100.0));
}

QString fontText(const QFont &font) {
  const QFontInfo info(font);
  QString text = QStringLiteral("%1 %2pt").arg(info.family()).arg(info.pointSizeF(), 0, 'f', 1);
  text += QStringLiteral(" (%1px, weight %2").arg(info.pixelSize()).arg(info.weight());
  if (info.italic()) {
    text += QStringLiteral(", italic");
  }
  if (info.bold()) {
    text += QStringLiteral(", bold");
  }
  return text + QLatin1Char(')');
}

QString sizePolicyText(const QSizePolicy &policy) {
  return QStringLiteral("h=%1 v=%2 (stretch %3, %4)")
      .arg(static_cast<int>(policy.horizontalPolicy()))
      .arg(static_cast<int>(policy.verticalPolicy()))
      .arg(policy.horizontalStretch())
      .arg(policy.verticalStretch());
}

/// Formats common widget-property types that QVariant::toString() does not
/// display usefully; other values use QVariant's conversion.
QString variantText(const QVariant &value, const QMetaProperty *property = nullptr) {
  if (!value.isValid()) {
    return QStringLiteral("—");
  }
  if (property && property->isEnumType() && value.canConvert<int>()) {
    const QMetaEnum metaEnum = property->enumerator();
    const char *key = metaEnum.valueToKey(value.toInt());
    if (key) {
      return QStringLiteral("%1 (%2)").arg(QString::fromLatin1(key)).arg(value.toInt());
    }
  }

  switch (value.typeId()) {
  case QMetaType::QSize:
    return QStringLiteral("%1×%2").arg(value.toSize().width()).arg(value.toSize().height());
  case QMetaType::QSizeF:
    return QStringLiteral("%1×%2")
        .arg(value.toSizeF().width(), 0, 'f', 2)
        .arg(value.toSizeF().height(), 0, 'f', 2);
  case QMetaType::QPoint:
    return pointText(value.toPoint());
  case QMetaType::QPointF:
    return QStringLiteral("%1,%2")
        .arg(value.toPointF().x(), 0, 'f', 2)
        .arg(value.toPointF().y(), 0, 'f', 2);
  case QMetaType::QRect:
    return rectText(value.toRect());
  case QMetaType::QRectF: {
    const QRectF rect = value.toRectF();
    return QStringLiteral("%1,%2 %3×%4")
        .arg(rect.x(), 0, 'f', 2)
        .arg(rect.y(), 0, 'f', 2)
        .arg(rect.width(), 0, 'f', 2)
        .arg(rect.height(), 0, 'f', 2);
  }
  case QMetaType::QColor:
    return colourText(value.value<QColor>());
  case QMetaType::QFont:
    return fontText(value.value<QFont>());
  case QMetaType::QSizePolicy:
    return sizePolicyText(value.value<QSizePolicy>());
  default:
    break;
  }
  if (value.metaType().flags().testFlag(QMetaType::IsEnumeration)) {
    return QStringLiteral("%1").arg(value.toInt());
  }
  const QString text = value.toString();
  return text.isEmpty() ? QStringLiteral("(%1)").arg(value.metaType().name()) : text;
}

QString widgetLabel(QWidget *widget) {
  const QString objectName = widget->objectName();
  const QString className = QString::fromLatin1(widget->metaObject()->className());
  return objectName.isEmpty() ? className : QStringLiteral("%1 (%2)").arg(objectName, className);
}

const struct {
  QPalette::ColorRole role;
  const char *label;
} kPaletteRoles[] = {
    {QPalette::Window, "Window"},
    {QPalette::WindowText, "WindowText"},
    {QPalette::Base, "Base"},
    {QPalette::AlternateBase, "AlternateBase"},
    {QPalette::Text, "Text"},
    {QPalette::Button, "Button"},
    {QPalette::ButtonText, "ButtonText"},
    {QPalette::BrightText, "BrightText"},
    {QPalette::Highlight, "Highlight"},
    {QPalette::HighlightedText, "HighlightedText"},
    {QPalette::PlaceholderText, "PlaceholderText"},
    {QPalette::ToolTipBase, "ToolTipBase"},
    {QPalette::ToolTipText, "ToolTipText"},
};

/// Qt's process-wide runtime knobs, the ones that change how the widgets in
/// this very window are rendered. Only the set ones are listed, so the section
/// says what is actually in effect rather than dumping the whole environment.
QStringList qtEnvironmentTexts() {
  static const char *keys[] = {
      "QT_SCALE_FACTOR",       "QT_SCREEN_SCALE_FACTORS", "QT_AUTO_SCREEN_SCALE_FACTOR",
      "QT_ENABLE_HIGHDPI_SCALING", "QT_FONT_DPI",        "QT_QPA_PLATFORM",
      "QT_QPA_PLATFORMTHEME",  "QT_STYLE_OVERRIDE",       "QT_QUICK_CONTROLS_STYLE",
      "QT_COLOR_SCHEME",       "DESKTOP_SESSION",          "XDG_CURRENT_DESKTOP",
  };
  QStringList rows;
  for (const char *key : keys) {
    const QString value = qEnvironmentVariable(key);
    if (!value.isEmpty()) {
      rows.append(QStringLiteral("%1=%2").arg(QString::fromLatin1(key), value));
    }
  }
  return rows;
}

} // namespace

QVector<WidgetPropertyRow> widgetRuntimeProperties(QWidget *widget) {
  QVector<WidgetPropertyRow> rows;
  if (!widget) {
    return rows;
  }

  auto add = [&rows](const QString &section, const QString &name, const QString &value) {
    rows.append({section, name, value});
  };
  // Names the curated section already covers, so the property dump below does
  // not repeat them with a less readable formatting.
  QSet<QString> covered;

  const QString runtime = QStringLiteral("Runtime");
  add(runtime, QStringLiteral("class"), QString::fromLatin1(widget->metaObject()->className()));
  add(runtime, QStringLiteral("objectName"), widget->objectName().isEmpty()
                                                 ? QStringLiteral("(unnamed)")
                                                 : widget->objectName());
  add(runtime, QStringLiteral("visible"), widget->isVisible() ? QStringLiteral("true")
                                                              : QStringLiteral("false"));
  add(runtime, QStringLiteral("enabled"), widget->isEnabled() ? QStringLiteral("true")
                                                              : QStringLiteral("false"));
  add(runtime, QStringLiteral("hasFocus"), widget->hasFocus() ? QStringLiteral("true")
                                                              : QStringLiteral("false"));
  add(runtime, QStringLiteral("geometry"), rectText(widget->geometry()));
  add(runtime, QStringLiteral("frameGeometry"), rectText(widget->frameGeometry()));
  add(runtime, QStringLiteral("globalPosition"),
      pointText(widget->mapToGlobal(QPoint(0, 0))));
  add(runtime, QStringLiteral("sizeHint"), variantText(QVariant::fromValue(widget->sizeHint())));
  add(runtime, QStringLiteral("minimumSizeHint"),
      variantText(QVariant::fromValue(widget->minimumSizeHint())));
  add(runtime, QStringLiteral("sizePolicy"),
      variantText(QVariant::fromValue(widget->sizePolicy())));
  add(runtime, QStringLiteral("font"), fontText(widget->font()));
  add(runtime, QStringLiteral("devicePixelRatio"),
      QString::number(widget->devicePixelRatioF(), 'f', 2));
  add(runtime, QStringLiteral("parent"),
      widget->parentWidget() ? widgetLabel(widget->parentWidget()) : QStringLiteral("—"));
  add(runtime, QStringLiteral("children"),
      QString::number(widget->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly)
                          .size()));
  covered << QStringLiteral("class") << QStringLiteral("objectName") << QStringLiteral("visible")
          << QStringLiteral("enabled") << QStringLiteral("geometry")
          << QStringLiteral("frameGeometry") << QStringLiteral("sizeHint")
          << QStringLiteral("minimumSizeHint") << QStringLiteral("sizePolicy")
          << QStringLiteral("font");

  const QString palette = QStringLiteral("Palette");
  for (const auto &entry : kPaletteRoles) {
    add(palette, QString::fromLatin1(entry.label),
        colourText(widget->palette().color(entry.role)));
  }

  const QString propertySection = QStringLiteral("Qt properties");
  const QMetaObject *metaObject = widget->metaObject();
  for (int i = 0; i < metaObject->propertyCount(); ++i) {
    const QMetaProperty property = metaObject->property(i);
    if (!property.isReadable()) {
      continue;
    }
    const QString name = QString::fromLatin1(property.name());
    if (covered.contains(name)) {
      continue;
    }
    const QVariant value = property.read(widget);
    if (!value.isValid()) {
      continue;
    }
    add(propertySection, name, variantText(value, &property));
  }

  const QString dynamic = QStringLiteral("Dynamic properties");
  QStringList dynamicNames;
  for (const QByteArray &name : widget->dynamicPropertyNames()) {
    dynamicNames.append(QString::fromLatin1(name));
  }
  std::sort(dynamicNames.begin(), dynamicNames.end());
  for (const QString &name : dynamicNames) {
    add(dynamic, name, variantText(widget->property(name.toLatin1().constData())));
  }

  const QString application = QStringLiteral("Qt runtime");
  add(application, QStringLiteral("application style"),
      qApp->style() ? qApp->style()->objectName() : QStringLiteral("—"));
  add(application, QStringLiteral("platform"), QGuiApplication::platformName());
  add(application, QStringLiteral("ui scale"),
      QStringLiteral("%1%").arg(qRound(CommonUi::uiScaleFactor() * 100.0)));
  add(application, QStringLiteral("theme base font"),
      QStringLiteral("%1px").arg(CommonUi::currentThemeConfig().baseFontPx));
  for (const QString &entry : qtEnvironmentTexts()) {
    const int separator = entry.indexOf(QLatin1Char('='));
    add(application, entry.left(separator), entry.mid(separator + 1));
  }

  return rows;
}

QString WidgetPropertiesDialog::dialogObjectName() {
  return QStringLiteral("widgetPropertiesDialog");
}

QString WidgetPropertiesDialog::treeObjectName() {
  return QStringLiteral("widgetPropertiesTree");
}

int WidgetPropertiesDialog::refreshIntervalMs() { return 400; }

WidgetPropertiesDialog::WidgetPropertiesDialog(QWidget *inspected, QWidget *parent)
    : QDialog(parent), m_inspected(inspected) {
  setObjectName(dialogObjectName());
  setWindowFlag(Qt::Tool, true);
  setWindowTitle(QStringLiteral("Runtime Qt values"));
  setAttribute(Qt::WA_DeleteOnClose);
  resize(520, 620);
  setupUi();
  refreshValues();

  if (m_inspected) {
    connect(m_inspected.data(), &QObject::destroyed, this, &QDialog::close);
  }

  m_refreshTimer = new QTimer(this);
  m_refreshTimer->setInterval(refreshIntervalMs());
  connect(m_refreshTimer, &QTimer::timeout, this, &WidgetPropertiesDialog::refreshValues);
  m_refreshTimer->start();
}

WidgetPropertiesDialog::~WidgetPropertiesDialog() = default;

void WidgetPropertiesDialog::setupUi() {
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(8, 8, 8, 8);
  layout->setSpacing(6);

  m_subtitle = new QLabel(this);
  m_subtitle->setObjectName(QStringLiteral("widgetPropertiesSubtitle"));
  m_subtitle->setWordWrap(true);
  CommonUi::setStyleVariant(m_subtitle, CommonUi::StyleVariant::Hint);
  layout->addWidget(m_subtitle);

  m_tree = new QTreeWidget(this);
  m_tree->setObjectName(treeObjectName());
  m_tree->setColumnCount(2);
  m_tree->setHeaderLabels({QStringLiteral("Variable"), QStringLiteral("Value")});
  m_tree->setAllColumnsShowFocus(true);
  m_tree->setUniformRowHeights(true);
  m_tree->setAlternatingRowColors(false);
  m_tree->setRootIsDecorated(true);
  m_tree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
  m_tree->header()->setSectionResizeMode(1, QHeaderView::Stretch);
  // Values refresh in place on a timer, so a row must not become editable or
  // accidentally sorted while the user reads it.
  m_tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_tree->setContextMenuPolicy(Qt::CustomContextMenu);

  CommonUi::setTextStyle(m_tree,
                         {CommonUi::ColorRole::PrimaryText, CommonUi::FontScale::Base});
  connect(m_tree, &QTreeWidget::customContextMenuRequested, this,
          [this](const QPoint &position) {
            QTreeWidgetItem *item = m_tree->itemAt(position);
            if (!item || item->text(0).isEmpty()) {
              return;
            }
            QMenu menu(this);
            QAction *copy = menu.addAction(QStringLiteral("Copy value"));
            connect(copy, &QAction::triggered, this, [item]() {
              QApplication::clipboard()->setText(item->text(1));
            });
            menu.exec(m_tree->viewport()->mapToGlobal(position));
          });
  layout->addWidget(m_tree, 1);

  updateTitle();
}

void WidgetPropertiesDialog::setInspectedWidget(QWidget *widget) {
  if (m_inspected == widget) {
    refreshValues();
    return;
  }
  if (m_inspected) {
    disconnect(m_inspected.data(), &QObject::destroyed, this, &QDialog::close);
  }
  m_inspected = widget;
  if (m_inspected) {
    connect(m_inspected.data(), &QObject::destroyed, this, &QDialog::close);
  }
  updateTitle();
  refreshValues();
}

void WidgetPropertiesDialog::updateTitle() {
  if (!m_inspected) {
    setWindowTitle(QStringLiteral("Runtime Qt values"));
    if (m_subtitle) {
      m_subtitle->setText(QStringLiteral("The inspected widget no longer exists."));
    }
    return;
  }
  setWindowTitle(QStringLiteral("Runtime Qt values — %1").arg(widgetLabel(m_inspected)));
  if (m_subtitle) {
    m_subtitle->setText(
        QStringLiteral("Live values for <b>%1</b> — refresh every %2 ms. "
                       "Right-click a value to copy it.")
            .arg(widgetLabel(m_inspected).toHtmlEscaped())
            .arg(refreshIntervalMs()));
  }
}

void WidgetPropertiesDialog::showAt(const QPoint &globalPosition) {
  QScreen *screen = QGuiApplication::screenAt(globalPosition);
  if (!screen) {
    screen = QGuiApplication::primaryScreen();
  }
  const QRect bounds = screen ? screen->availableGeometry() : QRect(0, 0, 1920, 1080);
  const int margin = 12;
  int x = globalPosition.x() + 16;
  int y = globalPosition.y() + 16;
  if (x + width() > bounds.right() - margin) {
    x = globalPosition.x() - width() - 16;
  }
  if (y + height() > bounds.bottom() - margin) {
    y = globalPosition.y() - height() - 16;
  }
  x = qBound(bounds.left() + margin, x,
             qMax(bounds.left() + margin, bounds.right() - width() - margin));
  y = qBound(bounds.top() + margin, y,
             qMax(bounds.top() + margin, bounds.bottom() - height() - margin));
  move(x, y);
  show();
  raise();
  activateWindow();
}

void WidgetPropertiesDialog::refreshValues() {
  if (!m_tree) {
    return;
  }
  if (!m_inspected) {
    updateTitle();
    return;
  }
  updateTitle();

  // A timer rebuilds the rows, so keep the user's scroll position and the row
  // they selected: the popup should update, not jump back to the top.
  const int scroll = m_tree->verticalScrollBar()->value();
  const QTreeWidgetItem *current = m_tree->currentItem();
  const QString currentSection = current && current->parent() ? current->parent()->text(0)
                                                              : QString();
  const QString currentName = current ? current->text(0) : QString();
  QTreeWidgetItem *currentAfterRefresh = nullptr;

  m_tree->clear();

  const QVector<WidgetPropertyRow> rows = widgetRuntimeProperties(m_inspected);
  QString currentSectionName;
  QTreeWidgetItem *sectionItem = nullptr;
  for (const WidgetPropertyRow &row : rows) {
    if (row.section != currentSectionName) {
      currentSectionName = row.section;
      sectionItem = new QTreeWidgetItem(m_tree, {row.section});
      sectionItem->setFirstColumnSpanned(true);
      sectionItem->setFlags(Qt::ItemIsEnabled);
      QFont font = sectionItem->font(0);
      font.setBold(true);
      sectionItem->setFont(0, font);
      sectionItem->setExpanded(true);
    }
    auto *item = new QTreeWidgetItem(sectionItem, {row.name, row.value.simplified()});
    item->setToolTip(1, row.value);
    if (!currentName.isEmpty() && currentName == row.name && currentSection == row.section) {
      currentAfterRefresh = item;
    }
  }

  m_tree->expandAll();
  if (currentAfterRefresh) {
    m_tree->setCurrentItem(currentAfterRefresh);
  }
  m_tree->verticalScrollBar()->setValue(scroll);
}
