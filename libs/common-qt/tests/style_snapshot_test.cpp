#include <common-qt/badge_button.h>
#include <common-qt/button_group.h>
#include <common-qt/card_delegate.h>
#include <common-qt/color_swatch_button.h>
#include <common-qt/compact_line_edit.h>
#include <common-qt/confirm_button.h>
#include <common-qt/color_field.h>
#include <common-qt/dialog_helpers.h>
#include <common-qt/empty_state.h>
#include <common-qt/error_toast.h>
#include <common-qt/feedback_button.h>
#include <common-qt/file_preview_pane.h>
#include <common-qt/filter_pill_bar.h>
#include <common-qt/find_bar.h>
#include <common-qt/footer_panel.h>
#include <common-qt/form_field.h>
#include <common-qt/heatmap_grid_widget.h>
#include <common-qt/hover_popover.h>
#include <common-qt/in_app_toast.h>
#include <common-qt/inline_completer.h>
#include <common-qt/master_detail_view.h>
#include <common-qt/media_card.h>
#include <common-qt/media_header_panel.h>
#include <common-qt/meter_bar.h>
#include <common-qt/path_list_editor.h>
#include <common-qt/popover_card.h>
#include <common-qt/proxy_style.h>
#include <common-qt/resizable_text_edit.h>
#include <common-qt/score_badge.h>
#include <common-qt/table_action_column.h>
#include <common-qt/tag_chip_editor.h>
#include <common-qt/window_chrome.h>
#include <common-qt/search_filter_header.h>
#include <common-qt/search_line_edit.h>
#include <common-qt/small_button.h>
#include <common-qt/splitter.h>
#include <common-qt/standard_list_item_delegate.h>
#include <common-qt/tab_widget.h>
#include <common-qt/table_widget.h>
#include <common-qt/text_popover.h>
#include <common-qt/theme.h>
#include <common-qt/unsaved_changes.h>
#include <common-qt/window_chrome.h>
#include <common-qt/undo_toast.h>

#include <common-qt/widgets.h>

#include <QCalendarWidget>
#include <QCheckBox>
#include <QFontDatabase>
#include <QGroupBox>
#include <QGridLayout>
#include <QDateEdit>
#include <QDialog>
#include <QFrame>
#include <QLabel>
#include <QLineEdit>
#include <QCursor>
#include <QHBoxLayout>
#include <QLayout>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSaveFile>
#include <QSet>
#include <QSignalBlocker>
#include <QStyleOptionComboBox>
#include <QTimer>
#include <QToolButton>
#include <QToolTip>
#include <QVBoxLayout>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <functional>
#include <optional>
#include <tuple>
#include <utility>

namespace {

QString fixturePath(const QString &relativePath) {
  return QDir(QFileInfo(QString::fromUtf8(__FILE__)).absolutePath())
      .filePath(QStringLiteral("snapshots/") + relativePath);
}

struct Difference {
  int differing = 0;
  int maxChannel = 0;
};

constexpr int kChannelTolerance = 12;

int channelDifference(QRgb a, QRgb b) {
  return std::max({std::abs(qRed(a) - qRed(b)), std::abs(qGreen(a) - qGreen(b)),
                   std::abs(qBlue(a) - qBlue(b)), std::abs(qAlpha(a) - qAlpha(b))});
}

Difference compareImages(const QImage &actual, const QImage &expected) {
  Difference difference;
  for (int y = 0; y < actual.height(); ++y) {
    const auto *actualRow = reinterpret_cast<const QRgb *>(actual.constScanLine(y));
    const auto *expectedRow = reinterpret_cast<const QRgb *>(expected.constScanLine(y));
    for (int x = 0; x < actual.width(); ++x) {
      const int channel = channelDifference(actualRow[x], expectedRow[x]);
      if (channel > kChannelTolerance) {
        ++difference.differing;
      }
      difference.maxChannel = std::max(difference.maxChannel, channel);
    }
  }
  return difference;
}

QString saveFailureArtifacts(const QString &name, const QImage &actual, const QImage &expected) {
  QTemporaryDir output(QDir::current().filePath(QStringLiteral("commonui-snapshot-XXXXXX")));
  if (!output.isValid() || !actual.save(output.filePath(name + QStringLiteral(".actual.png")))) {
    return QStringLiteral("could not save actual image");
  }
  output.setAutoRemove(false);
  if (!expected.isNull() &&
      !expected.save(output.filePath(name + QStringLiteral(".expected.png")))) {
    return QStringLiteral("could not save expected image");
  }
  if (!expected.isNull() && actual.size() == expected.size()) {
    QImage diff(actual.size(), QImage::Format_RGB32);
    for (int y = 0; y < actual.height(); ++y) {
      for (int x = 0; x < actual.width(); ++x) {
        const int delta = channelDifference(actual.pixel(x, y), expected.pixel(x, y));
        diff.setPixel(x, y, delta > kChannelTolerance ? qRgb(255, 0, 255) : qRgb(0, 0, 0));
      }
    }
    if (!diff.save(output.filePath(name + QStringLiteral(".diff.png")))) {
      return output.path() + QStringLiteral(" (could not save difference image)");
    }
  }
  return output.path();
}

/// A full-width band of the window background, the way an app frames a panel.
QImage canvas(const QSize &size) {
  QImage image(size, QImage::Format_ARGB32_Premultiplied);
  image.fill(CommonUi::themeColor(CommonUi::ColorRole::WindowBackground));
  return image;
}

QImage grabPopup(QWidget *popup) {
  popup->show();
  if (!QTest::qWaitForWindowExposed(popup)) {
    return QImage();
  }
  QApplication::processEvents();
  return popup->grab().toImage();
}

/// The app shows the card over the window, not as a cut-out: on a bare buffer
/// the frame's antialiasing sits on whatever backdrop the viewer picks, which
/// reads as a square fringe at the rounded corners. Composite it where it lives.
QImage grabPopupOnWindow(QWidget *popup) {
  QImage popupImage = grabPopup(popup);
  if (popupImage.isNull()) {
    return popupImage;
  }
  QImage image(popupImage.size(), QImage::Format_ARGB32_Premultiplied);
  image.fill(CommonUi::themeColor(CommonUi::ColorRole::WindowBackground));
  QPainter painter(&image);
  painter.drawImage(0, 0, popupImage);
  return image;
}

/// The frame floats inside the window, so its shadow is cast into the
/// transparent margin around it: clear at the window's own edge, darkest
/// against the frame, and the frame itself opaque over it.
bool shadowWrapsFrame(const QImage &image, int margin) {
  const auto alphaAt = [&image](const QPoint &point) {
    return image.pixelColor(point).alpha();
  };
  // Walk from the window's edge toward the frame along one side: the shadow
  // grows out of nothing, reaches its darkest just outside the frame, and the
  // frame paints over it.
  const auto wraps = [&alphaAt, margin](const QPoint &edge, const QPoint &step) {
    const int clear = alphaAt(edge);
    const int faint = alphaAt(edge + (margin / 3) * step);
    const int dark = alphaAt(edge + (margin - 1) * step);
    const int frame = alphaAt(edge + (margin + 1) * step);
    return clear == 0 && faint < dark && dark > 40 && frame == 255;
  };
  const int right = image.width() - 1;
  const int bottom = image.height() - 1;
  const int middleX = image.width() / 2;
  const int middleY = image.height() / 2;
  return wraps({0, middleY}, {1, 0}) && wraps({right, middleY}, {-1, 0})
         && wraps({middleX, 0}, {0, 1}) && wraps({middleX, bottom}, {0, -1});
}

/// The colour most of `region` is painted in. Used where a snapshot alone
/// would only imply the answer (a row that should read as one band, a label
/// that should sit straight on its card).
QColor dominantColor(const QImage &image, const QRect &region) {
  QHash<QRgb, int> counts;
  for (int y = region.top(); y <= region.bottom(); ++y) {
    for (int x = region.left(); x <= region.right(); ++x) {
      ++counts[image.pixel(x, y)];
    }
  }
  QRgb best = 0;
  int bestCount = -1;
  for (auto it = counts.cbegin(); it != counts.cend(); ++it) {
    if (it.value() > bestCount) {
      best = it.key();
      bestCount = it.value();
    }
  }
  return QColor::fromRgb(best);
}

/// Stand-in artwork: a gradient in the colour given, so a poster or a cover
/// tile shows the shape the theme gives it without shipping an image.
QPixmap snapshotArt(const QSize &size, const QColor &colour) {
  QPixmap pixmap(size);
  pixmap.fill(Qt::transparent);
  QPainter painter(&pixmap);
  painter.setRenderHint(QPainter::Antialiasing, true);
  QLinearGradient gradient(0, 0, 0, size.height());
  gradient.setColorAt(0.0, colour.lighter(130));
  gradient.setColorAt(1.0, colour.darker(160));
  painter.fillRect(pixmap.rect(), gradient);
  painter.setPen(QPen(QColor(20, 24, 32, 120), 2));
  painter.drawRect(pixmap.rect().adjusted(1, 1, -1, -1));
  return pixmap;
}

/// A drawn glyph: the desktop icon theme is not part of the snapshot, so an
/// icon in a gallery has to come from the test itself.
QIcon snapshotIcon(const QColor &colour = CommonUi::themeColor(CommonUi::ColorRole::Accent)) {
  QPixmap pixmap(16, 16);
  pixmap.fill(Qt::transparent);
  QPainter painter(&pixmap);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setPen(Qt::NoPen);
  painter.setBrush(colour);
  painter.drawRoundedRect(QRectF(1, 1, 14, 14), 4, 4);
  painter.setPen(QPen(QColor(20, 24, 32), 2));
  painter.drawLine(QPointF(4, 8), QPointF(12, 8));
  painter.end();
  return QIcon(pixmap);
}

/// The window an app would put the widgets in: the snapshot then shows the
/// panel edges, the widget spacing and the backgrounds a widget sits on, not
/// only the widget itself.
class GalleryHost final : public QWidget {
protected:
  void paintEvent(QPaintEvent *) override {
    QPainter painter(this);
    painter.fillRect(rect(), CommonUi::themeColor(CommonUi::ColorRole::WindowBackground));
  }
};

/// Builds a column of widgets on the window background and renders it.
class Gallery {
public:
  explicit Gallery(int width) : m_width(width) {
    m_host = new GalleryHost;
    m_column = new QVBoxLayout(m_host);
    m_column->setContentsMargins(16, 16, 16, 16);
    m_column->setSpacing(12);
  }
  ~Gallery() { delete m_host; }

  QVBoxLayout *column() const { return m_column; }

  /// One row of controls, the way a toolbar or a settings form lays them out.
  QHBoxLayout *addRow() {
    auto *row = new QHBoxLayout;
    row->setSpacing(8);
    m_column->addLayout(row);
    return row;
  }

  QImage render() {
    m_host->layout()->activate();
    m_host->resize(m_width, m_host->layout()->sizeHint().height());
    m_host->show();
    if (!QTest::qWaitForWindowExposed(m_host)) {
      return QImage();
    }
    // The first field of a fresh window takes focus on show, and a caret blinks
    // in and out of the capture. The gallery is about the widgets, not about
    // which one happens to be focused.
    m_host->setFocus(Qt::OtherFocusReason);
    QApplication::processEvents();
    return m_host->grab().toImage();
  }

private:
  QWidget *m_host = nullptr;
  QVBoxLayout *m_column = nullptr;
  int m_width = 0;
};

QPushButton *variantButton(const QString &text,
                           std::optional<CommonUi::StyleVariant> variant = std::nullopt) {
  auto *button = new QPushButton(text);
  if (variant) {
    CommonUi::setStyleVariant(button, *variant);
  }
  return button;
}

/// A card delegate for the gallery: title from the display role, subtitle from
/// the tooltip, so the rows show the card surface without an app's model.
class GalleryCardDelegate final : public CommonUi::BaseCardDelegate {
public:
  using CommonUi::BaseCardDelegate::BaseCardDelegate;

protected:
  CommonUi::CardDrawOptions extractOptions(const QStyleOptionViewItem &option,
                                           const QModelIndex &index) const override {
    CommonUi::CardDrawOptions options;
    options.title = index.data(Qt::DisplayRole).toString();
    options.subtitle = index.data(Qt::ToolTipRole).toString();
    options.isSelected = option.state & QStyle::State_Selected;
    options.isHovered = option.state & QStyle::State_MouseOver;
    return options;
  }
  int cardHeight(const QModelIndex &) const override { return 52; }
};

} // namespace

