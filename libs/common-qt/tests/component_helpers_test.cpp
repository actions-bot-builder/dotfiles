#include <common-qt/deletable_item_controller.h>
#include <common-qt/image_utils.h>
#include <common-qt/search_highlighter.h>
#include <common-qt/inline_label_edit.h>
#include <common-qt/item_editor_guard.h>
#include <common-qt/combo_box_delegate.h>
#include <common-qt/panel_focus_controller.h>
#include <common-qt/pending_network_tracker.h>
#include <common-qt/selection_keeper.h>
#include <common-qt/tag_chip_editor.h>
#include <common-qt/tag_popup.h>
#include <common-qt/shortcut_map.h>
#include <common-qt/shutdown_signal_watcher.h>
#include <common-qt/standard_list_item_delegate.h>
#include <common-qt/text_utils.h>
#include <common-qt/theme.h>

#include "mock_http_server.h"

#include <common-qt/widgets.h>
#include <QImage>
#include <QLineEdit>
#include <QNetworkAccessManager>
#include <QPainter>
#include <QSignalSpy>
#include <QScreen>
#include <QStandardItemModel>
#include <QStringListModel>
#include <QWindow>
#include <QtTest>
#include <csignal>

class ComponentHelpersTest : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();

  void stripsHtml();
  void elidesAtTheLastFittingGrapheme();
  void formatsCompactCounts();
  void formatsCompactSizes();
  void formatsClockSeconds();
  void buildsSearchKeys();
  void matchesNamesAgainstTitles();
  void findsAndDrawsHighlightSpans();
  void highlightsRegexAndCaseSensitiveTerms();
  void searchHighlighterParsesAndSplitsFields();
  void standardListDelegateHighlightsSearchTerms();
  void listRowArtworkKeepsALightOutline();

  void cropsSquareFromCenter();
  void readsScaledImage();

  void inlineEditCommitsOnReturn();
  void inlineEditCancelsOnEscape();
  void inlineEditCommitsOnOutsideClick();
  void inlineEditClickInsideKeepsEditing();

  void itemEditorGuardDoesNotStealFocus();
  void itemEditorGuardInstallsOnlyOncePerView();
  void itemEditorGuardClosesPopupEditorOnFirstOutsideClick();
  void itemEditorGuardLetsComboPopupChooseAValue();

  void selectionKeeperRestoresKey();
  void selectionKeeperRewiresWhenViewModelChanges();
  void tagSuggestionPopupStaysOnScreen();

  void shortcutMapReplacesAndDescribes();
  void shortcutMapClicksCheckableButton();

  void deletableControllerQueuesRestoreBehindDelete();
  void deletableControllerIgnoresCompletionAfterDestruction();
  void deletableControllerHandlesDestroyedToastHost();

  void focusControllerTabsThroughPanels();
  void focusControllerTabsThroughPanelsWithoutSearch();
  void focusControllerTypesIntoSearch();
  void focusControllerActivatesPanels();

  void pendingNetworkTrackerWaitsForAllRunningRequests();
  void shutdownSignalWatcherForwardsTerminationSignals();
};

void ComponentHelpersTest::initTestCase() {
  qRegisterMetaType<QAbstractItemView *>("QAbstractItemView*");
}

void ComponentHelpersTest::stripsHtml() {
  QCOMPARE(CommonUi::Text::stripHtml(QStringLiteral("<b>Plain</b> &amp; simple")),
           QStringLiteral("Plain & simple"));
  QCOMPARE(CommonUi::Text::stripHtml(QStringLiteral("  no markup  ")),
           QStringLiteral("no markup"));
  QCOMPARE(CommonUi::Text::stripHtml(QString()), QString());
}

void ComponentHelpersTest::elidesAtTheLastFittingGrapheme() {
  QFont font;
  font.setPointSize(12);
  const QFontMetricsF metrics(font);
  const QString graphemeText = QStringLiteral("DJ Anemia;DVRKLXGHT");
  const QString graphemeExpected = QStringLiteral("DJ Anemia;…");
  QCOMPARE(CommonUi::Text::elideRight(
               graphemeText, font, qCeil(metrics.horizontalAdvance(graphemeExpected))),
           graphemeExpected);

  const QString text = QStringLiteral("string loooongstring");
  const QString expected = QStringLiteral("string lo…");
  const int width = qCeil(metrics.horizontalAdvance(expected));

  QCOMPARE(CommonUi::Text::elideRight(text, font, width), expected);
  QCOMPARE(CommonUi::Text::elideRight(QStringLiteral("wiv"), font, 200),
           QStringLiteral("wiv"));
  QVERIFY(CommonUi::Text::elideRight(text, font, 1).isEmpty());

  const int widthAfterFirstWord =
      qCeil(metrics.horizontalAdvance(QStringLiteral("string …")));
  QCOMPARE(CommonUi::Text::elideRight(text, font, widthAfterFirstWord),
           QStringLiteral("string…"));
}

void ComponentHelpersTest::formatsCompactCounts() {
  QCOMPARE(CommonUi::Text::compactCount(0), QStringLiteral("0"));
  QCOMPARE(CommonUi::Text::compactCount(945), QStringLiteral("945"));
  QCOMPARE(CommonUi::Text::compactCount(1000), QStringLiteral("1K"));
  QCOMPARE(CommonUi::Text::compactCount(13180), QStringLiteral("13K"));
  QCOMPARE(CommonUi::Text::compactCount(999499), QStringLiteral("999K"));
  QCOMPARE(CommonUi::Text::compactCount(999500), QStringLiteral("1M"));
  QCOMPARE(CommonUi::Text::compactCount(1500000), QStringLiteral("2M"));
  // A negative count is no count.
  QCOMPARE(CommonUi::Text::compactCount(-4), QStringLiteral("0"));
}

