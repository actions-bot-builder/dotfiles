// Per-component references for the QML and Slint ports of the style.
//
// The gallery snapshots photograph whole pages, so a pixel budget there is
// dominated by layout: two pages that place the same button 40px apart differ
// in more pixels than they share. This suite photographs one control at a time
// on its own canvas and publishes each item's exact size in `items.txt`, so
// `common-qt-qml/tests/item_snapshot_test.py` can draw the same control at the
// same geometry and be compared item by item, at 1%. The experimental Slint
// port reads the same manifest from its own test, outside `make test`.
//
// The images are the C++ widget's own paint, so they are also the regression
// gate for the shared style: an item that moves here without moving in the two
// ports fails both.
#include <common-qt/badge_button.h>
#include <common-qt/compact_line_edit.h>
#include <common-qt/confirm_button.h>
#include <common-qt/error_toast.h>
#include <common-qt/footer_panel.h>
#include <common-qt/inset_panel.h>
#include <common-qt/meter_bar.h>
#include <common-qt/proxy_style.h>
#include <common-qt/search_bar.h>
#include <common-qt/score_badge.h>
#include <common-qt/search_filter_header.h>
#include <common-qt/small_button.h>
#include <common-qt/splitter.h>
#include <common-qt/tag_chip_editor.h>
#include <common-qt/tab_widget.h>
#include <common-qt/theme.h>
#include <common-qt/waveform_bar.h>

#include <QApplication>
#include <QEvent>
#include <QCursor>
#include <QCheckBox>
#include <QCommandLinkButton>
#include <QComboBox>
#include <QDir>
#include <QFileInfo>
#include <QFontDatabase>
#include <QGroupBox>
#include <QDoubleSpinBox>
#include <QImage>
#include <QKeySequence>
#include <QLabel>
#include <QLCDNumber>
#include <QLineEdit>
#include <QKeySequenceEdit>
#include <QPainter>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollBar>
#include <QSlider>
#include <QSpinBox>
#include <QTabBar>
#include <QTimeEdit>
#include <QTime>
#include <QTest>
#include <QTemporaryDir>
#include <QVBoxLayout>

#include <functional>
#include <memory>
#include <vector>