/// Offscreen captures of shared controls and application widgets at the default scale.
class StyleSnapshotTest : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void cleanupTestCase();

  // Controls.
  void pushButtons();
  void textInputs();
  void choiceControls();
  void detailsRowCheckBox();
  void valueControls();
  void tabs();
  void watchlistTab();
  void table();
  void tableEllipsis();
  void tableHeaderEndsWhereTheScrollBarBegins();
  void tree();

  // Item views.
  void listRows();
  void listRowsCarryNoInsetShadow();
  void cardRows();
  void coverGrid();
  void masterDetail();

  // Surfaces.
  void tagBadges();
  void scoreBadges();
  void formattedScoreBadges();
  void meters();
  void panels();
  void footerPanel();
  void groupBoxes();
  void mediaHeader();
  void mediaCard();
  void mediaCardStates();
  void pathListEditor();
  void formFields();
  void toasts();
  void inAppToast();
  void inAppToastStack();
  void tooltip();
  void heatmap();
  void colorFields();
  void tagChips();
  void filePreview();
  void findBar();
  void tableActions();
  void popoverCardWithText();
  void textPopover();
  void popoverTextKeepsTheCardFill();
  void inlineCompletion();
  void menuPopup();
  void menuBar();
  void calendarPicker();
  void chromeDoesNotReachPopovers();
  void clientWindowChrome();
  void dialogContentStaysBelowTheTitleBar();
  void confirmationDialogsUseCommonUiChrome();
  void splitterPanesSurviveTheChrome();

private:
  void compareSnapshot(const QString &name, const QImage &image, int minimumPixelBudget = 32);
  QSet<QString> m_updates;
  bool m_updateAll = false;
};

void StyleSnapshotTest::initTestCase() {
  // Numbers and dates in the gallery are the widgets' own text; the C locale
  // keeps them the same on every machine that runs the suite.
  QLocale::setDefault(QLocale::c());
  const QString family = QStringLiteral("Atkinson Hyperlegible Next");
  for (const QString &weight : {QStringLiteral("Regular"), QStringLiteral("Bold")}) {
    const QString file = fixturePath(QStringLiteral("fonts/AtkinsonHyperlegibleNext-%1.ttf").arg(weight));
    const int id = QFontDatabase::addApplicationFont(file);
    QVERIFY2(QFontDatabase::applicationFontFamilies(id).contains(family), qPrintable(file));
  }
  const QString update = qEnvironmentVariable("COMMONUI_UPDATE_SNAPSHOTS");
  m_updateAll = update == QLatin1String("1");
  if (!update.isEmpty() && !m_updateAll) {
    for (const auto &name : update.split(QLatin1Char(','))) {
      m_updates.insert(name.trimmed());
    }
  }
  QFont font = QApplication::font();
  font.setFamily(family);
  QApplication::setFont(font);
  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
  CommonUi::setUiScaleFactor(1.0);
  CommonUi::installProxyStyle(qApp);
  QVERIFY(qobject_cast<CommonUi::ProxyStyle *>(qApp->style()));
}

void StyleSnapshotTest::cleanupTestCase() {
  QStringList unused(m_updates.cbegin(), m_updates.cend());
  unused.sort();
  QVERIFY2(unused.isEmpty(), qPrintable(QStringLiteral("Snapshots requested but never rendered: %1")
                                           .arg(unused.join(QStringLiteral(", ")))));
}

void StyleSnapshotTest::compareSnapshot(const QString &name, const QImage &image, int minimumPixelBudget) {
  const QString path = fixturePath(QStringLiteral("style/%1.png").arg(name));
  QVERIFY2(!image.isNull(), qPrintable(name));
  // Premultiplied pixels ignore invisible RGB in transparent popup corners.
  const QImage actual = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
  const QImage expected = QImage(path).convertToFormat(actual.format());
  if (m_updateAll || m_updates.remove(name)) {
    if (actual != expected) {
      QSaveFile file(path);
      QVERIFY2(file.open(QIODevice::WriteOnly) && actual.save(&file, "PNG") && file.commit(),
               qPrintable(path));
    }
    return;
  }
  if (expected.isNull() || actual.size() != expected.size()) {
    const QString artifacts = saveFailureArtifacts(name, actual, expected);
    QFAIL(qPrintable(QStringLiteral("%1 expected %2×%3, rendered %4×%5. Artifacts: %6")
                         .arg(path).arg(expected.width()).arg(expected.height())
                         .arg(actual.width()).arg(actual.height()).arg(artifacts)));
  }

  const Difference difference = compareImages(actual, expected);
  // Allow rasterization noise across host versions, with tighter crops around
  // small controls that would otherwise get lost in a whole-gallery budget.
  const int pixels = actual.width() * actual.height();
  const int budget = std::max(minimumPixelBudget, pixels / 100);
  if (difference.differing > budget) {
    const QString artifacts = saveFailureArtifacts(name, actual, expected);
    QFAIL(qPrintable(QStringLiteral("%1 differs in %2 of %3 pixels (budget %4, max channel %5). Artifacts: %6")
                         .arg(path).arg(difference.differing).arg(pixels).arg(budget)
                         .arg(difference.maxChannel).arg(artifacts)));
  }
}

void StyleSnapshotTest::pushButtons() {
  Gallery gallery(620);

  QHBoxLayout *variants = gallery.addRow();
  variants->addWidget(variantButton(QStringLiteral("Default")));
  variants->addWidget(variantButton(QStringLiteral("Primary"), CommonUi::StyleVariant::Primary));
  variants->addWidget(variantButton(QStringLiteral("Accent"), CommonUi::StyleVariant::Accent));
  variants->addWidget(variantButton(QStringLiteral("Success"), CommonUi::StyleVariant::Success));
  variants->addWidget(variantButton(QStringLiteral("Danger"), CommonUi::StyleVariant::Danger));
  variants->addWidget(variantButton(QStringLiteral("Muted"), CommonUi::StyleVariant::Muted));
  variants->addStretch(1);

  QHBoxLayout *tinted = gallery.addRow();
  tinted->addWidget(variantButton(QStringLiteral("Gold"), CommonUi::StyleVariant::Gold));
  tinted->addWidget(variantButton(QStringLiteral("Purple"), CommonUi::StyleVariant::Purple));
  tinted->addWidget(variantButton(QStringLiteral("Blue"), CommonUi::StyleVariant::Blue));
  tinted->addWidget(variantButton(QStringLiteral("Dashed add"),
                                  CommonUi::StyleVariant::DashedAdd));
  tinted->addWidget(variantButton(QStringLiteral("Flat"), CommonUi::StyleVariant::Flat));
  auto *disabled = new QPushButton(QStringLiteral("Disabled"));
  disabled->setEnabled(false);
  tinted->addWidget(disabled);
  tinted->addStretch(1);

  QHBoxLayout *states = gallery.addRow();
  auto *toggled = new QPushButton(QStringLiteral("Pinned"));
  toggled->setCheckable(true);
  toggled->setChecked(true);
  states->addWidget(toggled);
  auto *iconButton = new QPushButton(snapshotIcon(), QStringLiteral("Download"));
  states->addWidget(iconButton);
  states->addWidget(new CommonUi::SmallButton(QStringLiteral("Small")));
  auto *smallSelected = new CommonUi::SmallButton(QStringLiteral("Selected"));
  smallSelected->setCheckable(true);
  smallSelected->setChecked(true);
  states->addWidget(smallSelected);
  states->addWidget(new CommonUi::FeedbackButton(QStringLiteral("Copy"), QStringLiteral("Copied")));
  states->addWidget(
      new CommonUi::ConfirmButton(QStringLiteral("Remove"), QStringLiteral("Really remove?")));
  states->addStretch(1);

  QHBoxLayout *badges = gallery.addRow();
  auto *changed = new CommonUi::BadgeButton(QStringLiteral("Changed"));
  changed->setChangesPending(true);
  badges->addWidget(changed);
  auto *changedIcon = new CommonUi::BadgeButton(QStringLiteral("Sync"));
  changedIcon->setIcon(snapshotIcon());
  changedIcon->setChangesPending(true);
  badges->addWidget(changedIcon);
  badges->addWidget(new CommonUi::BadgeButton(QStringLiteral("Default")));
  badges->addStretch(1);

  compareSnapshot(QStringLiteral("buttons"), gallery.render());
}

void StyleSnapshotTest::textInputs() {
  Gallery gallery(620);

  QHBoxLayout *fields = gallery.addRow();
  auto *filled = new QLineEdit(QStringLiteral("A fresh episode"));
  fields->addWidget(filled, 1);
  auto *placeholder = new QLineEdit;
  placeholder->setPlaceholderText(QStringLiteral("Search titles…"));
  fields->addWidget(placeholder, 1);
  fields->addWidget(new CommonUi::CompactLineEdit(QStringLiteral("dense field")));

  QHBoxLayout *searchRow = gallery.addRow();
  searchRow->addWidget(new CommonUi::SearchLineEdit(QStringLiteral("Search the library")));
  searchRow->addWidget(new CommonUi::CompactLineEdit(QStringLiteral("compact")));
  searchRow->addStretch(1);

  QHBoxLayout *errors = gallery.addRow();
  auto *invalid = new QLineEdit(QStringLiteral("not a path"));
  CommonUi::setValidationError(invalid);
  errors->addWidget(invalid, 1);
  auto *readOnly = new QLineEdit(QStringLiteral("Read only"));
  readOnly->setReadOnly(true);
  errors->addWidget(readOnly, 1);
  auto *disabled = new QLineEdit(QStringLiteral("Disabled"));
  disabled->setEnabled(false);
  errors->addWidget(disabled, 1);

  compareSnapshot(QStringLiteral("text-inputs"), gallery.render());
}

void StyleSnapshotTest::choiceControls() {
  Gallery gallery(620);

  QHBoxLayout *toggles = gallery.addRow();
  auto *unchecked = new QCheckBox(QStringLiteral("Unchecked"));
  toggles->addWidget(unchecked);
  auto *checked = new QCheckBox(QStringLiteral("Checked"));
  checked->setChecked(true);
  toggles->addWidget(checked);
  auto *partial = new QCheckBox(QStringLiteral("Partial"));
  partial->setTristate(true);
  partial->setCheckState(Qt::PartiallyChecked);
  toggles->addWidget(partial);
  auto *disabled = new QCheckBox(QStringLiteral("Disabled"));
  disabled->setChecked(true);
  disabled->setEnabled(false);
  toggles->addWidget(disabled);
  auto *radioOff = new QRadioButton(QStringLiteral("Option A"));
  toggles->addWidget(radioOff);
  auto *radioOn = new QRadioButton(QStringLiteral("Option B"));
  radioOn->setChecked(true);
  toggles->addWidget(radioOn);
  toggles->addStretch(1);

  QHBoxLayout *popups = gallery.addRow();
  auto *combo = new QComboBox;
  combo->addItems({QStringLiteral("All shows"), QStringLiteral("Still airing"),
                   QStringLiteral("Finished")});
  combo->setCurrentIndex(1);
  popups->addWidget(combo);
  auto *spinner = new QSpinBox;
  spinner->setRange(0, 999);
  spinner->setValue(42);
  popups->addWidget(spinner);
  auto *doubleSpinner = new QDoubleSpinBox;
  doubleSpinner->setRange(0.0, 10.0);
  doubleSpinner->setValue(8.5);
  doubleSpinner->setDecimals(1);
  popups->addWidget(doubleSpinner);
  auto *date = new QDateEdit(QDate(2026, 11, 28));
  date->setDisplayFormat(QStringLiteral("yyyy-MM-dd"));
  popups->addWidget(date);
  auto *disabledCombo = new QComboBox;
  disabledCombo->addItem(QStringLiteral("Disabled"));
  disabledCombo->setEnabled(false);
  popups->addWidget(disabledCombo);
  popups->addStretch(1);

  compareSnapshot(QStringLiteral("choice-controls"), gallery.render());

  combo->setCurrentIndex(-1);
  combo->showPopup();
  QWidget *popup = combo->view()->window();
  QVERIFY(popup != combo);
  QVERIFY(QTest::qWaitForWindowExposed(popup));
  QApplication::processEvents();
  compareSnapshot(QStringLiteral("combo-popup"), popup->grab().toImage());
  combo->hidePopup();
}

void StyleSnapshotTest::detailsRowCheckBox() {
  // mymedia's details pane pushes the item's medium into its "Movie" override
  // check under a QSignalBlocker at the right of the seasons row. The style only
  // learns about a new check state from `toggled`, so a blocked state change
  // used to paint the selection fill with the mark still at 0 progress: a
  // checked box with no tick. This is that row, with no model behind it.
  Gallery gallery(620);

  const auto addSeasonsRow = [&gallery]() {
    QHBoxLayout *row = gallery.addRow();
    auto *seasons = new QLabel(QStringLiteral("Pending 5 (Unwatched)"));
    CommonUi::setThemedStyleSheet(seasons,
                                  "color: @orange; font-size: @font-sm; font-weight: bold;");
    row->addWidget(seasons, 1);
    auto *movie = new QCheckBox(QStringLiteral("Movie"));
    row->addWidget(movie, 0, Qt::AlignRight | Qt::AlignVCenter);
    return movie;
  };

  addSeasonsRow();
  QCheckBox *checked = addSeasonsRow();
  // The details pane creates its check boxes before any item is selected, so the
  // style polishes them while unchecked and the first checked state arrives
  // later, with the toggled signal blocked. Render once to reach that order.
  gallery.render();
  {
    const QSignalBlocker blocker(checked);
    checked->setChecked(true);
  }

  compareSnapshot(QStringLiteral("details-row"), gallery.render());

  // The mark itself, at its own box: a 16×16 crop is the one snapshot whose
  // whole-image budget cannot swallow a checked box that paints no tick.
  const QImage box = checked->grab().toImage();
  const int indicator = CommonUi::scalePx(16);
  compareSnapshot(QStringLiteral("details-row-check-mark"),
                  box.copy(0, (box.height() - indicator) / 2, indicator, indicator), 0);
}