void ComponentHelpersTest::formatsCompactSizes() {
  QCOMPARE(CommonUi::Text::compactSize(0), QStringLiteral("0 B"));
  QCOMPARE(CommonUi::Text::compactSize(512), QStringLiteral("512 B"));
  QCOMPARE(CommonUi::Text::compactSize(1536), QStringLiteral("1.5 KiB"));
  QCOMPARE(CommonUi::Text::compactSize(5 * 1024 * 1024), QStringLiteral("5.0 MiB"));
  QCOMPARE(CommonUi::Text::compactSize(3LL * 1024 * 1024 * 1024), QStringLiteral("3.00 GiB"));
  // A negative size is no size.
  QCOMPARE(CommonUi::Text::compactSize(-4), QStringLiteral("0 B"));
}

void ComponentHelpersTest::formatsClockSeconds() {
  QCOMPARE(CommonUi::Text::formatClockSeconds(0), QStringLiteral("0:00"));
  QCOMPARE(CommonUi::Text::formatClockSeconds(-3), QStringLiteral("0:00"));
  QCOMPARE(CommonUi::Text::formatClockSeconds(65), QStringLiteral("1:05"));
  QCOMPARE(CommonUi::Text::formatClockSeconds(3599), QStringLiteral("59:59"));
  QCOMPARE(CommonUi::Text::formatClockSeconds(3600), QStringLiteral("1:00:00"));
  QCOMPARE(CommonUi::Text::formatClockSeconds(3725), QStringLiteral("1:02:05"));
}

void ComponentHelpersTest::buildsSearchKeys() {
  QCOMPARE(CommonUi::Text::alphanumericKey(QStringLiteral("The.Show (2024)!")),
           QStringLiteral("theshow2024"));
  QCOMPARE(CommonUi::Text::sanitizedWords(QStringLiteral("Re:Zero -Starting Life-")),
           QStringList({QStringLiteral("re"), QStringLiteral("zero"), QStringLiteral("starting"),
                        QStringLiteral("life")}));
}

void ComponentHelpersTest::matchesNamesAgainstTitles() {
  const QStringList title = {QStringLiteral("show"), QStringLiteral("name")};
  QVERIFY(CommonUi::Text::startsWithTitleWords(QStringLiteral("show name"), title));
  QVERIFY(!CommonUi::Text::startsWithTitleWords(QStringLiteral("other show"), title));
  QVERIFY(CommonUi::Text::nameMatchesTitle(QStringLiteral("Show Name (2024) [1080p]"),
                                           QStringLiteral("Show Name")));
  QVERIFY(!CommonUi::Text::nameMatchesTitle(QStringLiteral("Different"), QStringLiteral("Show Name")));
}

void ComponentHelpersTest::findsAndDrawsHighlightSpans() {
  using CommonUi::Text::HighlightSpan;
  const QString text = QStringLiteral("Example Series N Example");

  QVERIFY(CommonUi::Text::findHighlightSpans(text, QStringList{}).isEmpty());
  QVERIFY(CommonUi::Text::findHighlightSpans(text, {QString(), QStringLiteral(" ")}).isEmpty());
  QVERIFY(CommonUi::Text::findHighlightSpans(QString(), {QStringLiteral("kono")}).isEmpty());
  QVERIFY(CommonUi::Text::findHighlightSpans(text, {QStringLiteral("missing")}).isEmpty());

  // Case-insensitive, every occurrence, and whitespace in the term is ignored.
  const QVector<HighlightSpan> both =
      CommonUi::Text::findHighlightSpans(text, {QStringLiteral(" EXAMPLE ")});
  QCOMPARE(both.size(), 2);
  QCOMPARE(both.at(0), (HighlightSpan{0, 7}));
  QCOMPARE(both.at(1), (HighlightSpan{17, 7}));

  // Separate terms come back sorted by position.
  const QVector<HighlightSpan> ordered =
      CommonUi::Text::findHighlightSpans(QStringLiteral("alpha beta gamma"),
                                         {QStringLiteral("gamma"), QStringLiteral("alpha")});
  QCOMPARE(ordered.size(), 2);
  QCOMPARE(ordered.at(0), (HighlightSpan{0, 5}));
  QCOMPARE(ordered.at(1), (HighlightSpan{11, 5}));

  // Overlapping and adjacent matches are merged into one painted run.
  const QVector<HighlightSpan> merged = CommonUi::Text::findHighlightSpans(
      QStringLiteral("abcabc"), {QStringLiteral("abca"), QStringLiteral("bcab")});
  QCOMPARE(merged.size(), 1);
  QCOMPARE(merged.at(0), (HighlightSpan{0, 5}));

  const auto render = [](const QString &source, const QStringList &terms) {
    QImage image(240, 30, QImage::Format_RGB32);
    image.fill(Qt::white);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.setRenderHint(QPainter::TextAntialiasing, false);
    CommonUi::Text::drawHighlightedText(&painter, QRect(0, 0, 240, 30),
                                        Qt::AlignLeft | Qt::AlignVCenter, source, terms,
                                        QColor(Qt::red));
    return image;
  };

  const auto countPixels = [](const QImage &image, const QColor &wanted) {
    int count = 0;
    for (int y = 0; y < image.height(); ++y) {
      for (int x = 0; x < image.width(); ++x) {
        if (QColor(image.pixel(x, y)) == wanted) {
          ++count;
        }
      }
    }
    return count;
  };

  // The matched run is painted on the default yellow background with black
  // glyphs; the matching term is drawn black, not in the default text colour.
  const QImage highlighted = render(QStringLiteral("kono"), {QStringLiteral("kono")});
  QVERIFY(countPixels(highlighted, QColor(255, 235, 59)) > 0);
  QVERIFY(countPixels(highlighted, QColor(Qt::black)) > 0);
  QCOMPARE(countPixels(highlighted, QColor(Qt::red)), 0);

  // Without a matching term the text keeps its default colour and gains no
  // highlight box.
  const QImage plain = render(QStringLiteral("kono"), {});
  QCOMPARE(countPixels(plain, QColor(255, 235, 59)), 0);
  QVERIFY(countPixels(plain, QColor(Qt::red)) > 0);
}