namespace {

/// A cross-language render cannot be pixel-exact, so a channel that moves by
/// more than this counts as a differing pixel. The item budget below is what
/// makes the comparison a parity gate rather than a noise test.
constexpr int kChannelTolerance = 12;
constexpr int kBudgetPercent = 1;
/// Small items need a floor: a 66x18 badge is 1188 pixels, and 1% of that is
/// eleven pixels, less than one antialiased corner.
constexpr int kMinimumBudget = 24;

/// One configured control, at the size the ports have to draw it.
struct Item {
  QString id;
  QSize size;
  std::function<QWidget *()> build;
};

/// Sends the pointer away from the control and everything inside it, so no
/// sub-control starts out hovered.
void sendLeave(QWidget *widget) {
  QEvent leave(QEvent::Leave);
  QApplication::sendEvent(widget, &leave);
  for (QWidget *child : widget->findChildren<QWidget *>()) {
    QApplication::sendEvent(child, &leave);
  }
}

QString itemsDirectory() {
#ifdef STYLE_DEBUGGER_SNAPSHOT_DIR
  return QStringLiteral(STYLE_DEBUGGER_SNAPSHOT_DIR) + QStringLiteral("/items");
#else
  return QDir(QFileInfo(QString::fromUtf8(__FILE__)).absolutePath())
      .filePath(QStringLiteral("../../tests/snapshots/style-debugger/items"));
#endif
}

int channelDifference(QRgb lhs, QRgb rhs) {
  return std::max({std::abs(qRed(lhs) - qRed(rhs)), std::abs(qGreen(lhs) - qGreen(rhs)),
                   std::abs(qBlue(lhs) - qBlue(rhs)), std::abs(qAlpha(lhs) - qAlpha(rhs))});
}

int differingPixels(const QImage &actual, const QImage &expected) {
  int differing = 0;
  for (int y = 0; y < actual.height(); ++y) {
    const auto *actualRow = reinterpret_cast<const QRgb *>(actual.constScanLine(y));
    const auto *expectedRow = reinterpret_cast<const QRgb *>(expected.constScanLine(y));
    for (int x = 0; x < actual.width(); ++x) {
      if (channelDifference(actualRow[x], expectedRow[x]) > kChannelTolerance) {
        ++differing;
      }
    }
  }
  return differing;
}

QString saveFailureArtifacts(const QString &itemId, const QImage &actual, const QImage &expected) {
  QString name = itemId;
  name.replace(QLatin1Char('/'), QLatin1Char('-'));
  QTemporaryDir output(QDir::current().filePath(
      QStringLiteral("commonui-item-snapshot-%1-XXXXXX").arg(name)));
  if (!output.isValid() || !actual.save(output.filePath(QStringLiteral("actual.png")))) {
    return QStringLiteral("could not save actual image");
  }
  output.setAutoRemove(false);
  if (!expected.isNull() && !expected.save(output.filePath(QStringLiteral("expected.png")))) {
    return QStringLiteral("could not save expected image");
  }
  return output.path();
}

QPushButton *variantButton(const QString &text,
                           std::optional<CommonUi::StyleVariant> variant = std::nullopt) {
  auto *button = new QPushButton(text);
  if (variant) {
    CommonUi::setStyleVariant(button, *variant);
  }
  return button;
}

/// Every item the QML and Slint galleries have to reproduce. The sizes are
/// literal so both ports can pin them without measuring Qt.
std::vector<Item> itemTable() {
  std::vector<Item> items;
  const auto add = [&items](const char *id, int width, int height,
                            std::function<QWidget *()> build) {
    items.push_back({QString::fromLatin1(id), QSize(width, height), std::move(build)});
  };

  // Buttons: the variants differ only in fill and ink, which is exactly what a
  // port can get wrong while looking plausible.
  add("button/default", 110, 26, [] { return variantButton(QStringLiteral("Default")); });
  add("button/primary", 110, 26,
      [] { return variantButton(QStringLiteral("Primary"), CommonUi::StyleVariant::Primary); });
  add("button/accent", 104, 26,
      [] { return variantButton(QStringLiteral("Accent"), CommonUi::StyleVariant::Accent); });
  add("button/success", 104, 26,
      [] { return variantButton(QStringLiteral("Success"), CommonUi::StyleVariant::Success); });
  add("button/danger", 100, 26,
      [] { return variantButton(QStringLiteral("Danger"), CommonUi::StyleVariant::Danger); });
  add("button/muted", 96, 26,
      [] { return variantButton(QStringLiteral("Muted"), CommonUi::StyleVariant::Muted); });
  add("button/flat", 80, 26,
      [] { return variantButton(QStringLiteral("Flat"), CommonUi::StyleVariant::Flat); });
  add("button/checked", 100, 26, [] {
    auto *button = variantButton(QStringLiteral("Pinned"));
    button->setCheckable(true);
    button->setChecked(true);
    return button;
  });
  add("button/disabled", 100, 26, [] {
    auto *button = variantButton(QStringLiteral("Disabled"));
    button->setEnabled(false);
    return button;
  });
  add("button/compact", 80, 24,
      [] { return new CommonUi::SmallButton(QStringLiteral("Compact")); });
  add("button/changed", 80, 24, [] {
    auto *button = new CommonUi::BadgeButton(QStringLiteral("Changed"));
    button->setChangesPending(true);
    return button;
  });

  // Inputs: rest, placeholder, error and disabled, plus the dense variant.
  add("text-field/filled", 200, 26,
      [] { return new QLineEdit(QStringLiteral("A fresh episode")); });
  add("text-field/placeholder", 200, 26, [] {
    auto *edit = new QLineEdit;
    edit->setPlaceholderText(QStringLiteral("Search titles…"));
    return edit;
  });
  add("text-field/error", 200, 26, [] {
    auto *edit = new QLineEdit(QStringLiteral("not a path"));
    CommonUi::setValidationError(edit);
    return edit;
  });
  add("text-field/disabled", 200, 26, [] {
    auto *edit = new QLineEdit(QStringLiteral("Disabled"));
    edit->setEnabled(false);
    return edit;
  });
  add("text-field/compact", 160, 24,
      [] { return new CommonUi::CompactLineEdit(QStringLiteral("compact")); });

  // SearchBar adds the built-in clear affordance and paints query grammar
  // prefixes without changing the SearchLineEdit's compact metrics.
  add("search-field/rest", 200, 26, [] {
    auto *search = new CommonUi::SearchBar;
    search->setPlaceholderText(QStringLiteral("Search titles…"));
    search->setGrammarPrefixes({QStringLiteral("tag:"), QStringLiteral("year:")});
    return search;
  });
  add("search-field/filled", 200, 26, [] {
    auto *search = new CommonUi::SearchBar;
    search->setText(QStringLiteral("tag:comfort expanse"));
    search->setGrammarPrefixes({QStringLiteral("tag:"), QStringLiteral("year:")});
    return search;
  });
  add("search-field/compact", 160, 24, [] {
    auto *search = new CommonUi::SearchBar;
    CommonUi::setCompact(search);
    search->setPlaceholderText(QStringLiteral("Filter processes"));
    return search;
  });
  add("search-filter-header/basic", 420, 58, [] {
    auto *header = new CommonUi::SearchFilterHeader;
    header->setSearchPlaceholder(QStringLiteral("Filter entries"));
    header->addOptionCheckbox(QStringLiteral("Shows"));
    header->addOptionCheckbox(QStringLiteral("Movies"), false);
    header->setStatusText(QStringLiteral("3 of 128 entries"));
    return header;
  });

  add("confirm-button/rest", 150, 24, [] {
    auto *button = new CommonUi::ConfirmButton(QStringLiteral("Delete"),
                                               QStringLiteral("Confirm delete?"), 0);
    return button;
  });
  add("confirm-button/confirming", 150, 24, [] {
    auto *button = new CommonUi::ConfirmButton(QStringLiteral("Delete"),
                                               QStringLiteral("Confirm delete?"), 0);
    button->click();
    return button;
  });

  // Choice controls: the 16px box and the 18px disc on their surfaces.
  add("checkbox/unchecked", 110, 26, [] { return new QCheckBox(QStringLiteral("Unchecked")); });
  add("checkbox/checked", 110, 26, [] {
    auto *box = new QCheckBox(QStringLiteral("Checked"));
    box->setChecked(true);
    return box;
  });
  add("checkbox/partial", 110, 26, [] {
    auto *box = new QCheckBox(QStringLiteral("Partial"));
    box->setTristate(true);
    box->setCheckState(Qt::PartiallyChecked);
    return box;
  });
  add("checkbox/disabled", 110, 26, [] {
    auto *box = new QCheckBox(QStringLiteral("Disabled"));
    box->setChecked(true);
    box->setEnabled(false);
    return box;
  });
  add("radio/unchecked", 100, 26, [] { return new QRadioButton(QStringLiteral("Option A")); });
  add("radio/checked", 100, 26, [] {
    auto *radio = new QRadioButton(QStringLiteral("Option B"));
    radio->setChecked(true);
    return radio;
  });

  add("combo/rest", 160, 26, [] {
    auto *combo = new QComboBox;
    combo->addItems({QStringLiteral("All shows"), QStringLiteral("Still airing")});
    combo->setCurrentIndex(1);
    return combo;
  });
  add("combo/disabled", 160, 26, [] {
    auto *combo = new QComboBox;
    combo->addItem(QStringLiteral("Disabled"));
    combo->setEnabled(false);
    return combo;
  });

  // Values: the spin box's editor panel and its 16px arrow column, and the
  // scroll bar's groove, inset and handle.
  add("spin-box/rest", 120, 26, [] {
    auto *spin = new QSpinBox;
    spin->setRange(0, 100);
    spin->setValue(42);
    return spin;
  });
  add("spin-box/decimal", 120, 26, [] {
    auto *spin = new QDoubleSpinBox;
    spin->setRange(-10.0, 10.0);
    spin->setDecimals(2);
    spin->setSingleStep(0.25);
    spin->setValue(1.25);
    return spin;
  });
  add("time-edit/rest", 120, 26, [] {
    auto *edit = new QTimeEdit(QTime(15, 41));
    return edit;
  });
  add("scrollbar/vertical", 12, 160, [] {
    auto *bar = new QScrollBar(Qt::Vertical);
    bar->setRange(0, 100);
    bar->setPageStep(30);
    bar->setValue(30);
    return bar;
  });

  add("slider/horizontal", 160, 24, [] {
    auto *slider = new QSlider(Qt::Horizontal);
    slider->setRange(0, 100);
    slider->setValue(40);
    return slider;
  });

  add("meter/bar", 160, 8, [] {
    auto *meter = new CommonUi::MeterBar;
    meter->setRange(0, 100);
    meter->setValue(68);
    return meter;
  });

  add("lcd-number/rest", 80, 28, [] {
    auto *display = new QLCDNumber;
    display->setSegmentStyle(QLCDNumber::Flat);
    display->display(65);
    return display;
  });

  add("command-link/rest", 320, 64, [] {
    return new QCommandLinkButton(QStringLiteral("Command Link Button"),
                                  QStringLiteral("Action description text below title"));
  });
  add("key-sequence-edit/rest", 220, 26, [] {
    return new QKeySequenceEdit(QKeySequence(QStringLiteral("Ctrl+Shift+X")));
  });

  add("splitter/horizontal-handle", 320, 88, [] {
    auto *splitter = new CommonUi::GripSplitter(Qt::Horizontal);
    splitter->addWidget(new QWidget);
    splitter->addWidget(new QWidget);
    splitter->setSizes({155, 155});
    return splitter;
  });
  add("splitter/vertical-handle", 320, 88, [] {
    auto *splitter = new CommonUi::GripSplitter(Qt::Vertical);
    splitter->addWidget(new QWidget);
    splitter->addWidget(new QWidget);
    splitter->setSizes({39, 39});
    return splitter;
  });

  add("tag-chip/comfort", 180, 24, [] {
    auto *editor = new CommonUi::TagChipEditor;
    editor->setEditable(false);
    editor->setTags({QStringLiteral("comfort")});
    return editor;
  });
  add("tag-chip/active", 260, 24, [] {
    auto *editor = new CommonUi::TagChipEditor;
    editor->setAllowCustomTags(true);
    editor->setTags({QStringLiteral("active"), QStringLiteral("comfort")});
    return editor;
  });

  add("waveform/bar-slice", 320, 76, [] {
    auto *waveform = new CommonUi::WaveformBar;
    waveform->setDuration(1000);
    waveform->setPosition(430);
    waveform->setLoopPoints(240, 760);
    return waveform;
  });

  add("score-badge/high", 66, 18, [] {
    auto *badge = new CommonUi::ScoreBadge;
    badge->setScore(8.7, QStringLiteral("8.7"));
    return badge;
  });

  // Surfaces: a tag badge, a toast and the footer strip. These are the
  // compound controls - a card, a strip with a divider and a button - where a
  // port most easily lands on a plausible but different stack.
  add("badge/tag", 76, 20, [] {
    auto *badge = CommonUi::createTagBadge(QStringLiteral("comfort"));
    badge->setFixedSize(76, 20);
    return badge;
  });

  add("toast/error", 340, 64, [] {
    CommonUi::ApiErrorInfo error;
    error.httpStatus = 503;
    error.endpoint = QStringLiteral("/api/items");
    error.method = QStringLiteral("GET");
    error.errorCode = QStringLiteral("unavailable");
    error.message = QStringLiteral("The service is not responding.");
    return new CommonUi::ErrorToast(error);
  });

  add("footer/panel", 320, 24, [] {
    auto *panel = new CommonUi::FooterPanel;
    auto *status = new QLabel(QStringLiteral("Media"), panel);
    CommonUi::setTextStyle(status, CommonUi::TextStyles::Muted);
    panel->leftLayout()->addWidget(status);
    panel->addLeftDivider();
    auto *review = new CommonUi::SmallButton(QStringLiteral("Review"), panel);
    CommonUi::setStyleVariant(review, CommonUi::StyleVariant::Flat);
    review->setFixedSize(60, 24);
    panel->rightLayout()->addWidget(review);
    return panel;
  });

  add("inset-panel/status-divider", 320, 24, [] {
    auto *panel = new CommonUi::InsetPanel;
    panel->contentLayout()->addWidget(new QLabel(QStringLiteral("3 peers"), panel), 0,
                                      Qt::AlignVCenter);
    panel->addDivider();
    return panel;
  });

  // A pane tab bar: the selected tab opens into the page under it.
  add("tab-bar/pane", 300, 40, [] {
    auto *bar = new CommonUi::TabBar;
    bar->addTab(QStringLiteral("Details"));
    bar->addTab(QStringLiteral("Episodes"));
    bar->addTab(QStringLiteral("Availability"));
    bar->setCurrentIndex(1);
    return bar;
  });

  add("group-box/frame", 260, 88, [] {
    auto *box = new QGroupBox(QStringLiteral("Group"));
    // Explicit geometry rather than a layout: a layout would place the field
    // below the title band *plus* its margin, and the ports pin the row at a
    // round 12px inset under the band.
    auto *edit = new QLineEdit(QStringLiteral("Inside a group"), box);
    edit->setGeometry(QRect(12, 24, 236, 26));
    return box;
  });

  return items;
}

} // namespace