void StyleSnapshotTest::valueControls() {
  Gallery gallery(520);

  auto *slider = new QSlider(Qt::Horizontal);
  slider->setRange(0, 100);
  slider->setValue(40);
  gallery.column()->addWidget(slider);

  auto *bar = new QProgressBar;
  bar->setRange(0, 100);
  bar->setValue(65);
  gallery.column()->addWidget(bar);

  QHBoxLayout *scrollbars = gallery.addRow();
  auto *horizontal = new QScrollBar(Qt::Horizontal);
  horizontal->setRange(0, 100);
  horizontal->setValue(30);
  scrollbars->addWidget(horizontal, 1);
  auto *vertical = new QScrollBar(Qt::Vertical);
  vertical->setRange(0, 100);
  vertical->setValue(30);
  vertical->setFixedHeight(80);
  scrollbars->addWidget(vertical);
  scrollbars->addStretch(1);

  compareSnapshot(QStringLiteral("value-controls"), gallery.render());
}

void StyleSnapshotTest::tabs() {
  Gallery gallery(480);

  auto *tabs = new QTabWidget;
  for (const QString &title : {QStringLiteral("Details"), QStringLiteral("Episodes"),
                               QStringLiteral("Availability")}) {
    auto *page = new QLabel(QStringLiteral("Content of the %1 tab.").arg(title));
    page->setContentsMargins(12, 12, 12, 12);
    tabs->addTab(page, title);
  }
  tabs->setCurrentIndex(1);
  gallery.column()->addWidget(tabs);

  auto *bar = new CommonUi::TabBar;
  bar->addTab(QStringLiteral("Synthwave"));
  bar->addTab(QStringLiteral("Couch Fantasy"));
  bar->addTab(QStringLiteral("EU4"));
  bar->setCurrentIndex(0);
  bar->setCloseButtonsVisible(true);
  gallery.column()->addWidget(bar);

  compareSnapshot(QStringLiteral("tabs"), gallery.render());
}

void StyleSnapshotTest::watchlistTab() {
  Gallery gallery(920);
  auto *tabs = new CommonUi::TabWidget;
  constexpr int inset = 8;
  tabs->setPaneHorizontalInset(inset);
  gallery.column()->addWidget(tabs);

  auto *corner = new QWidget;
  auto *cornerRow = new QHBoxLayout(corner);
  cornerRow->setContentsMargins(0, 0, 0, 2);
  auto *stream = new QPushButton(QStringLiteral("Stream"));
  stream->setMinimumWidth(72);
  cornerRow->addWidget(stream);
  auto *settings = new QPushButton(QStringLiteral("Settings"));
  cornerRow->addWidget(settings);
  tabs->setCornerWidget(corner);

  auto *page = new QWidget;
  auto *pageLayout = new QVBoxLayout(page);
  pageLayout->setContentsMargins(0, 8, 0, 8);
  pageLayout->setSpacing(8);
  tabs->addTab(page, QStringLiteral("Watchlist"));
  tabs->addTab(new QWidget, QStringLiteral("Media & History"));
  tabs->addTab(new QWidget, QStringLiteral("Bookmarks"));

  auto *categories = new CommonUi::FilterPillBar;
  categories->addPill(0, QStringLiteral("All"));
  categories->addPill(1, QStringLiteral("Video"));
  categories->setCheckedId(1);
  auto *rules = new CommonUi::SmallButton(QStringLiteral("Rules"));
  rules->setMinimumWidth(54);
  categories->addTrailingWidget(rules);
  auto *exportTitles = new CommonUi::SmallButton(QStringLiteral("Export titles"));
  exportTitles->setMinimumWidth(96);
  categories->addTrailingWidget(exportTitles);
  pageLayout->addWidget(categories);

  auto *columns = new CommonUi::GripSplitter(Qt::Horizontal);
  auto *recent = new QListWidget;
  recent->addItem(QStringLiteral("Latest watched"));
  recent->setFixedWidth(160);
  columns->addWidget(recent);
  auto *watchlist = new CommonUi::MasterDetailView;
  watchlist->setSearchPlaceholder(QStringLiteral("Search watchlist…"));
  auto *group = new CommonUi::ButtonGroup(CommonUi::ButtonSize::M);
  group->addButton(QStringLiteral("Bookmarks"), 0, false)->setMinimumWidth(94);
  auto *groupEnd = group->addButton(QStringLiteral("Add title"), 1, false);
  groupEnd->setMinimumWidth(82);
  watchlist->addSearchWidget(group);
  watchlist->setModel(new QStringListModel({QStringLiteral("The Long Way Home"),
                                           QStringLiteral("Paper Lanterns")}, watchlist));
  columns->addWidget(watchlist);
  pageLayout->addWidget(columns);

  auto *details = new CommonUi::GripSplitter(Qt::Vertical);
  auto *upper = new QWidget;
  auto *detailsRow = new QHBoxLayout(upper);
  detailsRow->setContentsMargins(12, 0, 0, 6);
  detailsRow->setSpacing(8);
  auto *notes = new CommonUi::ResizableTextEdit;
  notes->setPlaceholderText(QStringLiteral("Personal notes"));
  notes->setResizeGripVisible(false);
  notes->setEditorExpands(true);
  detailsRow->addWidget(notes, 1);
  auto *actions = new QVBoxLayout;
  actions->setSpacing(4);
  auto *backlog = new QPushButton(QStringLiteral("Backlog"));
  auto *ignore = new QPushButton(QStringLiteral("Ignore"));
  actions->addWidget(backlog);
  actions->addWidget(ignore);
  actions->addStretch();
  detailsRow->addLayout(actions);
  details->addWidget(upper);
  auto *lower = new QWidget;
  auto *lowerLayout = new QVBoxLayout(lower);
  lowerLayout->setContentsMargins(12, 6, 0, 0);
  lowerLayout->addWidget(new QLabel(QStringLiteral("Episode history")));
  details->addWidget(lower);
  watchlist->setDetailWidget(details);
  watchlist->setInitialSplitterSizes({220, 480});

  const QImage image = gallery.render();
  QVERIFY(!image.isNull());
  // A small drift can fit under the snapshot's antialiasing allowance.
  // Assert the exact right edge as well as comparing the painted layout.
  for (const QWidget *button : {settings, static_cast<QPushButton *>(exportTitles),
                                groupEnd, backlog, ignore}) {
    QCOMPARE(button->mapTo(tabs, button->rect().topRight()).x(), tabs->rect().right() - inset);
  }
  const QPlainTextEdit *editor = notes->editor();
  const QWidget *window = tabs->window();
  const QColor background = CommonUi::themeColor(CommonUi::ColorRole::WindowBackground);
  QCOMPARE(image.pixelColor(editor->mapTo(window, editor->rect().topRight())), background);
  QCOMPARE(image.pixelColor(editor->mapTo(window, editor->rect().bottomRight())), background);
  compareSnapshot(QStringLiteral("watchlist-tab"), image);
}

void StyleSnapshotTest::table() {
  Gallery gallery(480);

  auto *table = new CommonUi::TableWidget(4, 3);
  table->setAlternatingRowColors(true);
  table->setHorizontalHeaderLabels(
      {QStringLiteral("Title"), QStringLiteral("Score"), QStringLiteral("Status")});
  const std::array<std::array<QString, 3>, 4> rows{{
      {{QStringLiteral("The Long Way Home"), QStringLiteral("8.4"), QStringLiteral("Watched")}},
      {{QStringLiteral("Slow Train"), QStringLiteral("9.1"), QStringLiteral("Airing")}},
      {{QStringLiteral("Paper Lanterns"), QStringLiteral("7.2"), QStringLiteral("Queued")}},
      {{QStringLiteral("Northern Light"), QStringLiteral("—"), QStringLiteral("Skipped")}},
  }};
  for (int row = 0; row < table->rowCount(); ++row) {
    for (int column = 0; column < table->columnCount(); ++column) {
      table->setItem(row, column,
                     new QTableWidgetItem(rows[static_cast<size_t>(row)][static_cast<size_t>(column)]));
    }
  }
  table->setColumnWidth(0, 220);
  table->setColumnWidth(1, 70);
  table->horizontalHeader()->setStretchLastSection(true);
  table->setFixedHeight(150);
  table->selectRow(1);
  gallery.column()->addWidget(table);

  compareSnapshot(QStringLiteral("table"), gallery.render());
}

void StyleSnapshotTest::tableEllipsis() {
  Gallery gallery(480);

  auto *table = new CommonUi::TableWidget(2, 3);
  table->setWordWrap(false);
  table->setHorizontalHeaderLabels(
      {QStringLiteral("Title"), QStringLiteral("Score"), QStringLiteral("Status")});
  const std::array<std::array<QString, 3>, 2> rows{{
      {{QStringLiteral("string loooongstring"), QStringLiteral("8.4"), QStringLiteral("Playing")}},
      {{QStringLiteral("Slow Train"), QStringLiteral("9.1"), QStringLiteral("Queued")}},
  }};
  for (int row = 0; row < table->rowCount(); ++row) {
    for (int column = 0; column < table->columnCount(); ++column) {
      table->setItem(row, column,
                     new QTableWidgetItem(rows[static_cast<size_t>(row)][static_cast<size_t>(column)]));
    }
  }
  table->horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);
  table->setColumnWidth(0, 120);
  table->setColumnWidth(1, 70);
  table->horizontalHeader()->setStretchLastSection(true);
  table->setFixedHeight(112);
  gallery.column()->addWidget(table);

  compareSnapshot(QStringLiteral("table-ellipsis"), gallery.render());
}

void StyleSnapshotTest::tableHeaderEndsWhereTheScrollBarBegins() {
  Gallery gallery(480);

  auto *table = new CommonUi::TableWidget(20, 3);
  table->setAlternatingRowColors(true);
  table->setHorizontalHeaderLabels(
      {QStringLiteral("Title"), QStringLiteral("Score"), QStringLiteral("Status")});
  for (int row = 0; row < table->rowCount(); ++row) {
    table->setItem(row, 0, new QTableWidgetItem(QStringLiteral("Track %1").arg(row + 1)));
    table->setItem(row, 1, new QTableWidgetItem(QString::number(7.0 + row / 10.0, 'f', 1)));
    table->setItem(row, 2,
                   new QTableWidgetItem(row % 2 ? QStringLiteral("Queued")
                                                : QStringLiteral("Playing")));
  }
  table->setColumnWidth(0, 220);
  table->setColumnWidth(1, 70);
  table->horizontalHeader()->setStretchLastSection(true);
  table->setFixedHeight(150);
  gallery.column()->addWidget(table);

  const QImage image = gallery.render();
  QVERIFY(!image.isNull());
  QVERIFY(table->verticalScrollBar()->isVisible());
  const QRect header = table->horizontalHeader()->geometry();
  const QRect bar(table->verticalScrollBar()->mapTo(table, QPoint()),
                  table->verticalScrollBar()->size());
  // The bar keeps its own column; the header stops where it starts instead of
  // running underneath it.
  QCOMPARE(bar.right(), table->contentsRect().right());
  QCOMPARE(header.right(), bar.left() - 1);
  QCOMPARE(header.left(), table->contentsRect().left());
  QVERIFY(bar.top() >= header.top());

  compareSnapshot(QStringLiteral("table-header-ends-before-scrollbar"), image);
}

void StyleSnapshotTest::tree() {
  Gallery gallery(420);

  auto *tree = new QTreeWidget;
  tree->setAlternatingRowColors(true);
  tree->setHeaderLabels({QStringLiteral("Playlist"), QStringLiteral("Tracks")});
  auto *parent = new QTreeWidgetItem(tree, {QStringLiteral("Synthwave"), QStringLiteral("24")});
  new QTreeWidgetItem(parent, {QStringLiteral("Nightcall"), QStringLiteral("1")});
  new QTreeWidgetItem(parent, {QStringLiteral("Midnight City"), QStringLiteral("2")});
  auto *closed = new QTreeWidgetItem(tree, {QStringLiteral("Couch Fantasy"), QStringLiteral("12")});
  new QTreeWidgetItem(closed, {QStringLiteral("Hidden until opened"), QStringLiteral("1")});
  tree->expandItem(parent);
  tree->setCurrentItem(parent->child(0));
  tree->setColumnWidth(0, 240);
  tree->setColumnWidth(1, 90);
  tree->setFixedHeight(150);
  gallery.column()->addWidget(tree);

  compareSnapshot(QStringLiteral("tree"), gallery.render());
}