void ComponentHelpersTest::highlightsRegexAndCaseSensitiveTerms() {
  using CommonUi::Text::HighlightSpan;
  using CommonUi::Text::HighlightTerm;
  const QString text = QStringLiteral("Fix Foo foo FOOBAR");

  const QVector<HighlightSpan> exact =
      CommonUi::Text::findHighlightSpans(text, {HighlightTerm{QStringLiteral("foo"), true, {}}});
  QCOMPARE(exact.size(), 1);
  QCOMPARE(exact.first(), (HighlightSpan{8, 3}));

  HighlightTerm regex;
  regex.regex = QRegularExpression(QStringLiteral("foo\\w*"),
                                   QRegularExpression::CaseInsensitiveOption);
  const QVector<HighlightSpan> regexSpans =
      CommonUi::Text::findHighlightSpans(text, {regex});
  QCOMPARE(regexSpans.size(), 3);
  QCOMPARE(regexSpans.at(0), (HighlightSpan{4, 3}));
  QCOMPARE(regexSpans.at(1), (HighlightSpan{8, 3}));
  QCOMPARE(regexSpans.at(2), (HighlightSpan{12, 6}));
}

void ComponentHelpersTest::searchHighlighterParsesAndSplitsFields() {
  CommonUi::SearchHighlighter highlighter;
  const CommonUi::SearchHighlightSet quoted =
      CommonUi::SearchHighlighter::parsePlainQuery(QStringLiteral("kono \"suba later\" \""));
  QCOMPARE(quoted.terms.size(), 2);
  QCOMPARE(quoted.terms.at(0).text, QStringLiteral("kono"));
  QCOMPARE(quoted.terms.at(1).text, QStringLiteral("suba later"));

  highlighter.setParser([](const QString &query) {
    CommonUi::SearchHighlightSet set;
    for (const QString &token : query.split(QLatin1Char(' '), Qt::SkipEmptyParts)) {
      if (token.startsWith(QLatin1String("notes:"))) {
        set.fields[QStringLiteral("notes")].append({token.mid(6), false, {}});
      } else {
        set.terms.append({token, false, {}});
      }
    }
    set.fields.insert(QStringLiteral("title"), set.terms);
    return set;
  });
  highlighter.setQuery(QStringLiteral("example notes:later"));

  QCOMPARE(highlighter.terms().size(), 1);
  QCOMPARE(highlighter.termsForField(QStringLiteral("title")).size(), 1);
  QCOMPARE(highlighter.termsForField(QStringLiteral("notes")).size(), 1);
  // A field the parser never mentioned falls back to the plain terms.
  QCOMPARE(highlighter.termsForField(QStringLiteral("unknown")).size(), 1);

  const CommonUi::HighlightTerms titleMatches =
      highlighter.matchingTerms(QStringLiteral("title"), QStringLiteral("Example Series N"));
  QCOMPARE(titleMatches.size(), 1);
  QVERIFY(highlighter.matchingTerms(QStringLiteral("notes"), QStringLiteral("Example Series N")).isEmpty());

  // attach() makes the field follow the widget's text.
  QLineEdit edit;
  highlighter.attach(&edit);
  edit.setText(QStringLiteral("example"));
  QCOMPARE(highlighter.query(), QStringLiteral("example"));
  QCOMPARE(highlighter.termsForField(QStringLiteral("title")).size(), 1);
  edit.clear();
  QVERIFY(highlighter.termsForField(QStringLiteral("title")).isEmpty());
}

void ComponentHelpersTest::standardListDelegateHighlightsSearchTerms() {
  QStandardItemModel model(1, 1);
  auto *item = new QStandardItem(QStringLiteral("Example Series N"));
  item->setData(QStringLiteral("later rewatch"), CommonUi::SubtitleRole);
  model.setItem(0, 0, item);

  CommonUi::SearchHighlighter highlighter;
  highlighter.setQuery(QStringLiteral("example later"));
  CommonUi::StandardListItemDelegate delegate;
  delegate.setSearchHighlighter(&highlighter);

  QWidget widget;
  QStyleOptionViewItem option;
  option.initFrom(&widget);
  option.rect = QRect(0, 0, 320, 64);
  option.font = widget.font();

  QImage image(320, 64, QImage::Format_ARGB32);
  image.fill(Qt::transparent);
  QPainter painter(&image);
  delegate.paint(&painter, option, model.index(0, 0));
  painter.end();

  int highlighted = 0;
  for (int y = 0; y < image.height(); ++y) {
    for (int x = 0; x < image.width(); ++x) {
      if (QColor(image.pixel(x, y)) == QColor(255, 235, 59)) {
        ++highlighted;
      }
    }
  }
  QVERIFY(highlighted > 0);

  // No query, no highlight box.
  highlighter.setQuery(QString());
  QImage plain(320, 64, QImage::Format_ARGB32);
  plain.fill(Qt::transparent);
  QPainter plainPainter(&plain);
  delegate.paint(&plainPainter, option, model.index(0, 0));
  plainPainter.end();
  int plainHighlighted = 0;
  for (int y = 0; y < plain.height(); ++y) {
    for (int x = 0; x < plain.width(); ++x) {
      if (QColor(plain.pixel(x, y)) == QColor(255, 235, 59)) {
        ++plainHighlighted;
      }
    }
  }
  QCOMPARE(plainHighlighted, 0);
}