/// Offscreen captures of single controls, one image and one size per item.
class ComponentItemsSnapshotTest : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void referencesMatchTheStyle();

private:
  QImage render(const Item &item) const;

  bool m_update = false;
};

void ComponentItemsSnapshotTest::initTestCase() {
  QLocale::setDefault(QLocale::c());
  const QString family = QStringLiteral("Atkinson Hyperlegible Next");
  for (const QString &weight : {QStringLiteral("Regular"), QStringLiteral("Bold")}) {
    const QString path = QDir(QStringLiteral(STYLE_DEBUGGER_SNAPSHOT_FONT_DIR))
                             .filePath(QStringLiteral("AtkinsonHyperlegibleNext-%1.ttf").arg(weight));
    const int id = QFontDatabase::addApplicationFont(path);
    QVERIFY2(QFontDatabase::applicationFontFamilies(id).contains(family), qPrintable(path));
  }
  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
  CommonUi::setUiScaleFactor(1.0);
  CommonUi::applyTheme(qApp);
  QVERIFY(qobject_cast<CommonUi::ProxyStyle *>(qApp->style()));

  // One text rasterizer for the ports: subpixel antialiasing is a display
  // preference and would make the reference depend on this machine.
  // The theme's base size, not the desktop's: the references have to be the
  // same on every machine, and the ports set their font from the same token.
  QFont font = QApplication::font();
  font.setFamily(family);
  font.setPixelSize(CommonUi::currentThemeConfig().baseFontPx);
  font.setStyleStrategy(
      QFont::StyleStrategy(QFont::PreferAntialias | QFont::NoSubpixelAntialias));
  QApplication::setFont(font);

  // QTabBar asks the style for `State_MouseOver` from the *global* cursor
  // position, and the offscreen pointer starts at the top-left corner, over the
  // first tab. Park it well away from the canvases so every reference is
  // painted at rest, which is how the ports draw a control nobody points at.
  QCursor::setPos(4096, 4096);

  m_update = qEnvironmentVariableIsSet("STYLE_DEBUGGER_UPDATE_ITEMS");
}