void StyleSnapshotTest::listRows() {
  QImage image = canvas(QSize(360, 32 + 48 * 5));
  {
    QPainter painter(&image);
    CommonUi::paintInsetSurface(&painter, QRectF(8, 8, 344, image.height() - 16),
                                CommonUi::themeColor(CommonUi::ColorRole::Surface), 6);
  }

  QStringListModel model;
  QStringList titles{QStringLiteral("Clipboard entry"), QStringLiteral("Episode 4 — Slow Train"),
                     QStringLiteral("Paper Lanterns"), QStringLiteral("Pinned row"),
                     QStringLiteral("Failed row")};
  model.setStringList(titles);

  CommonUi::StandardListItemDelegate delegate;
  QPainter painter(&image);
  for (int i = 0; i < titles.size(); ++i) {
    QStyleOptionViewItem option;
    option.rect = QRect(9, 9 + 48 * i, 342, 48);
    option.font = QApplication::font();
    option.font.setPixelSize(CommonUi::themeFontPixelSize());
    option.state = QStyle::State_Enabled;
    delegate.paint(&painter, option, model.index(i, 0));
  }
  painter.end();
  compareSnapshot(QStringLiteral("list-rows"), image);
}

void StyleSnapshotTest::listRowsCarryNoInsetShadow() {
  QImage image(200, 48, QImage::Format_ARGB32_Premultiplied);
  const QColor surface = CommonUi::themeColor(CommonUi::ColorRole::Surface);
  image.fill(surface);

  QStringListModel model;
  model.setStringList({QStringLiteral("One row")});
  CommonUi::StandardListItemDelegate delegate;
  {
    QStyleOptionViewItem option;
    option.rect = QRect(0, 0, 200, 48);
    option.font = QApplication::font();
    option.font.setPixelSize(CommonUi::themeFontPixelSize());
    option.state = QStyle::State_Enabled;
    QPainter painter(&image);
    delegate.paint(&painter, option, model.index(0, 0));
  }

  // A row is a band on its panel, not a card of its own: the fill at the top of
  // the row and at its middle are the same surface. Before this the row painted
  // a five-pixel dark gradient along its top edge.
  QCOMPARE(dominantColor(image, QRect(60, 2, 80, 4)), surface);
  QCOMPARE(dominantColor(image, QRect(60, 20, 80, 6)), surface);
}

void StyleSnapshotTest::cardRows() {
  Gallery gallery(360);

  auto *view = new QListView;
  auto *model = new QStringListModel(
      {QStringLiteral("Nightcall"), QStringLiteral("Midnight City"),
       QStringLiteral("Outro"), QStringLiteral("Couch Fantasy")},
      view);
  model->setData(model->index(0, 0), QStringLiteral("Kavinsky · 4:18"), Qt::ToolTipRole);
  model->setData(model->index(1, 0), QStringLiteral("M83 · 4:03"), Qt::ToolTipRole);
  model->setData(model->index(2, 0), QStringLiteral("M83 · 3:59"), Qt::ToolTipRole);
  model->setData(model->index(3, 0), QStringLiteral("Mild High Club · 3:12"),
                 Qt::ToolTipRole);
  view->setModel(model);
  view->setItemDelegate(new GalleryCardDelegate(view));
  view->setMinimumHeight(52 * 4 + 8);
  view->setSelectionMode(QAbstractItemView::SingleSelection);
  view->setCurrentIndex(model->index(1, 0));
  gallery.column()->addWidget(view);

  compareSnapshot(QStringLiteral("cards"), gallery.render());
}

void StyleSnapshotTest::coverGrid() {
  Gallery gallery(420);

  auto *view = new QListView;
  auto *model = new QStandardItemModel(view);
  const std::array<QColor, 4> tints{QColor(0x68, 0x64, 0x90), QColor(0x65, 0x88, 0x58),
                                    QColor(0x68, 0x64, 0x90), QColor(0x8f, 0x3f, 0x44)};
  const QStringList albums{QStringLiteral("Nightcall"), QStringLiteral("Couch Fantasy"),
                           QStringLiteral("Saturdays"), QStringLiteral("Violent Sky")};
  for (int i = 0; i < albums.size(); ++i) {
    auto *item = new QStandardItem(snapshotIcon(), albums.at(i));
    item->setIcon(QIcon(snapshotArt(QSize(96, 96), tints[static_cast<size_t>(i)])));
    item->setEditable(false);
    model->appendRow(item);
  }
  view->setModel(model);
  view->setViewMode(QListView::IconMode);
  view->setIconSize(QSize(80, 80));
  view->setGridSize(QSize(120, 118));
  view->setMovement(QListView::Static);
  view->setResizeMode(QListView::Adjust);
  view->setWordWrap(true);
  view->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  // One row of tiles: the gallery is about the tiles, not about scrolling.
  view->setFixedHeight(118);
  gallery.column()->addWidget(view);

  compareSnapshot(QStringLiteral("cover-grid"), gallery.render());
}

void StyleSnapshotTest::masterDetail() {
  Gallery gallery(560);

  auto *view = new CommonUi::MasterDetailView;
  view->setSearchPlaceholder(QStringLiteral("Search shows…"));
  auto *model = new QStringListModel(
      {QStringLiteral("The Long Way Home"), QStringLiteral("Slow Train"),
       QStringLiteral("Paper Lanterns"), QStringLiteral("Northern Light")},
      view);
  view->setModel(model);
  auto *detail = new QLabel(QStringLiteral("Select a show to see its details."));
  detail->setAlignment(Qt::AlignCenter);
  CommonUi::setTextStyle(detail, CommonUi::TextStyles::Muted);
  view->setDetailWidget(detail);
  view->setInitialSplitterSizes({220, 320});
  view->statusLabel()->setText(QStringLiteral("Showing 4 of 4"));
  view->resize(528, 220);
  gallery.column()->addWidget(view);

  compareSnapshot(QStringLiteral("master-detail"), gallery.render());
}

void StyleSnapshotTest::mediaHeader() {
  Gallery gallery(520);

  auto *header = new CommonUi::MediaHeaderPanel;
  header->setPosterHeight(150);
  header->setPosterMaximumWidth(110);
  header->setPoster(snapshotArt(QSize(120, 180), QColor(0x68, 0x64, 0x90)));
  header->setScore(84);
  header->setSynopsis(QStringLiteral("A courier crosses a country that no longer keeps its own "
                                     "name, carrying a letter nobody is meant to read."));
  header->setSynopsisHeight(96);
  gallery.column()->addWidget(header);

  compareSnapshot(QStringLiteral("media-header"), gallery.render());
}

void StyleSnapshotTest::mediaCard() {
  Gallery gallery(520);

  QHBoxLayout *row = gallery.addRow();
  for (const auto &[title, subtitle, art] :
       {std::tuple{QStringLiteral("Example Movie A"), QStringLiteral("Movie · 2020"),
                   QColor(0x68, 0x64, 0x90)},
        std::tuple{QStringLiteral("Example Series A"), QStringLiteral("TV · Season 2"),
                   QColor(0x4a, 0x6a, 0x88)}}) {
    auto *card = new CommonUi::MediaCard;
    card->setFixedWidth(210);
    card->setPoster(snapshotArt(QSize(188, 266), art));

    auto *titleLabel = new QLabel(title, card);
    titleLabel->setAlignment(Qt::AlignCenter);
    CommonUi::setStyleVariant(titleLabel, CommonUi::StyleVariant::CardTitle);
    card->contentLayout()->addWidget(titleLabel);

    auto *subtitleLabel = new QLabel(subtitle, card);
    subtitleLabel->setAlignment(Qt::AlignCenter);
    CommonUi::setStyleVariant(subtitleLabel, CommonUi::StyleVariant::Hint);
    card->contentLayout()->addWidget(subtitleLabel);

    row->addWidget(card, 0, Qt::AlignTop);
  }
  row->addStretch(1);

  compareSnapshot(QStringLiteral("media-card"), gallery.render());
}

void StyleSnapshotTest::mediaCardStates() {
  Gallery gallery(620);

  // A card without artwork still reserves the poster box and shows the
  // caller's placeholder, so a catalogue row keeps its baseline before any
  // image has loaded.
  auto *placeholder = new CommonUi::MediaCard;
  placeholder->setFixedWidth(210);
  auto *placeholderTitle = new QLabel(QStringLiteral("No artwork yet"), placeholder);
  placeholderTitle->setAlignment(Qt::AlignCenter);
  CommonUi::setStyleVariant(placeholderTitle, CommonUi::StyleVariant::CardTitle);
  placeholder->contentLayout()->addWidget(placeholderTitle);
  auto *placeholderHint = new QLabel(QStringLiteral("The poster appears when it loads"), placeholder);
  placeholderHint->setAlignment(Qt::AlignCenter);
  placeholderHint->setWordWrap(true);
  CommonUi::setStyleVariant(placeholderHint, CommonUi::StyleVariant::Hint);
  placeholder->contentLayout()->addWidget(placeholderHint);

  // A second consumer can shrink the artwork box without forking the shell.
  auto *compact = new CommonUi::MediaCard(QMargins(6, 6, 6, 8), 4,
                                          QStringLiteral("No cover"));
  compact->setFixedWidth(164);
  compact->setPosterHeight(120);
  compact->setPosterFixedWidth(90);
  compact->setPoster(snapshotArt(QSize(90, 120), QColor(0x4a, 0x6a, 0x88)));
  auto *compactTitle = new QLabel(QStringLiteral("Compact card"), compact);
  compactTitle->setAlignment(Qt::AlignCenter);
  CommonUi::setStyleVariant(compactTitle, CommonUi::StyleVariant::CardTitle);
  compact->contentLayout()->addWidget(compactTitle);
  auto *compactMeta = new QLabel(QStringLiteral("Book · 1965"), compact);
  compactMeta->setAlignment(Qt::AlignCenter);
  CommonUi::setStyleVariant(compactMeta, CommonUi::StyleVariant::Hint);
  compact->contentLayout()->addWidget(compactMeta);

  // Long caller text wraps inside the card instead of widening the row.
  auto *longTitle = new CommonUi::MediaCard;
  longTitle->setFixedWidth(210);
  longTitle->setPoster(snapshotArt(QSize(188, 266), QColor(0x68, 0x64, 0x90)));
  auto *longLabel = new QLabel(
      QStringLiteral("A very long catalogue title that wraps onto two lines"), longTitle);
  longLabel->setAlignment(Qt::AlignCenter);
  longLabel->setWordWrap(true);
  CommonUi::setStyleVariant(longLabel, CommonUi::StyleVariant::CardTitle);
  longTitle->contentLayout()->addWidget(longLabel);

  QHBoxLayout *row = gallery.addRow();
  row->addWidget(placeholder, 0, Qt::AlignTop);
  row->addWidget(compact, 0, Qt::AlignTop);
  row->addWidget(longTitle, 0, Qt::AlignTop);
  row->addStretch(1);

  compareSnapshot(QStringLiteral("media-card-states"), gallery.render());
}

void StyleSnapshotTest::pathListEditor() {
  Gallery gallery(520);

  auto *editor = new CommonUi::PathListEditor(QStringLiteral("Watch folders"),
                                              QStringLiteral("Scanned on every start."));
  editor->setPlaceholderText(QStringLiteral("/home/user/media"));
  editor->setViewHeight(96);
  // Folders that exist on the test machine, so the rows show the accepted look
  // rather than the "missing folder" validation tint.
  editor->setPaths({QStringLiteral("/usr/share"), QStringLiteral("/tmp")});
  gallery.column()->addWidget(editor);


  const QImage image = gallery.render();
  compareSnapshot(QStringLiteral("path-list-editor"), image);
  const auto *rows = editor->findChild<QWidget *>(QStringLiteral("pathListRows"));
  QVERIFY(rows);
  const auto *remove = rows->findChild<QToolButton *>();
  QVERIFY(remove);
  compareSnapshot(QStringLiteral("path-list-editor-remove"),
                  image.copy(QRect(remove->mapTo(editor->parentWidget(), QPoint()),
                                   remove->size())), 0);
  QRect buttonPair;
  for (const auto *button : editor->findChildren<QPushButton *>()) {
    if (button->isVisible() && button->text().isEmpty()) {
      buttonPair |= QRect(button->mapTo(editor->parentWidget(), QPoint()), button->size());
    }
  }
  QVERIFY(buttonPair.isValid());
  compareSnapshot(QStringLiteral("path-list-editor-buttons"), image.copy(buttonPair), 0);
}