// A thumbnail or colour swatch is artwork, not a fill that happens to end: the
// row keeps a light hairline around it so it reads as an object on the row.
// (cliphist's delegate asks for the same thing with `artworkOutline`.)
void ComponentHelpersTest::listRowArtworkKeepsALightOutline() {
  class ArtworkOutlineDelegate : public CommonUi::StandardListItemDelegate {
  public:
    using CommonUi::StandardListItemDelegate::StandardListItemDelegate;

  protected:
    CommonUi::StandardListItemOptions extractOptions(const QStyleOptionViewItem &option,
                                                     const QModelIndex &index) const override {
      CommonUi::StandardListItemOptions options = baseOptions(option, index);
      options.artworkOutline = true;
      return options;
    }
  };

  QStandardItemModel model(2, 1);
  model.setData(model.index(0, 0), QColor(QStringLiteral("#112233")), CommonUi::SwatchRole);
  model.setData(model.index(0, 0), 36, CommonUi::HeightRole);
  QPixmap thumbnail(96, 50);
  thumbnail.fill(QColor(QStringLiteral("#123456")));
  model.setData(model.index(1, 0), thumbnail, CommonUi::ThumbnailRole);
  model.setData(model.index(1, 0), QSize(96, 50), CommonUi::ThumbnailSizeRole);
  model.setData(model.index(1, 0), 56, CommonUi::HeightRole);

  constexpr int kScale = 4;
  const QRect swatchRow(0, 0, 360, 36);
  const QRect thumbnailRow(0, 36, 360, 56);
  QImage image(360 * kScale, 92 * kScale, QImage::Format_ARGB32_Premultiplied);
  image.fill(Qt::transparent);
  ArtworkOutlineDelegate delegate;
  {
    QPainter painter(&image);
    painter.scale(kScale, kScale);
    QStyleOptionViewItem option;
    option.font = QApplication::font();
    option.state = QStyle::State_Enabled;
    option.rect = swatchRow;
    delegate.paint(&painter, option, model.index(0, 0));
    option.rect = thumbnailRow;
    delegate.paint(&painter, option, model.index(1, 0));
  }

  const QColor outline = CommonUi::themeColor(CommonUi::ColorRole::ArtworkBorder);
  const QRect swatchCell = swatchRow.adjusted(2, 1, -2, -1);
  const QRect swatch(swatchCell.left() + 8, swatchCell.center().y() - 11, 22, 22);
  QCOMPARE(image.pixelColor(swatch.center().x() * kScale, swatch.top() * kScale + 1), outline);
  QCOMPARE(image.pixelColor(swatch.center().x() * kScale, swatch.center().y() * kScale),
           QColor(QStringLiteral("#112233")));

  const QRect thumbnailCell = thumbnailRow.adjusted(2, 1, -2, -1);
  const QRect preview(thumbnailCell.left() + 8,
                      thumbnailCell.top() + (thumbnailCell.height() - 50) / 2, 96, 50);
  QCOMPARE(image.pixelColor(preview.center().x() * kScale, preview.top() * kScale + 1), outline);
  QCOMPARE(image.pixelColor(preview.center().x() * kScale, preview.center().y() * kScale),
           QColor(QStringLiteral("#123456")));
}

void ComponentHelpersTest::cropsSquareFromCenter() {
  QImage wide(100, 40, QImage::Format_RGB32);
  wide.fill(Qt::black);
  const QImage square = CommonUi::ImageUtils::centerCropSquare(wide, 40);
  QCOMPARE(square.size(), QSize(40, 40));

  // A source smaller than the requested side is not enlarged.
  QImage tiny(10, 10, QImage::Format_RGB32);
  tiny.fill(Qt::red);
  const QImage kept = CommonUi::ImageUtils::centerCropSquare(tiny, 20);
  QCOMPARE(kept.size(), QSize(10, 10));
  QCOMPARE(QColor(kept.pixel(5, 5)), QColor(Qt::red));
}

void ComponentHelpersTest::readsScaledImage() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("image.png"));
  QImage source(400, 200, QImage::Format_RGB32);
  source.fill(Qt::blue);
  QVERIFY(source.save(path));

  const QImage scaled = CommonUi::ImageUtils::readScaledToFit(path, QSize(50, 50));
  QCOMPARE(scaled.size(), QSize(50, 25));
  QVERIFY(CommonUi::ImageUtils::readScaledToFit(dir.filePath(QStringLiteral("missing.png")),
                                               QSize(10, 10))
              .isNull());
}