QImage ComponentItemsSnapshotTest::render(const Item &item) const {
  // The control sits on the window background, the way an app frames it, and
  // the canvas is exactly the item's size: a port that draws the same control
  // at the same size lands on the same pixels.
  class Host final : public QWidget {
  protected:
    void paintEvent(QPaintEvent *) override {
      QPainter painter(this);
      painter.fillRect(rect(), CommonUi::themeColor(CommonUi::ColorRole::WindowBackground));
    }
  };

  Host host;
  host.resize(item.size);
  std::unique_ptr<QWidget> widget(item.build());
  if (!widget) {
    return QImage();
  }
  widget->setParent(&host);
  widget->setGeometry(QRect(QPoint(0, 0), item.size));
  if (auto *layout = widget->layout()) {
    layout->activate();
  }
  host.show();
  if (!QTest::qWaitForWindowExposed(&host)) {
    return QImage();
  }
  // A fresh page focuses its first field, and the caret blinks in and out of
  // the capture; the item is about the control's paint, not its focus.
  host.setFocus(Qt::OtherFocusReason);
  // The offscreen pointer starts over the canvas' top-left corner, which puts
  // the first tab under it in the hover state. The references are painted at
  // rest, the way the ports draw a control nobody is pointing at.
  sendLeave(widget.get());
  QApplication::processEvents();
  return host.grab().toImage().convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

void ComponentItemsSnapshotTest::referencesMatchTheStyle() {
  QDir().mkpath(itemsDirectory());
  const std::vector<Item> items = itemTable();
  QStringList manifest;
  QStringList snapshotFailures;

  for (const Item &item : items) {
    manifest.append(QStringLiteral("%1 %2 %3").arg(item.id).arg(item.size.width()).arg(item.size.height()));
    const QImage image = render(item);
    if (image.isNull()) {
      snapshotFailures.append(QStringLiteral("%1 did not render").arg(item.id));
      continue;
    }
    const QString path = itemsDirectory() + QStringLiteral("/%1.png").arg(item.id);
    if (image.size() != item.size) {
      const QImage expected(path);
      snapshotFailures.append(
          QStringLiteral("%1 rendered %2×%3, expected %4×%5. Artifacts: %6")
              .arg(item.id)
              .arg(image.width())
              .arg(image.height())
              .arg(item.size.width())
              .arg(item.size.height())
              .arg(saveFailureArtifacts(item.id, image, expected)));
      continue;
    }

    if (m_update) {
      // The id is a path (`button/primary`), so the reference tree mirrors the
      // gallery's grouping instead of one flat directory of 30 names.
      QDir().mkpath(QFileInfo(path).absolutePath());
      if (!image.save(path, "PNG")) {
        snapshotFailures.append(QStringLiteral("could not write %1").arg(path));
      }
    } else {
      const QImage expected(path);
      if (expected.isNull() || expected.size() != image.size()) {
        snapshotFailures.append(
            QStringLiteral("%1: expected %2×%3, rendered %4×%5. Artifacts: %6")
                .arg(path)
                .arg(expected.width())
                .arg(expected.height())
                .arg(image.width())
                .arg(image.height())
                .arg(saveFailureArtifacts(item.id, image, expected)));
        continue;
      }
      const int differing = differingPixels(image, expected);
      const int budget = std::max(kMinimumBudget, image.width() * image.height() * kBudgetPercent / 100);
      if (differing > budget) {
        snapshotFailures.append(
            QStringLiteral("%1 differs in %2 of %3 pixels (budget %4). Artifacts: %5")
                .arg(item.id)
                .arg(differing)
                .arg(image.width() * image.height())
                .arg(budget)
                .arg(saveFailureArtifacts(item.id, image, expected)));
      }
    }
  }

  const QString manifestPath = itemsDirectory() + QStringLiteral("/items.txt");
  QFile manifestFile(manifestPath);
  QVERIFY2(manifestFile.open(m_update ? (QIODevice::ReadWrite | QIODevice::Truncate)
                                      : QIODevice::ReadOnly),
           qPrintable(manifestPath));
  if (m_update) {
    manifestFile.write((manifest.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8());
    manifestFile.close();
  } else {
    const QStringList committed =
        QString::fromUtf8(manifestFile.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    QCOMPARE(committed, manifest);
  }
  QVERIFY2(snapshotFailures.isEmpty(), qPrintable(snapshotFailures.join(QLatin1Char('\n'))));
}

QTEST_MAIN(ComponentItemsSnapshotTest)
#include "component_items_snapshot_test.moc"