void StyleSnapshotTest::tagBadges() {
  Gallery gallery(520);

  QHBoxLayout *tags = gallery.addRow();
  for (const QString &tag : {QStringLiteral("comfort"), QStringLiteral("airing"),
                             QStringLiteral("favourite"), QStringLiteral("dropped")}) {
    tags->addWidget(CommonUi::createTagBadge(tag));
  }
  tags->addStretch(1);

  QHBoxLayout *swatches = gallery.addRow();
  auto *empty = new CommonUi::ColorSwatchButton(QStringLiteral("Pick a colour"));
  swatches->addWidget(empty);
  auto *filled = new CommonUi::ColorSwatchButton(QStringLiteral("Tag colour"));
  filled->setColor(QColor(0x94, 0xc0, 0xb4));
  swatches->addWidget(filled);
  swatches->addStretch(1);

  auto *pills = new CommonUi::FilterPillBar;
  pills->addPill(0, QStringLiteral("All shows"));
  pills->addPill(1, QStringLiteral("Airing"));
  pills->addPill(2, QStringLiteral("Finished"));
  pills->addPill(3, QStringLiteral("Dropped"));
  pills->setPillBadge(1, 12);
  pills->setPillBadge(2, 3);
  pills->setCheckedId(1);
  gallery.column()->addWidget(pills);

  compareSnapshot(QStringLiteral("tag-badges"), gallery.render());
}

void StyleSnapshotTest::scoreBadges() {
  Gallery gallery(520);

  QHBoxLayout *rated = gallery.addRow();
  for (const auto &[score, text] :
       {std::pair{2.4, QStringLiteral("2.4")}, std::pair{6.8, QStringLiteral("6.8")},
        std::pair{8.2, QStringLiteral("8.2")}, std::pair{9.4, QStringLiteral("9.4")},
        std::pair{10.0, QStringLiteral("10")}}) {
    auto *badge = new CommonUi::ScoreBadge;
    badge->setScore(score, text);
    rated->addWidget(badge, 0, Qt::AlignVCenter);
  }
  rated->addStretch(1);

  // Labels stay caller-owned while the palette follows the numeric score.
  QHBoxLayout *labelled = gallery.addRow();
  auto *customLabel = new CommonUi::ScoreBadge;
  customLabel->setScore(8.7, QStringLiteral("8.7 / 10"));
  labelled->addWidget(customLabel, 0, Qt::AlignVCenter);
  auto *unrated = new CommonUi::ScoreBadge;
  unrated->setScore(0.0, QStringLiteral("Not rated"));
  labelled->addWidget(unrated, 0, Qt::AlignVCenter);
  labelled->addStretch(1);

  compareSnapshot(QStringLiteral("score-badges"), gallery.render());
}

void StyleSnapshotTest::formattedScoreBadges() {
  Gallery gallery(520);

  QHBoxLayout *formatted = gallery.addRow();
  auto *countLabel = new CommonUi::ScoreBadge;
  countLabel->setScore(8.7, QStringLiteral("8.7 / 10 (1M)"));
  formatted->addWidget(countLabel, 0, Qt::AlignVCenter);
  auto *seasonLabel = new CommonUi::ScoreBadge;
  seasonLabel->setScore(8.2, QStringLiteral("8.2 S2 (4K)"));
  formatted->addWidget(seasonLabel, 0, Qt::AlignVCenter);
  auto *unknownSeasonLabel = new CommonUi::ScoreBadge;
  unknownSeasonLabel->setScore(7.4, QStringLiteral("7.4 S? (1K)"));
  formatted->addWidget(unknownSeasonLabel, 0, Qt::AlignVCenter);
  auto *loading = new CommonUi::ScoreBadge;
  loading->setScore(0.0, QStringLiteral("Loading…"));
  formatted->addWidget(loading, 0, Qt::AlignVCenter);
  formatted->addStretch(1);

  compareSnapshot(QStringLiteral("formatted-score-badges"), gallery.render());
}

void StyleSnapshotTest::meters() {
  Gallery gallery(520);

  for (const auto &[value, caption] :
       {std::pair{0, QStringLiteral("0%")}, std::pair{35, QStringLiteral("35%")},
        std::pair{100, QStringLiteral("100%")}}) {
    auto *meter = new CommonUi::MeterBar;
    meter->setRange(0, 100);
    meter->setValue(value);
    meter->setCaption(caption);
    gallery.column()->addWidget(meter);
  }

  auto *warning = new CommonUi::MeterBar;
  warning->setRange(0, 100);
  warning->setValue(82);
  warning->setCaption(QStringLiteral("Disk 82%"));
  warning->setFillRole(CommonUi::ColorRole::Warning);
  gallery.column()->addWidget(warning);

  compareSnapshot(QStringLiteral("meters"), gallery.render());
}

void StyleSnapshotTest::groupBoxes() {
  Gallery gallery(360);
  auto *playback = new QGroupBox(QStringLiteral("Playback"));
  auto *playbackLayout = new QVBoxLayout(playback);
  playbackLayout->addWidget(new QLabel(QStringLiteral("Audio output")));

  auto *limit = new QGroupBox(QStringLiteral("Volume limit"), playback);
  limit->setCheckable(true);
  limit->setChecked(true);
  auto *limitLayout = new QHBoxLayout(limit);
  limitLayout->addWidget(new QLabel(QStringLiteral("Maximum volume")));
  auto *volume = new QSpinBox;
  volume->setValue(80);
  volume->setSuffix(QStringLiteral("%"));
  limitLayout->addWidget(volume);
  playbackLayout->addWidget(limit);
  gallery.column()->addWidget(playback);

  compareSnapshot(QStringLiteral("group-boxes"), gallery.render());
}

void StyleSnapshotTest::panels() {
  Gallery gallery(480);

  auto *panel = new QFrame;
  CommonUi::setStyleVariant(panel, CommonUi::StyleVariant::Panel);
  auto *panelLayout = new QVBoxLayout(panel);
  panelLayout->setContentsMargins(12, 12, 12, 12);
  auto *title = new QLabel(QStringLiteral("Panel surface"));
  CommonUi::setTextStyle(title, CommonUi::TextStyles::Section);
  panelLayout->addWidget(title);
  auto *body = new QLabel(QStringLiteral("A rounded surface with the shared inset shade."));
  body->setWordWrap(true);
  CommonUi::setTextStyle(body, CommonUi::TextStyles::Muted);
  panelLayout->addWidget(body);
  gallery.column()->addWidget(panel);

  auto *divider = new QFrame;
  CommonUi::setStyleVariant(divider, CommonUi::StyleVariant::Divider);
  divider->setFixedHeight(1);
  gallery.column()->addWidget(divider);

  auto *empty = new CommonUi::EmptyState;
  empty->setTitle(QStringLiteral("Nothing queued"));
  empty->setMessage(QStringLiteral("Episodes you add to the queue show up here."));
  empty->setAction(QStringLiteral("Browse shows"));
  empty->setMinimumHeight(150);
  gallery.column()->addWidget(empty);

  compareSnapshot(QStringLiteral("panels"), gallery.render());
}

void StyleSnapshotTest::footerPanel() {
  Gallery gallery(520);

  const auto makeButton = [](const QString &text, QWidget *parent) {
    auto *button = new CommonUi::SmallButton(text, parent);
    CommonUi::setStyleVariant(button, CommonUi::StyleVariant::PanelButton);
    CommonUi::setTextStyle(
        button, {CommonUi::ColorRole::DimText, CommonUi::FontScale::Xxs, false});
    return button;
  };

  auto *untracked = new CommonUi::FooterPanel;
  auto *untrackedCount = makeButton(QStringLiteral("2 items untracked"), untracked);
  untracked->rightLayout()->addWidget(untrackedCount);
  untracked->addRightDivider();
  auto *warningButton = new QToolButton(untracked);
  warningButton->setFixedSize(CommonUi::smallControlHeight(), CommonUi::smallControlHeight());
  CommonUi::setStyleVariant(warningButton, CommonUi::StyleVariant::PanelButton);
  warningButton->setIcon(snapshotIcon(CommonUi::themeColor(CommonUi::ColorRole::WarningText)));
  warningButton->setIconSize(QSize(14, 14));
  untracked->rightLayout()->addWidget(warningButton);
  gallery.column()->addWidget(untracked);

  auto *status = new CommonUi::FooterPanel;
  auto *statusText = new QLabel(QStringLiteral("Connection refused"), status);
  CommonUi::setTextStyle(statusText,
                         {CommonUi::ColorRole::WarningText, CommonUi::FontScale::Xs, false});
  status->leftLayout()->addWidget(statusText);
  status->rightLayout()->addWidget(makeButton(QStringLiteral("Review"), status));
  status->addRightDivider();
  auto *errorButton = new QToolButton(status);
  errorButton->setFixedSize(CommonUi::smallControlHeight(), CommonUi::smallControlHeight());
  CommonUi::setStyleVariant(errorButton, CommonUi::StyleVariant::PanelButton);
  errorButton->setIcon(snapshotIcon(CommonUi::themeColor(CommonUi::ColorRole::Error)));
  errorButton->setIconSize(QSize(14, 14));
  status->rightLayout()->addWidget(errorButton);
  gallery.column()->addWidget(status);

  auto *divided = new CommonUi::FooterPanel;
  auto *media = new QLabel(QStringLiteral("Media"), divided);
  CommonUi::setTextStyle(media, CommonUi::TextStyles::Muted);
  divided->leftLayout()->addWidget(media);
  divided->addLeftDivider();
  auto *library = new QLabel(QStringLiteral("Library"), divided);
  CommonUi::setTextStyle(library, CommonUi::TextStyles::Muted);
  divided->leftLayout()->addWidget(library);
  divided->rightLayout()->addWidget(makeButton(QStringLiteral("Issues"), divided));
  divided->addRightDivider();
  divided->rightLayout()->addWidget(makeButton(QStringLiteral("Settings"), divided));
  gallery.column()->addWidget(divided);

  compareSnapshot(QStringLiteral("footer-panel"), gallery.render());
}

void StyleSnapshotTest::formFields() {
  Gallery gallery(420);

  auto *folder = new CommonUi::FormField(QStringLiteral("Library folder"),
                                         new QLineEdit(QStringLiteral("/home/user/media")));
  folder->setHintText(QStringLiteral("Scanned on every start."));
  gallery.column()->addWidget(folder);

  auto *concurrency = new CommonUi::FormField(QStringLiteral("Download limit"), new QSpinBox);
  gallery.column()->addWidget(concurrency);

  auto *header = new CommonUi::SearchFilterHeader;
  header->searchEdit()->setPlaceholderText(QStringLiteral("Search shows…"));
  header->statusLabel()->setText(QStringLiteral("3 of 128 shows"));
  gallery.column()->addWidget(header);

  compareSnapshot(QStringLiteral("form-fields"), gallery.render());
}

void StyleSnapshotTest::toasts() {
  Gallery gallery(420);

  auto *undo = new CommonUi::UndoToast(QStringLiteral("Slow Train"));
  gallery.column()->addWidget(undo);

  CommonUi::ApiErrorInfo error;
  error.httpStatus = 503;
  error.endpoint = QStringLiteral("/api/items");
  error.method = QStringLiteral("GET");
  error.errorCode = QStringLiteral("unavailable");
  error.message = QStringLiteral("The service is not responding.");
  auto *failure = new CommonUi::ErrorToast(error);
  gallery.column()->addWidget(failure);

  auto *warning = new QFrame;
  warning->setFrameShape(QFrame::StyledPanel);
  CommonUi::setInstanceColors(warning, CommonUi::themeColor(CommonUi::ColorRole::Warning),
                              CommonUi::themeColor(CommonUi::ColorRole::WarningBorder));
  CommonUi::setInstanceRadius(
      warning, qMax(0, CommonUi::currentThemeConfig().cornerRadiusPx - 1));
  auto *warningLayout = new QHBoxLayout(warning);
  warningLayout->setContentsMargins(8, 4, 8, 4);
  auto *warningLabel = new QLabel(QStringLiteral("HDD index is stale. Click 'Rebuild Index'."),
                                  warning);
  CommonUi::setTextStyle(
      warningLabel, {CommonUi::ColorRole::TextOnAccent, CommonUi::FontScale::Base, true});
  warningLayout->addWidget(warningLabel);
  gallery.column()->addWidget(warning);

  compareSnapshot(QStringLiteral("toasts"), gallery.render());
}

void StyleSnapshotTest::inAppToast() {
  GalleryHost host;
  host.resize(420, 220);
  host.show();
  QVERIFY(QTest::qWaitForWindowExposed(&host));

  CommonUi::InAppToast *toast = CommonUi::InAppToast::post(
      &host, QStringLiteral("Changes saved"),
      QStringLiteral("Your changes were saved."), 60000);
  QVERIFY(toast);
  QApplication::processEvents();
  compareSnapshot(QStringLiteral("in-app-toast"), toast->grab().toImage());
}