void ComponentHelpersTest::inlineEditCommitsOnReturn() {
  CommonUi::InlineLabelEdit editor;
  editor.setText(QStringLiteral("before"));
  QSignalSpy finished(&editor, &CommonUi::InlineLabelEdit::editFinished);

  editor.beginEdit();
  QVERIFY(editor.isEditing());
  editor.editor()->setText(QStringLiteral("after"));
  QTest::keyClick(editor.editor(), Qt::Key_Return);

  QVERIFY(!editor.isEditing());
  QCOMPARE(finished.count(), 1);
  QCOMPARE(finished.first().first().toString(), QStringLiteral("after"));
  QCOMPARE(editor.text(), QStringLiteral("after"));
}

void ComponentHelpersTest::inlineEditCancelsOnEscape() {
  CommonUi::InlineLabelEdit editor;
  editor.setText(QStringLiteral("before"));
  QSignalSpy cancelled(&editor, &CommonUi::InlineLabelEdit::cancelled);

  editor.beginEdit();
  editor.editor()->setText(QStringLiteral("discarded"));
  QTest::keyClick(editor.editor(), Qt::Key_Escape);

  QVERIFY(!editor.isEditing());
  QCOMPARE(cancelled.count(), 1);
  QCOMPARE(editor.text(), QStringLiteral("before"));
}

void ComponentHelpersTest::inlineEditCommitsOnOutsideClick() {
  QWidget window;
  auto *layout = new QVBoxLayout(&window);
  auto *other = new QLabel(QStringLiteral("elsewhere"), &window);
  auto *editor = new CommonUi::InlineLabelEdit(&window);
  layout->addWidget(other);
  layout->addWidget(editor);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  editor->setText(QStringLiteral("before"));
  editor->beginEdit();
  editor->editor()->setText(QStringLiteral("edited"));
  QSignalSpy finished(editor, &CommonUi::InlineLabelEdit::editFinished);

  QTest::mouseClick(other, Qt::LeftButton);

  QVERIFY(!editor->isEditing());
  QCOMPARE(finished.count(), 1);
  QCOMPARE(editor->text(), QStringLiteral("edited"));
}

void ComponentHelpersTest::inlineEditClickInsideKeepsEditing() {
  QWidget window;
  auto *layout = new QVBoxLayout(&window);
  auto *other = new QLabel(QStringLiteral("elsewhere"), &window);
  auto *editor = new CommonUi::InlineLabelEdit(&window);
  layout->addWidget(other);
  layout->addWidget(editor);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  editor->setText(QStringLiteral("before"));
  editor->beginEdit();
  QVERIFY(editor->isEditing());
  QSignalSpy finished(editor, &CommonUi::InlineLabelEdit::editFinished);

  QTest::mouseClick(editor->editor(), Qt::LeftButton);

  QVERIFY(editor->isEditing());
  QCOMPARE(finished.count(), 0);
  QCOMPARE(editor->text(), QStringLiteral("before"));

  QTest::mouseClick(other, Qt::LeftButton);

  QVERIFY(!editor->isEditing());
  QCOMPARE(finished.count(), 1);
}

void ComponentHelpersTest::itemEditorGuardDoesNotStealFocus() {
  QWidget window;
  auto *layout = new QVBoxLayout(&window);
  auto *view = new QListWidget(&window);
  view->addItem(QStringLiteral("row"));
  auto *combo = new QComboBox(view);
  combo->addItems({QStringLiteral("Watched"), QStringLiteral("Not watched")});
  view->setItemWidget(view->item(0), combo);
  auto *target = new QLineEdit(&window);
  auto *notes = new QPlainTextEdit(&window);
  layout->addWidget(view);
  layout->addWidget(target);
  layout->addWidget(notes);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  CommonUi::commitItemEditorOnOutsideClick(view);

  // A cell widget the view keeps around (the watch order's status combos are
  // created with their rows and never focused) must not pull focus out of the
  // search field or the notes editor when the user clicks them.
  view->setFocus();
  QVERIFY(!combo->hasFocus());
  QTest::mouseClick(target, Qt::LeftButton);
  QCOMPARE(window.focusWidget(), static_cast<QWidget *>(target));

  view->setFocus();
  QTest::mouseClick(notes, Qt::LeftButton);
  QCOMPARE(window.focusWidget(), static_cast<QWidget *>(notes));

  // An editor that is mid-edit still hands focus back to the view when the
  // click lands outside it, so the edit commits.
  combo->setFocus();
  QVERIFY(combo->hasFocus());

  QTest::mouseClick(target, Qt::LeftButton);
  QCOMPARE(window.focusWidget(), static_cast<QWidget *>(target));
}

void ComponentHelpersTest::itemEditorGuardInstallsOnlyOncePerView() {
  QTableView view;
  CommonUi::commitItemEditorOnOutsideClick(&view);
  CommonUi::commitItemEditorOnOutsideClick(&view);
  QCOMPARE(view.findChildren<QObject *>(QStringLiteral("commonUiOutsideClickFilter"),
                                        Qt::FindDirectChildrenOnly)
               .size(),
           1);
}

void ComponentHelpersTest::itemEditorGuardClosesPopupEditorOnFirstOutsideClick() {
  QWidget window;
  auto *layout = new QVBoxLayout(&window);
  auto *table = new QTableWidget(1, 1, &window);
  table->setItem(0, 0, new QTableWidgetItem(QStringLiteral("Watching")));
  auto *delegate = new CommonUi::ComboBoxDelegate(
      {QStringLiteral("Watched"), QStringLiteral("Not watched")}, table);
  table->setItemDelegate(delegate);
  auto *target = new QLineEdit(&window);
  layout->addWidget(table);
  layout->addWidget(target);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  CommonUi::commitItemEditorOnOutsideClick(table);
  table->editItem(table->item(0, 0));
  QTRY_VERIFY(qobject_cast<QComboBox *>(QApplication::focusWidget()));
  auto *combo = qobject_cast<QComboBox *>(QApplication::focusWidget());
  QVERIFY(combo);
  combo->showPopup();
  QTRY_VERIFY(combo->view()->isVisible());

  QTest::mouseClick(target, Qt::LeftButton);
  QTRY_COMPARE(window.focusWidget(), static_cast<QWidget *>(target));
  QVERIFY(!combo->hasFocus());
}

void ComponentHelpersTest::itemEditorGuardLetsComboPopupChooseAValue() {
  QWidget window;
  auto *layout = new QVBoxLayout(&window);
  auto *table = new QTableWidget(1, 1, &window);
  table->setItem(0, 0, new QTableWidgetItem(QStringLiteral("A")));
  auto *delegate = new CommonUi::ComboBoxDelegate(
      {QStringLiteral("A"), QStringLiteral("B"), QStringLiteral("C")}, table);
  table->setItemDelegate(delegate);
  layout->addWidget(table);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  CommonUi::commitItemEditorOnOutsideClick(table);
  table->editItem(table->item(0, 0));
  QTRY_VERIFY(qobject_cast<QComboBox *>(QApplication::focusWidget()));
  auto *combo = qobject_cast<QComboBox *>(QApplication::focusWidget());
  QVERIFY(combo);
  combo->showPopup();
  QTRY_VERIFY(combo->view()->isVisible());

  // Route the press through the popup window. Sending it straight to the
  // viewport skips the application filter's QWindow event path.
  const QModelIndex option = combo->view()->model()->index(1, 0);
  const QRect optionRect = combo->view()->visualRect(option);
  QVERIFY(optionRect.isValid());
  QWindow *popupWindow = combo->view()->window()->windowHandle();
  QVERIFY(popupWindow);
  const QPoint globalOption = combo->view()->viewport()->mapToGlobal(optionRect.center());
  QTest::mouseClick(popupWindow, Qt::LeftButton, Qt::NoModifier,
                    popupWindow->mapFromGlobal(globalOption));

  QTRY_COMPARE(table->item(0, 0)->text(), QStringLiteral("B"));
}

void ComponentHelpersTest::selectionKeeperRestoresKey() {
  QStringListModel model({QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("c")});
  QListView view;
  view.setModel(&model);

  CommonUi::SelectionKeeper keeper(&view, [](const QModelIndex &index) {
    return index.data(Qt::DisplayRole).toString();
  });
  keeper.setKey(QStringLiteral("b"));
  QVERIFY(keeper.restore());
  QCOMPARE(view.currentIndex().data().toString(), QStringLiteral("b"));

  model.setStringList({QStringLiteral("x"), QStringLiteral("b")});
  QVERIFY(keeper.restore());
  QCOMPARE(view.currentIndex().data().toString(), QStringLiteral("b"));

  keeper.setKey(QStringLiteral("missing"));
  QVERIFY(!keeper.restore());
}

void ComponentHelpersTest::selectionKeeperRewiresWhenViewModelChanges() {
  QStringListModel first({QStringLiteral("a"), QStringLiteral("b")});
  QStringListModel second({QStringLiteral("x"), QStringLiteral("y")});
  QListView view;
  view.setModel(&first);
  CommonUi::SelectionKeeper keeper(&view, [](const QModelIndex &index) {
    return index.data(Qt::DisplayRole).toString();
  });
  QSignalSpy changed(&keeper, &CommonUi::SelectionKeeper::keyChanged);

  view.setModel(&second);
  QCoreApplication::processEvents();
  view.setCurrentIndex(second.index(1, 0));

  QCOMPARE(keeper.key(), QStringLiteral("y"));
  QCOMPARE(changed.count(), 1);
}

void ComponentHelpersTest::tagSuggestionPopupStaysOnScreen() {
  CommonUi::TagChipEditor editor;
  editor.setSuggestions({QStringLiteral("alpha"), QStringLiteral("beta"),
                         QStringLiteral("gamma")});
  editor.adjustSize();
  const QScreen *screen = editor.screen();
  QVERIFY(screen);
  const QRect available = screen->availableGeometry();
  editor.move(available.right() - editor.width() / 2,
              available.bottom() - editor.height() / 2);
  editor.show();
  QCoreApplication::processEvents();

  auto *addButton = editor.findChild<QPushButton *>(QStringLiteral("tagChipAdd"));
  QVERIFY(addButton);
  addButton->click();

  CommonUi::TagPopupBox *popup = nullptr;
  QTRY_VERIFY(([&]() {
    for (QWidget *widget : QApplication::topLevelWidgets()) {
      if (auto *candidate = qobject_cast<CommonUi::TagPopupBox *>(widget)) {
        popup = candidate;
        return true;
      }
    }
    return false;
  })());
  QVERIFY(popup);
  QVERIFY(available.contains(popup->frameGeometry()));
}