void StyleSnapshotTest::inAppToastStack() {
  GalleryHost host;
  host.resize(520, 360);
  host.show();
  QVERIFY(QTest::qWaitForWindowExposed(&host));

  auto *success = CommonUi::InAppToast::postStacked(
      &host, QStringLiteral("Changes saved"), QStringLiteral("Your changes were saved."),
      CommonUi::ToastSeverity::Success, 60000);
  auto *warning = CommonUi::InAppToast::postStacked(
      &host, QStringLiteral("[Warning] Network error addIgnored"),
      QStringLiteral("Connection refused"), CommonUi::ToastSeverity::Warning, 60000);
  auto *error = CommonUi::InAppToast::postStacked(
      &host, QStringLiteral("[Error] Network error refreshItemMetadata"),
      QStringLiteral("Metadata refresh failed"), CommonUi::ToastSeverity::Error, 60000);
  QVERIFY(success);
  QVERIFY(warning);
  QVERIFY(error);
  QApplication::processEvents();

  QVERIFY(success->y() < warning->y());
  QVERIFY(warning->y() < error->y());
  QCOMPARE(host.width() - error->x() - error->width(), 16);
  QCOMPARE(host.height() - error->y() - error->height(), 16);
  compareSnapshot(QStringLiteral("in-app-toast-stack"), host.grab().toImage());
}

void StyleSnapshotTest::tooltip() {
  GalleryHost host;
  host.resize(320, 120);
  host.show();
  QVERIFY(QTest::qWaitForWindowExposed(&host));

  QToolTip::showText(host.mapToGlobal(QPoint(24, 40)),
                     QStringLiteral("Season 2 / Episode 5: 8.4"), &host,
                     QRect(24, 40, 60, 28));
  QWidget *tip = nullptr;
  for (QWidget *widget : QApplication::topLevelWidgets()) {
    if (widget->inherits("QTipLabel")) {
      tip = widget;
      break;
    }
  }
  QVERIFY2(tip, "the tooltip window was not created");
  if (tip == nullptr)
    return;
  QApplication::processEvents();

  const QImage image = tip->grab().toImage();
  compareSnapshot(QStringLiteral("tooltip"), image);
  // The frame carries a visible outline rather than only the dark fill.
  QVERIFY(image.pixelColor(0, image.height() / 2) !=
          CommonUi::themeColor(CommonUi::ColorRole::Surface));
  QToolTip::hideText();
}

void StyleSnapshotTest::heatmap() {
  Gallery gallery(480);

  auto *grid = new CommonUi::HeatmapGridWidget;
  const QStringList rows{QStringLiteral("Season 1"), QStringLiteral("Season 2"),
                         QStringLiteral("Season 3")};
  const QStringList columns{QStringLiteral("Ep 1"), QStringLiteral("Ep 2"),
                            QStringLiteral("Ep 3"), QStringLiteral("Ep 4"),
                            QStringLiteral("Ep 5"), QStringLiteral("Ep 6")};
  QList<CommonUi::HeatmapGridWidget::Cell> cells;
  const std::array<std::array<double, 6>, 3> values{{
      {{7.2, 8.0, 6.5, 7.8, 8.6, 7.1}},
      {{8.4, 9.1, 7.9, 8.8, 9.4, 8.2}},
      {{6.9, 7.6, 8.1, 7.4, 8.9, 9.0}},
  }};
  for (int row = 0; row < rows.size(); ++row) {
    for (int col = 0; col < columns.size(); ++col) {
      CommonUi::HeatmapGridWidget::Cell cell;
      cell.row = row;
      cell.col = col;
      cell.value = values[static_cast<size_t>(row)][static_cast<size_t>(col)];
      if (row == 1 && col == 3) {
        cell.borderColor = CommonUi::themeColor(CommonUi::ColorRole::WarningBorder);
        cell.dashedBorder = true;
      }
      cells.append(cell);
    }
  }
  grid->setData(rows, columns, cells);
  grid->setMarkedCoordinate(1, 4);
  grid->setMarkedColor(CommonUi::themeColor(CommonUi::ColorRole::Accent));
  gallery.column()->addWidget(grid);

  compareSnapshot(QStringLiteral("heatmap"), gallery.render());
}

void StyleSnapshotTest::colorFields() {
  Gallery gallery(520);

  QHBoxLayout *row = gallery.addRow();
  auto *empty = new CommonUi::ColorField;
  empty->setPlaceholderText(QStringLiteral("Tag colour"));
  row->addWidget(empty, 1);
  auto *filled = new CommonUi::ColorField;
  filled->setColor(QColor(0x94, 0xc0, 0xb4));
  row->addWidget(filled, 1);

  compareSnapshot(QStringLiteral("color-fields"), gallery.render());
}

void StyleSnapshotTest::tagChips() {
  Gallery gallery(420);

  auto *editor = new CommonUi::TagChipEditor;
  editor->setSuggestions(
      {QStringLiteral("ANIME"), QStringLiteral("MOVIE"), QStringLiteral("READING")});
  editor->setTags({QStringLiteral("ANIME"), QStringLiteral("comfort"),
                   QStringLiteral("favourite"), QStringLiteral("long runner")});
  editor->setMaxRowWidth(300);
  gallery.column()->addWidget(editor);

  compareSnapshot(QStringLiteral("tag-chips"), gallery.render());
}

void StyleSnapshotTest::filePreview() {
  Gallery gallery(520);

  auto *pane = new CommonUi::FilePreviewPane;
  pane->showText(QStringLiteral("fn render(frame: &Frame) -> Image {\n"
                                "    let mut image = frame.pixels();\n"
                                "    image.blend(frame.overlay());\n"
                                "    image\n"
                                "}\n"),
                 QStringLiteral("C++"));
  auto *code = pane->findChild<QPlainTextEdit *>();
  QVERIFY(code);
  QFont codeFont = code->font();
  codeFont.setFamily(QStringLiteral("DejaVu Sans Mono"));
  code->setFont(codeFont);
  pane->setFixedHeight(190);
  gallery.column()->addWidget(pane);

  compareSnapshot(QStringLiteral("file-preview"), gallery.render());
}

void StyleSnapshotTest::findBar() {
  GalleryHost host;
  host.resize(560, 240);
  auto *target = new QPlainTextEdit(&host);
  target->setGeometry(16, 16, 528, 208);
  target->setPlainText(QStringLiteral("render()\ncompose()\nrender_preview()\n"));
  host.show();
  QVERIFY(QTest::qWaitForWindowExposed(&host));

  CommonUi::FindBar bar(&host);
  bar.setTarget(target);
  bar.startSearch();
  auto *edit = bar.findChild<QLineEdit *>(QStringLiteral("findEdit"));
  QVERIFY(edit);
  edit->setText(QStringLiteral("render"));
  QTRY_COMPARE(bar.matchCount(), 2);
  QApplication::processEvents();

  compareSnapshot(QStringLiteral("find-bar"), bar.grab().toImage());
  bar.stopSearch();
}

void StyleSnapshotTest::tableActions() {
  Gallery gallery(480);

  auto *table = new CommonUi::TableWidget(2, 3);
  table->setAlternatingRowColors(true);
  table->setHorizontalHeaderLabels(
      {QStringLiteral("Title"), QStringLiteral("Score"), QStringLiteral("Actions")});
  const std::array<std::array<QString, 2>, 2> rows{{
      {{QStringLiteral("Slow Train"), QStringLiteral("9.1")}},
      {{QStringLiteral("Paper Lanterns"), QStringLiteral("7.2")}},
  }};
  for (int row = 0; row < table->rowCount(); ++row) {
    table->setItem(row, 0, new QTableWidgetItem(rows[static_cast<size_t>(row)][0]));
    table->setItem(row, 1, new QTableWidgetItem(rows[static_cast<size_t>(row)][1]));
  }
  table->setFlexColumn(0);
  table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  CommonUi::configureTableActionColumn(table, 2);
  table->verticalHeader()->setMinimumSectionSize(26);
  table->verticalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);

  const auto action = [](const QString &text,
                         std::optional<CommonUi::StyleVariant> variant = std::nullopt) {
    CommonUi::TableCellAction entry;
    entry.text = text;
    entry.variant = variant;
    entry.enabled = true;
    entry.handler = []() {};
    return entry;
  };
  CommonUi::TableCellAction play = action(QString());
  play.icon = snapshotIcon();
  CommonUi::setTableActionCell(table, 0, 2, {play, action(QStringLiteral("View"))});
  CommonUi::setTableActionCell(table, 1, 2,
                               {action(QStringLiteral("Add"), CommonUi::StyleVariant::Success)});
  table->selectRow(0);
  table->setFixedHeight(90);
  gallery.column()->addWidget(table);

  compareSnapshot(QStringLiteral("table-actions"), gallery.render());
}

void StyleSnapshotTest::popoverCardWithText() {
  CommonUi::PopoverCard card;
  auto *label = new QLabel(QStringLiteral("Last read: chapter 42, 3 days ago"), &card);
  label->setGeometry(12, 10, 240, 20);
  CommonUi::makeFlat(label);
  card.resize(264, 40);
  const QImage image = grabPopupOnWindow(&card);
  compareSnapshot(QStringLiteral("popover-card-text"), image);
}

void StyleSnapshotTest::textPopover() {
  CommonUi::TextPopover popover;
  popover.showText(QStringLiteral("A hover card with a sentence of body text."),
                   QPoint(40, 40));
  const QImage image = grabPopupOnWindow(&popover);
  compareSnapshot(QStringLiteral("text-popover"), image);
}


void StyleSnapshotTest::inlineCompletion() {
  const auto render = [](QLineEdit *edit) {
    CommonUi::InlineCompleter completer(edit);
    completer.setPrefixCandidates(
        {QStringLiteral("The Beatles"), QStringLiteral("The Beach Boys")});
    completer.attachTo(edit);
    edit->resize(280, edit->sizeHint().height());
    edit->show();
    if (!QTest::qWaitForWindowExposed(edit)) {
      return QImage();
    }
    edit->setFocus();
    edit->setText(QStringLiteral("tHe Bea"));
    QApplication::processEvents();
    return edit->grab().toImage();
  };

  QLineEdit regular;
  compareSnapshot(QStringLiteral("inline-completion-regular"), render(&regular));

  CommonUi::CompactLineEdit compact;
  compareSnapshot(QStringLiteral("inline-completion-compact"), render(&compact));

  // The musicplayer search bar adds its clear button and filter pills to the
  // same compact field; the completion still has to sit where the field's own
  // contents put it.
  CommonUi::SearchBar searchBar;
  searchBar.setGrammarPrefixes({QStringLiteral("artist:"), QStringLiteral("album:")});
  searchBar.setClearButtonEnabled(true);
  searchBar.resize(280, searchBar.sizeHint().height());
  searchBar.show();
  QVERIFY(QTest::qWaitForWindowExposed(&searchBar));
  searchBar.setFocus();
  searchBar.setText(QStringLiteral("art"));
  QApplication::processEvents();
  compareSnapshot(QStringLiteral("search-bar-completion"), searchBar.grab().toImage());
}

void StyleSnapshotTest::popoverTextKeepsTheCardFill() {
  CommonUi::TextPopover popover;
  popover.showText(QStringLiteral("A hover card with a sentence of body text."),
                   QPoint(40, 40));
  const QImage image = grabPopup(&popover);
  QVERIFY2(!image.isNull(), "the text popover did not render");

  // Inside the frame, away from the inset shadow, the card is one fill: the
  // scroll area must not paint the window colour behind its label, which made
  // the text sit on a visibly lighter box than the panel. The band at the top
  // of the label is where that scroll area's own panel used to show.
  const QColor surface = CommonUi::themeColor(CommonUi::ColorRole::Surface);
  const QRect interior = QRect(8, 8, image.width() - 16, image.height() - 16);
  QCOMPARE(dominantColor(image, interior), surface);
  QCOMPARE(image.pixelColor(20, 15), surface);
  QCOMPARE(image.pixelColor(image.width() - 20, 15), surface);

  // The card is translucent outside its rounded corners; a square of window
  // background there reads as a rectangular edge on every compositor.
  for (const QPoint &corner : {QPoint(0, 0), QPoint(image.width() - 1, 0),
                               QPoint(0, image.height() - 1),
                               QPoint(image.width() - 1, image.height() - 1)}) {
    QCOMPARE(image.pixelColor(corner).alpha(), 0);
  }
}

void StyleSnapshotTest::menuPopup() {
  QMenu menu;
  menu.addAction(snapshotIcon(), QStringLiteral("&Open Homepage in Browser"));
  auto *option = menu.addAction(QStringLiteral("Show archived entries"));
  option->setCheckable(true);
  option->setChecked(true);
  menu.addSeparator();
  menu.addAction(QStringLiteral("&Quit"), QKeySequence(QStringLiteral("Ctrl+Q")));
  menu.popup(QPoint(100, 100));
  const QImage image = grabPopup(&menu);
  compareSnapshot(QStringLiteral("menu-popup"), image);
}

void StyleSnapshotTest::menuBar() {
  QMainWindow host;
  host.resize(320, 120);
  auto *bar = host.menuBar();
  bar->setNativeMenuBar(false);
  bar->addMenu(QStringLiteral("&File"))->addAction(QStringLiteral("Quit"));
  bar->addMenu(QStringLiteral("&Edit"))->addAction(QStringLiteral("Copy"));
  bar->addMenu(QStringLiteral("&Issues"))->addAction(QStringLiteral("Show log"));
  host.show();
  QVERIFY(QTest::qWaitForWindowExposed(&host));
  compareSnapshot(QStringLiteral("menu-bar"), host.grab(bar->geometry()).toImage());
}