void ComponentHelpersTest::shortcutMapReplacesAndDescribes() {
  QWidget window;
  CommonUi::ShortcutMap shortcuts(&window);
  int first = 0;
  int second = 0;

  shortcuts.add(QKeySequence(QStringLiteral("Ctrl+K")), [&first]() { ++first; },
                QStringLiteral("First action"));
  auto *shortcut = window.findChild<QShortcut *>();
  QVERIFY(shortcut);
  shortcut->activated();
  QCOMPARE(first, 1);

  shortcuts.add(QKeySequence(QStringLiteral("Ctrl+K")), [&second]() { ++second; },
                QStringLiteral("Second action"));
  shortcut = window.findChild<QShortcut *>();
  shortcut->activated();
  QCOMPARE(first, 1);
  QCOMPARE(second, 1);
  QCOMPARE(shortcuts.helpText(), QStringLiteral("Ctrl+K — Second action"));
}

void ComponentHelpersTest::shortcutMapClicksCheckableButton() {
  QWidget window;
  CommonUi::ShortcutMap shortcuts(&window);

  QPushButton checkable(QStringLiteral("Toggle"));
  checkable.setParent(&window);
  checkable.setCheckable(true);
  checkable.setChecked(false);

  QSignalSpy clicked(&checkable, &QPushButton::clicked);
  QSignalSpy toggled(&checkable, &QAbstractButton::toggled);

  shortcuts.add(QKeySequence(QStringLiteral("Ctrl+L")), &checkable);
  auto *shortcut = window.findChild<QShortcut *>();
  QVERIFY(shortcut);
  shortcut->activated();

  QCOMPARE(clicked.count(), 1);
  QCOMPARE(toggled.count(), 1);
  QVERIFY(checkable.isChecked());
}

void ComponentHelpersTest::deletableControllerQueuesRestoreBehindDelete() {
  QWidget host;
  auto *layout = new QVBoxLayout(&host);

  std::function<void(CommonUi::MutationStatus)> deleteDone;
  std::function<void(CommonUi::MutationStatus)> restoreDone;
  int deletes = 0;
  int restores = 0;

  CommonUi::DeletableItemController controller(
      [&](const QString &, std::function<void(CommonUi::MutationStatus)> done) {
        ++deletes;
        deleteDone = std::move(done);
      },
      [&](const QString &, std::function<void(CommonUi::MutationStatus)> done) {
        ++restores;
        restoreDone = std::move(done);
      },
      [](const QString &id) { return id; }, &host, layout);

  QSignalSpy requested(&controller, &CommonUi::DeletableItemController::restoreRequested);
  QSignalSpy deleted(&controller, &CommonUi::DeletableItemController::deleteFinished);
  QSignalSpy restored(&controller, &CommonUi::DeletableItemController::restoreFinished);

  controller.requestDelete(QStringLiteral("row"));
  QCOMPARE(deletes, 1);
  QCOMPARE(restores, 0);

  // Restore arrives while the delete is still in flight: it must not reach the
  // store until the delete's reply has landed, but the caller hears the intent
  // at once so it can stop showing the row as deleted.
  controller.requestRestore(QStringLiteral("row"));
  QCOMPARE(restores, 0);
  QCOMPARE(requested.count(), 1);
  QCOMPARE(requested.at(0).at(0).toString(), QStringLiteral("row"));

  deleteDone(CommonUi::MutationStatus::Applied);
  QCOMPARE(deleted.count(), 1);
  QCOMPARE(restores, 1);

  restoreDone(CommonUi::MutationStatus::Applied);
  QCOMPARE(restored.count(), 1);
}

void ComponentHelpersTest::deletableControllerIgnoresCompletionAfterDestruction() {
  std::function<void(CommonUi::MutationStatus)> deleteDone;
  std::function<void(CommonUi::MutationStatus)> restoreDone;
  QWidget host;
  auto *layout = new QVBoxLayout(&host);
  auto controller = std::make_unique<CommonUi::DeletableItemController>(
      [&deleteDone](const QString &, std::function<void(CommonUi::MutationStatus)> done) {
        deleteDone = std::move(done);
      },
      [&restoreDone](const QString &, std::function<void(CommonUi::MutationStatus)> done) {
        restoreDone = std::move(done);
      },
      [](const QString &id) { return id; }, &host, layout);

  controller->requestDelete(QStringLiteral("row"));
  controller->requestRestore(QStringLiteral("row"));
  controller.reset();

  QVERIFY(deleteDone);
  deleteDone(CommonUi::MutationStatus::Applied);
  QVERIFY(!restoreDone);
  QCoreApplication::processEvents();
}

void ComponentHelpersTest::deletableControllerHandlesDestroyedToastHost() {
  std::function<void(CommonUi::MutationStatus)> deleteDone;
  auto host = std::make_unique<QWidget>();
  auto *layout = new QVBoxLayout(host.get());
  CommonUi::DeletableItemController controller(
      [&deleteDone](const QString &, std::function<void(CommonUi::MutationStatus)> done) {
        deleteDone = std::move(done);
      },
      [](const QString &, std::function<void(CommonUi::MutationStatus)>) {},
      [](const QString &id) { return id; }, host.get(), layout);

  host.reset();
  controller.requestDelete(QStringLiteral("row"));
  QVERIFY(deleteDone);
  deleteDone(CommonUi::MutationStatus::Applied);
  QCoreApplication::processEvents();
}