void StyleSnapshotTest::calendarPicker() {
  const QDate selected(2025, 11, 19);
  QCalendarWidget calendar;
  calendar.setSelectedDate(selected);
  calendar.setVerticalHeaderFormat(QCalendarWidget::NoVerticalHeader);
  calendar.setGridVisible(true);
  calendar.move(320, 160);
  compareSnapshot(QStringLiteral("calendar-inline"), grabPopup(&calendar));
  calendar.hide();

  QDateEdit date(selected);
  date.setDisplayFormat(QStringLiteral("yyyy-MM-dd"));
  date.setCalendarPopup(true);
  date.show();
  QVERIFY(QTest::qWaitForWindowExposed(&date));
  QStyleOptionComboBox field;
  field.initFrom(&date);
  const QRect arrow = date.style()->subControlRect(QStyle::CC_ComboBox, &field,
                                                  QStyle::SC_ComboBoxArrow, &date);
  QTest::mouseClick(&date, Qt::LeftButton, Qt::NoModifier, arrow.center());
  QCalendarWidget *popupCalendar = date.calendarWidget();
  QVERIFY(popupCalendar);
  QWidget *popup = popupCalendar->window();
  QVERIFY(QTest::qWaitForWindowExposed(popup));
  compareSnapshot(QStringLiteral("calendar-popup"), popup->grab().toImage());
}

// A window that draws its own title bar must not hand it to a hover card: the
// card's content is a top-level window for a moment while it is built, and the
// app-wide chrome pass used to decorate it before it was parented.
void StyleSnapshotTest::chromeDoesNotReachPopovers() {
  CommonUi::enableThemedApplicationWindowChrome(qApp);

  CommonUi::TextPopover popover;
  popover.showText(
      QStringLiteral("A hover card opened from a window that draws its own title bar."),
      QPoint(40, 40));
  const QImage image = grabPopupOnWindow(&popover);
  compareSnapshot(QStringLiteral("text-popover-under-chrome"), image);
}

void StyleSnapshotTest::clientWindowChrome() {
  CommonUi::enableThemedApplicationWindowChrome(qApp);

  QMainWindow smallReference;
  CommonUi::disableThemedWindowChrome(&smallReference);
  smallReference.setWindowTitle(QStringLiteral("Preview"));
  smallReference.resize(260, 150);
  smallReference.menuBar()->setNativeMenuBar(false);
  smallReference.menuBar()->addAction(QStringLiteral("File"));
  auto *smallReferenceContent = new QLabel(QStringLiteral("Small preview"), &smallReference);
  smallReferenceContent->setAutoFillBackground(true);
  QPalette referencePalette = smallReferenceContent->palette();
  referencePalette.setColor(QPalette::Window, CommonUi::themeColor(CommonUi::ColorRole::Surface));
  smallReferenceContent->setPalette(referencePalette);
  smallReference.setCentralWidget(smallReferenceContent);
  smallReference.show();
  QVERIFY(QTest::qWaitForWindowExposed(&smallReference));
  const QSize smallContentSize = smallReference.centralWidget()->size();

  QMainWindow small;
  small.setWindowTitle(QStringLiteral("Preview"));
  small.setWindowIcon(snapshotIcon());
  small.resize(260, 150);
  small.menuBar()->setNativeMenuBar(false);
  small.menuBar()->addAction(QStringLiteral("File"));
  auto *smallContent = new QLabel(QStringLiteral("Small preview"), &small);
  smallContent->setAutoFillBackground(true);
  QPalette smallPalette = smallContent->palette();
  smallPalette.setColor(QPalette::Window, CommonUi::themeColor(CommonUi::ColorRole::Surface));
  smallContent->setPalette(smallPalette);
  small.setCentralWidget(smallContent);
  const QMargins smallMargins = small.contentsMargins();
  small.show();
  QVERIFY(QTest::qWaitForWindowExposed(&small));
  // The frame's margin and the bar are added around the size the app asked for.
  QCOMPARE(small.size(), QSize(290, 204));
  QVERIFY(small.testAttribute(Qt::WA_TranslucentBackground));
  QTest::mouseMove(&small, QPoint(small.width() / 2, small.height() - 8));
  QCoreApplication::processEvents();
  QWidget *titleBar = small.findChild<QWidget *>(QStringLiteral("commonUiClientTitleBar"));
  QVERIFY(titleBar);
  QWidget *chromeHost = small.findChild<QWidget *>(QStringLiteral("commonUiClientChromeHost"));
  QVERIFY(chromeHost);
  // The frame floats inside the window, and the content is inset with it.
  const int frameMargin = chromeHost->geometry().left();
  QVERIFY(frameMargin > 0);
  QCOMPARE(chromeHost->geometry().top(), frameMargin);
  QCOMPARE(chromeHost->geometry().width(), small.width() - 2 * frameMargin);
  QCOMPARE(titleBar->geometry(), QRect(0, 0, chromeHost->width(), 24));
  QCOMPARE(small.contentsMargins(),
           smallMargins + QMargins(frameMargin, frameMargin, frameMargin, frameMargin));
  QCOMPARE(small.centralWidget()->size(), smallContentSize);
  QVERIFY(small.centralWidget()->geometry().top() >= frameMargin + titleBar->height());
  // The bar drags the window. Its edges are the frame's resize strips, which
  // sit above it (common-qt-window-chrome-test owns that contract).
  const QPoint windowPosition = small.pos();
  const QPoint centerPosition(titleBar->width() / 2, titleBar->height() / 2);
  QMouseEvent centerPress(QEvent::MouseButtonPress, QPointF(centerPosition),
                          QPointF(titleBar->mapToGlobal(centerPosition)), Qt::LeftButton,
                          Qt::LeftButton, Qt::NoModifier);
  QCoreApplication::sendEvent(titleBar, &centerPress);
  QMouseEvent centerRelease(QEvent::MouseButtonRelease, QPointF(centerPosition),
                            QPointF(titleBar->mapToGlobal(centerPosition)), Qt::LeftButton,
                            Qt::NoButton, Qt::NoModifier);
  QCoreApplication::sendEvent(titleBar, &centerRelease);
  QCOMPARE(small.pos(), windowPosition);
  QCOMPARE(titleBar->cursor().shape(), Qt::ArrowCursor);
  const auto buttons = titleBar->findChildren<QToolButton *>();
  QCOMPARE(buttons.size(), 3);
  // Each mark stays 16 px wide and full height, padded by the title bar's own
  // 8 px on both sides. The highlight fills that padding, so the marks keep
  // even 16 px gaps while the hover band itself stays unbroken.
  QCOMPARE(buttons.at(0)->size(), QSize(32, 24));
  QCOMPARE(buttons.at(1)->size(), QSize(32, 24));
  QCOMPARE(buttons.at(2)->size(), QSize(32, 24));
  QCOMPARE(buttons.at(1)->geometry().left() - buttons.at(0)->geometry().right() - 1, 0);
  QCOMPARE(buttons.at(2)->geometry().left() - buttons.at(1)->geometry().right() - 1, 0);
  QCOMPARE(buttons.at(0)->parentWidget()->geometry().right(), titleBar->width() - 1);
  const QImage smallImage = small.grab().toImage();
  QVERIFY(shadowWrapsFrame(smallImage, frameMargin));
  QCOMPARE(smallImage.pixelColor(frameMargin + 1, frameMargin + 10).alpha(), 255);
  QCOMPARE(smallImage.pixelColor(smallImage.width() - frameMargin - 1, frameMargin + 10).alpha(),
           255);
  QCOMPARE(smallImage.pixelColor(0, 0).alpha(), 0);
  QCOMPARE(smallImage.pixelColor(smallImage.width() - 1, 0).alpha(), 0);
  QCOMPARE(smallImage.pixelColor(0, smallImage.height() - 1).alpha(), 0);
  QCOMPARE(smallImage.pixelColor(smallImage.width() - 1, smallImage.height() - 1).alpha(), 0);
  QCOMPARE(smallImage.pixelColor(smallImage.width() / 2,
                                 smallImage.height() - frameMargin - 2)
               .alpha(),
           255);
  compareSnapshot(QStringLiteral("client-chrome-small-window"), smallImage);
  QCursor::setPos(buttons.at(2)->mapToGlobal(buttons.at(2)->rect().center()));
  QEvent closeEnter(QEvent::Enter);
  QCoreApplication::sendEvent(buttons.at(2), &closeEnter);
  QCoreApplication::processEvents();
  const QImage closeHoverImage = small.grab().toImage();
  const QPoint closePosition = buttons.at(2)->mapTo(&small, QPoint(0, 0));
  // The hover fill covers the whole cell, padding included, so the three
  // highlights meet in one unbroken band; close turns the danger accent with a
  // white mark, and its fill reaches the frame edge and rounds with its corner.
  // Every mark, close included, is centred by the same 8 px padding on both
  // sides.
  for (const QPoint &point : {QPoint(0, 12), QPoint(4, 4), QPoint(16, 4), QPoint(31, 12)}) {
    QCOMPARE(closeHoverImage.pixelColor(closePosition + point),
             CommonUi::themeColor(CommonUi::ColorRole::Error));
  }
  QCOMPARE(closeHoverImage.pixelColor(closePosition + QPoint(13, 9)), QColor(Qt::white));
  compareSnapshot(QStringLiteral("client-chrome-close-hover"), closeHoverImage);
  small.close();
  smallReference.close();

  QDialog dialogReference;
  CommonUi::disableThemedWindowChrome(&dialogReference);
  dialogReference.setWindowTitle(QStringLiteral("Settings"));
  dialogReference.resize(360, 220);
  auto *referenceLayout = new QVBoxLayout(&dialogReference);
  auto *referenceContent = new QLabel(QStringLiteral("Dialog content"), &dialogReference);
  referenceLayout->setContentsMargins(9, 8, 9, 10);
  referenceLayout->setSpacing(0);
  referenceContent->setAutoFillBackground(true);
  QPalette dialogPalette = referenceContent->palette();
  dialogPalette.setColor(QPalette::Window, CommonUi::themeColor(CommonUi::ColorRole::Surface));
  referenceContent->setPalette(dialogPalette);
  referenceLayout->addWidget(referenceContent);
  dialogReference.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialogReference));
  const QSize dialogContentSize = referenceContent->size();

  QDialog dialog;
  dialog.setWindowTitle(QStringLiteral("Settings"));
  dialog.resize(360, 220);
  auto *dialogLayout = new QVBoxLayout(&dialog);
  auto *dialogContent = new QLabel(QStringLiteral("Dialog content"), &dialog);
  dialogLayout->setContentsMargins(9, 8, 9, 10);
  dialogLayout->setSpacing(0);
  dialogContent->setAutoFillBackground(true);
  dialogContent->setPalette(dialogPalette);
  dialogLayout->addWidget(dialogContent);
  const QMargins dialogMargins = dialog.contentsMargins();
  dialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));
  QCOMPARE(dialog.size(), QSize(390, 274));
  QVERIFY(dialog.testAttribute(Qt::WA_TranslucentBackground));
  QVERIFY(dialog.testAttribute(Qt::WA_NoSystemBackground));
  QVERIFY(!dialog.testAttribute(Qt::WA_OpaquePaintEvent));
  QVERIFY(!dialog.testAttribute(Qt::WA_StyledBackground));
  QVERIFY(!dialog.autoFillBackground());
  QTest::mouseMove(&dialog, QPoint(dialog.width() / 2, dialog.height() - 8));
  QCoreApplication::processEvents();
  QWidget *dialogTitleBar = dialog.findChild<QWidget *>(QStringLiteral("commonUiClientTitleBar"));
  QVERIFY(dialogTitleBar);
  const int dialogMargin = dialogTitleBar->geometry().left();
  QVERIFY(dialogMargin > 0);
  QCOMPARE(dialogTitleBar->geometry(),
           QRect(dialogMargin, dialogMargin, dialog.width() - 2 * dialogMargin, 24));
  // The top margin carries the title bar above the dialog's own content.
  QCOMPARE(dialog.contentsMargins(),
           dialogMargins
               + QMargins(dialogMargin, dialogMargin + 24, dialogMargin, dialogMargin));
  QCOMPARE(dialogContent->size(), dialogContentSize);
  const QImage dialogImage = dialog.grab().toImage();
  QVERIFY(shadowWrapsFrame(dialogImage, dialogMargin));
  // The frame corners must remain translucent, including the shadow beneath
  // them, rather than exposing an opaque rectangular background.
  QVERIFY(dialogImage.pixelColor(dialogMargin, dialogMargin).alpha() < 255);
  QVERIFY(dialogImage.pixelColor(dialogImage.width() - dialogMargin - 1,
                                 dialogMargin).alpha() < 255);
  QVERIFY(dialogImage.pixelColor(dialogMargin,
                                 dialogImage.height() - dialogMargin - 1).alpha() < 255);
  QVERIFY(dialogImage.pixelColor(dialogImage.width() - dialogMargin - 1,
                                 dialogImage.height() - dialogMargin - 1).alpha() < 255);
  QCOMPARE(dialogContent->geometry().left(), 9 + dialogMargin);
  QCOMPARE(dialogContent->geometry().top(), 32 + dialogMargin);
  QCOMPARE(dialogImage.pixelColor(0, 0).alpha(), 0);
  QCOMPARE(dialogImage.pixelColor(dialogImage.width() - 1, 0).alpha(), 0);
  QCOMPARE(dialogImage.pixelColor(0, dialogImage.height() - 1).alpha(), 0);
  QCOMPARE(dialogImage.pixelColor(dialogImage.width() - 1, dialogImage.height() - 1).alpha(), 0);
  QCOMPARE(dialogImage.pixelColor(dialogImage.width() / 2,
                                  dialogImage.height() - dialogMargin - 2)
               .alpha(),
           255);
  compareSnapshot(QStringLiteral("client-chrome-dialog"), dialogImage);
  dialog.close();
  dialogReference.close();

  QDialog gridDialog;
  gridDialog.setWindowTitle(QStringLiteral("Message"));
  gridDialog.resize(360, 220);
  auto *gridLayout = new QGridLayout(&gridDialog);
  gridLayout->setContentsMargins(0, 0, 0, 0);
  gridLayout->setSpacing(0);
  auto *gridContent = new QLabel(QStringLiteral("Grid dialog content"), &gridDialog);
  gridContent->setAutoFillBackground(true);
  gridContent->setPalette(dialogPalette);
  gridLayout->addWidget(gridContent, 0, 0, 1, 2);
  gridDialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&gridDialog));
  QCOMPARE(gridDialog.size(), QSize(390, 274));
  QWidget *gridTitleBar = gridDialog.findChild<QWidget *>(QStringLiteral("commonUiClientTitleBar"));
  QVERIFY(gridTitleBar);
  const int gridMargin = gridTitleBar->geometry().left();
  QVERIFY(gridMargin > 0);
  QCOMPARE(gridTitleBar->geometry(),
           QRect(gridMargin, gridMargin, gridDialog.width() - 2 * gridMargin, 24));
  // A grid dialog's rows are left alone: the bar is reserved in the window's
  // margins, so the first row starts below it whatever the layout's margins.
  QCOMPARE(gridContent->geometry().top(), gridMargin + 24);
  QCOMPARE(gridContent->size(), QSize(360, 220));
  QTest::mouseMove(&gridDialog, QPoint(gridDialog.width() / 2, gridDialog.height() - 8));
  QCoreApplication::processEvents();
  const QImage gridDialogImage = gridDialog.grab().toImage();
  QVERIFY(shadowWrapsFrame(gridDialogImage, gridMargin));
  QCOMPARE(gridDialogImage.pixelColor(0, 0).alpha(), 0);
  QCOMPARE(gridDialogImage.pixelColor(gridDialogImage.width() - 1, 0).alpha(), 0);
  QCOMPARE(gridDialogImage.pixelColor(0, gridDialogImage.height() - 1).alpha(), 0);
  QCOMPARE(gridDialogImage.pixelColor(gridDialogImage.width() - 1,
                                      gridDialogImage.height() - 1)
               .alpha(),
           0);
  QCOMPARE(gridDialogImage.pixelColor(gridDialogImage.width() / 2,
                                      gridDialogImage.height() - gridMargin - 2)
               .alpha(),
           255);
  compareSnapshot(QStringLiteral("client-chrome-grid-dialog"), gridDialogImage);
}

// A dialog keeps its own layout margins, so the title bar cannot be a spacer
// inside that layout: on a padded dialog the bar sat over the first row, which
// is where the apps put their tabs and their settings/add buttons.
void StyleSnapshotTest::dialogContentStaysBelowTheTitleBar() {
  QDialog dialog;
  QVBoxLayout *layout = CommonUi::initDialog(&dialog, QStringLiteral("Settings"), 420, 300);
  QHBoxLayout *row = new QHBoxLayout;
  auto *settings = new QPushButton(QStringLiteral("Settings"));
  auto *addTitle = new QPushButton(QStringLiteral("Add title"));
  row->addWidget(settings);
  row->addWidget(addTitle);
  row->addStretch(1);
  layout->addLayout(row);
  layout->addWidget(new QLabel(QStringLiteral("Watch folders are scanned on start.")));
  layout->addStretch(1);

  dialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));
  QApplication::processEvents();

  const auto *titleBar = dialog.findChild<QWidget *>(QStringLiteral("commonUiClientTitleBar"));
  QVERIFY(titleBar);
  // The row sits entirely below the bar, not under its transparent cell.
  QVERIFY(settings->mapTo(&dialog, QPoint(0, 0)).y() > titleBar->geometry().bottom());
  QCOMPARE(settings->mapTo(&dialog, QPoint(0, 0)).y(),
           titleBar->geometry().bottom() + 1 + layout->contentsMargins().top());

  compareSnapshot(QStringLiteral("client-chrome-dialog-padding"), dialog.grab().toImage());
}

// Both public confirmation paths use a plain QDialog so KDE's QMessageBox
// platform helper cannot put a native frame around a second, CommonUI-chromed
// message box.
void StyleSnapshotTest::confirmationDialogsUseCommonUiChrome() {
  const auto captureCancelledDialog = [this](const QString &snapshot,
                                              const QString &cancelObjectName,
                                              const QString &expectedMessage,
                                              const std::function<bool()> &showPrompt) {
    QImage image;
    bool standalone = false;
    bool dismissed = false;
    QStringList problems;
    QObject timerContext;
    QTimer::singleShot(0, &timerContext, [&]() {
      QWidget *modal = QApplication::activeModalWidget();
      auto *dialog = qobject_cast<QDialog *>(modal);
      if (dialog) {
        // QDialog::exec() enters its nested event loop before every deferred
        // polish/layout request has necessarily run. Flush those requests so
        // the capture sees the complete content, not a partially laid-out
        // dialog (which can vary with the platform plugin's event ordering).
        QCoreApplication::sendPostedEvents(nullptr, QEvent::Polish);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
        if (QLayout *layout = dialog->layout()) {
          layout->activate();
        }
        QApplication::processEvents();

        const auto *message = dialog->findChild<QLabel *>(QStringLiteral("messageDialogText"));
        if (!message) {
          problems.append(QStringLiteral("dialog message label is missing"));
        } else {
          if (message->text() != expectedMessage) {
            problems.append(QStringLiteral("dialog message text differs"));
          }
          if (!message->wordWrap()) {
            problems.append(QStringLiteral("dialog message does not wrap"));
          }
          if (expectedMessage.size() > 60 &&
              message->height() <= message->fontMetrics().height()) {
            problems.append(QStringLiteral("long dialog message did not wrap to multiple lines"));
          }
        }
        if (dialog->minimumSize() == dialog->maximumSize()) {
          problems.append(QStringLiteral("dialog has a fixed size"));
        }

        const auto *titleBar =
            dialog->findChild<QWidget *>(QStringLiteral("commonUiClientTitleBar"));
        standalone = !qobject_cast<QMessageBox *>(dialog)
                     && dialog->windowFlags().testFlag(Qt::FramelessWindowHint)
                     && dialog->testAttribute(Qt::WA_TranslucentBackground) && titleBar;
        image = dialog->grab().toImage();
      } else {
        problems.append(QStringLiteral("no active widget dialog was available"));
      }
      if (modal) {
        if (auto *cancel = modal->findChild<QPushButton *>(cancelObjectName)) {
          dismissed = true;
          cancel->click();
        } else {
          problems.append(QStringLiteral("dialog cancel button is missing"));
          if (dialog) {
            dialog->reject();
          } else {
            modal->close();
          }
        }
      }
    });
    QTimer::singleShot(5000, &timerContext, [&]() {
      QWidget *modal = QApplication::activeModalWidget();
      if (!modal) {
        return;
      }
      problems.append(QStringLiteral("modal dialog did not close after cancellation"));
      if (auto *dialog = qobject_cast<QDialog *>(modal)) {
        dialog->reject();
      } else {
        modal->close();
      }
    });

    const bool accepted = showPrompt();
    if (accepted) {
      problems.append(QStringLiteral("cancel button accepted the prompt"));
    }
    if (!dismissed) {
      problems.append(QStringLiteral("dialog was not dismissed through its cancel button"));
    }
    if (!standalone) {
      problems.append(QStringLiteral("dialog did not use CommonUI chrome"));
    }
    if (image.isNull()) {
      problems.append(QStringLiteral("dialog capture is empty"));
    }
    compareSnapshot(snapshot, image);
    return problems;
  };

  QStringList problems = captureCancelledDialog(
      QStringLiteral("ask-confirmation"), QStringLiteral("confirmationNoButton"),
      QStringLiteral("Permanently delete \"archive.zip\"?"), [this]() {
        return CommonUi::askConfirmation(nullptr, QStringLiteral("Delete file"),
                                         QStringLiteral("Permanently delete \"archive.zip\"?"),
                                         QStringLiteral("Delete"), /*destructive=*/true);
      });
  QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QStringLiteral("; "))));
  const QString longConfirmation = QStringLiteral(
      "The entry is deleted entirely. Adding the title again starts from a completely new "
      "watchlist entry.");
  problems = captureCancelledDialog(
      QStringLiteral("confirm-destructive-action"),
      QStringLiteral("confirmActionCancelButton"), longConfirmation, [this, &longConfirmation]() {
        return CommonUi::confirmDestructiveAction(
            nullptr, QStringLiteral("Delete permanently"),
            longConfirmation, QStringLiteral("Delete"));
      });
  QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QStringLiteral("; "))));
}

// Prompter builds its splitters without a parent and places them in the window
// afterwards. The app-wide chrome used to take those transient top-levels for
// windows: its title bar and resize strips became QSplitter panes, so the last
// pane of both splitters was laid out at zero and never appeared.
void StyleSnapshotTest::splitterPanesSurviveTheChrome() {
  QMainWindow window;
  window.setWindowTitle(QStringLiteral("LLM Patch Prompter"));
  window.resize(760, 520);
  auto *page = new QWidget;
  auto *pageLayout = new QVBoxLayout(page);

  auto *columns = new CommonUi::GripSplitter(Qt::Horizontal);
  auto *editor = new QWidget;
  auto *editorLayout = new QVBoxLayout(editor);
  editorLayout->addWidget(new QLabel(QStringLiteral("LLM response JSON")));
  editorLayout->addWidget(new QPlainTextEdit(QStringLiteral("{\"operations\": []}")));
  auto *report = new QWidget;
  auto *reportLayout = new QVBoxLayout(report);
  reportLayout->addWidget(new QLabel(QStringLiteral("Validation and dry run")));
  reportLayout->addWidget(new QPlainTextEdit(QStringLiteral("JSON parsed; schema valid")));
  columns->addWidget(editor);
  columns->addWidget(report);
  columns->setSizes({440, 290});

  auto *content = new CommonUi::GripSplitter(Qt::Vertical);
  auto *table = new QWidget;
  auto *tableLayout = new QVBoxLayout(table);
  tableLayout->addWidget(new QLabel(QStringLiteral("Editable paths")));
  tableLayout->addWidget(new QTableWidget(2, 2));
  content->addWidget(columns);
  content->addWidget(table);
  content->setSizes({320, 180});

  pageLayout->addWidget(content);
  window.setCentralWidget(page);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));
  QApplication::processEvents();

  QCOMPARE(columns->sizes().size(), 2);
  QCOMPARE(content->sizes().size(), 2);
  for (const auto *splitter : {columns, content}) {
    QVERIFY2(splitter->sizes().value(0) > 0 && splitter->sizes().value(1) > 0,
             qPrintable(QStringLiteral("panes: %1, %2")
                            .arg(splitter->sizes().value(0))
                            .arg(splitter->sizes().value(1))));
  }
  QVERIFY(report->width() > 0);
  QVERIFY(table->height() > 0);
  // The pane that vanished was also the one with the title bar inside it.
  QVERIFY(report->findChild<QWidget *>(QStringLiteral("commonUiClientTitleBar")) == nullptr);
  // The title bar takes its height from the window, not from the first row.
  const auto *titleBar = window.findChild<QWidget *>(QStringLiteral("commonUiClientTitleBar"));
  QVERIFY(titleBar);
  QVERIFY(window.centralWidget()->mapTo(&window, QPoint(0, 0)).y()
          >= titleBar->mapTo(&window, QPoint(0, 0)).y() + titleBar->height());

  compareSnapshot(QStringLiteral("splitter-panes-under-chrome"), window.grab().toImage());
}

QTEST_MAIN(StyleSnapshotTest)
#include "style_snapshot_test.moc"