void ComponentHelpersTest::focusControllerTabsThroughPanels() {
  QWidget window;
  auto *layout = new QVBoxLayout(&window);
  auto *search = new QLineEdit(&window);
  auto *first = new QListWidget(&window);
  auto *second = new QListWidget(&window);
  layout->addWidget(search);
  layout->addWidget(first);
  layout->addWidget(second);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  CommonUi::PanelFocusController focus;
  focus.addSearchSource(search);
  focus.addPanel(first);
  focus.addPanel(second);

  search->setFocus();
  QTest::keyClick(search, Qt::Key_Tab);
  QCOMPARE(window.focusWidget(), static_cast<QWidget *>(first));

  QTest::keyClick(first, Qt::Key_Tab);
  QCOMPARE(window.focusWidget(), static_cast<QWidget *>(second));

  QTest::keyClick(second, Qt::Key_Backtab);
  QCOMPARE(window.focusWidget(), static_cast<QWidget *>(first));

  search->setFocus();
  QTest::keyClick(search, Qt::Key_Down);
  QCOMPARE(window.focusWidget(), static_cast<QWidget *>(first));
}

void ComponentHelpersTest::focusControllerTabsThroughPanelsWithoutSearch() {
  QWidget window;
  auto *layout = new QVBoxLayout(&window);
  auto *first = new QListWidget(&window);
  auto *second = new QListWidget(&window);
  layout->addWidget(first);
  layout->addWidget(second);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  CommonUi::PanelFocusController focus;
  focus.addPanel(first);
  focus.addPanel(second);
  focus.setTabCyclesPanels(true);

  first->setFocus();
  QTest::keyClick(first, Qt::Key_Tab);
  QCOMPARE(window.focusWidget(), static_cast<QWidget *>(second));

  QTest::keyClick(second, Qt::Key_Tab);
  QCOMPARE(window.focusWidget(), static_cast<QWidget *>(first));

  QTest::keyClick(first, Qt::Key_Backtab);
  QCOMPARE(window.focusWidget(), static_cast<QWidget *>(second));
}

void ComponentHelpersTest::focusControllerTypesIntoSearch() {
  QWidget window;
  auto *layout = new QVBoxLayout(&window);
  auto *search = new QLineEdit(&window);
  auto *panel = new QListWidget(&window);
  panel->addItems({QStringLiteral("alpha"), QStringLiteral("beta")});
  layout->addWidget(search);
  layout->addWidget(panel);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  CommonUi::PanelFocusController focus;
  focus.addSearchSource(search);
  focus.addPanel(panel);

  panel->setFocus();
  QTest::keyClick(panel, Qt::Key_B);
  QCOMPARE(search->text(), QStringLiteral("b"));
  QCOMPARE(window.focusWidget(), static_cast<QWidget *>(search));
}

void ComponentHelpersTest::focusControllerActivatesPanels() {
  QWidget window;
  auto *layout = new QVBoxLayout(&window);
  auto *search = new QLineEdit(&window);
  auto *panel = new QListWidget(&window);
  auto *passive = new QListWidget(&window);
  panel->addItems({QStringLiteral("alpha")});
  layout->addWidget(search);
  layout->addWidget(panel);
  layout->addWidget(passive);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  CommonUi::PanelFocusController focus;
  focus.addSearchSource(search);
  focus.addPanel(panel);
  focus.addPanel(passive, /*activateOnEnter=*/false);
  QSignalSpy submitted(&focus, &CommonUi::PanelFocusController::searchSubmitted);
  QSignalSpy activated(&focus, &CommonUi::PanelFocusController::panelActivated);

  search->setFocus();
  QTest::keyClick(search, Qt::Key_Return);
  QCOMPARE(submitted.count(), 1);

  panel->setCurrentRow(0);
  panel->setFocus();
  QTest::keyClick(panel, Qt::Key_Return);
  QCOMPARE(activated.count(), 1);
  QCOMPARE(activated.first().first().value<QObject *>(), static_cast<QObject *>(panel));

  passive->setFocus();
  QTest::keyClick(passive, Qt::Key_Return);
  QCOMPARE(activated.count(), 1);
}

void ComponentHelpersTest::pendingNetworkTrackerWaitsForAllRunningRequests() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseDelayMs = 200;
  server.responseHandler = [](const MockHttpServer::Request &) -> QByteArray { return "{}"; };

  QNetworkAccessManager first;
  QNetworkAccessManager second;
  CommonUi::PendingNetworkTracker::instance().registerManager(&first);
  CommonUi::PendingNetworkTracker::instance().registerManager(&second);

  const QString base = QString("http://127.0.0.1:%1").arg(server.serverPort());
  first.get(QNetworkRequest(QUrl(base + "/first")));
  second.get(QNetworkRequest(QUrl(base + "/second")));
  QVERIFY(CommonUi::PendingNetworkTracker::instance().hasPendingRequests());

  QElapsedTimer elapsed;
  elapsed.start();
  QVERIFY(CommonUi::PendingNetworkTracker::instance().waitForCompletion(3000));
  QVERIFY(elapsed.elapsed() >= 150);
  QVERIFY(!CommonUi::PendingNetworkTracker::instance().hasPendingRequests());
}

void ComponentHelpersTest::shutdownSignalWatcherForwardsTerminationSignals() {
  CommonUi::ShutdownSignalWatcher watcher;
  QSignalSpy spy(&watcher, &CommonUi::ShutdownSignalWatcher::terminationSignalReceived);
  QVERIFY(spy.isValid());
  QVERIFY(watcher.install());

  QVERIFY(::raise(SIGTERM) == 0);
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 2000);
  QCOMPARE(spy.at(0).at(0).toInt(), static_cast<int>(SIGTERM));

  QVERIFY(::raise(SIGINT) == 0);
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 2, 2000);
  QCOMPARE(spy.at(1).at(0).toInt(), static_cast<int>(SIGINT));

  watcher.uninstall();
}

QTEST_MAIN(ComponentHelpersTest)
#include "component_helpers_test.moc"
