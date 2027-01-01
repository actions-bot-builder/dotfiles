#include "cliplistmodel.h"
#include "mainwindow.h"

#include <common-qt/file_preview_pane.h>
#include <common-qt/lazy_file_tree_widget.h>
#include <common-qt/proxy_style.h>
#include <common-qt/splitter.h>
#include <common-qt/theme.h>

#include <common-qt/widgets.h>
#include <QMouseEvent>
#include <QScrollBar>
#include <QUrl>
#include <QtTest>

class ActionsTest : public QObject {
  Q_OBJECT

private slots:
  void init();
  void cleanup();
  void decodeFailureKeepsPickerOpen();
  void pastesUtf16EntryAsNormalizedUtf8WithExplicitMime();
  void pastesMalformedJsonAsValidJson_data();
  void pastesMalformedJsonAsValidJson();
  void pastesIntoFootWithTerminalShortcut();
  void songDownloadButtonCopiesUrlAndStartsDownloader();
  void songDownloadButtonHasALightOutline();
  void artworkInClipRowsHasALightOutline();
  void colorSwatchIsAnAdjustAction();
  void colorSwatchClickEmitsAdjustAction();
  void hoveringClipActionAreasShowsTheHandCursor();
  void deleteKeepsSelectionAtSameVisualRow();
  void deletionFailureKeepsEntry();
  void filePathEntriesPreviewContentsBelowClipboardText();
  void directoryEntryShowsNavigableTree();
  void previewEditsAreTransientAndCopyOriginal();

private:
  void replaceBrowserWithDecodedText(const QString &text);
  QListView *listView() const { return m_browser->findChild<QListView *>(); }
  QLineEdit *searchEdit() const {
    return m_browser->findChild<QLineEdit *>("searchEdit");
  }
  QPushButton *deleteButton() const {
    return m_browser->findChild<QPushButton *>("deleteButton");
  }
  ClipListModel *listModel() const {
    return qobject_cast<ClipListModel *>(listView()->model());
  }

  std::unique_ptr<QTemporaryDir> m_pinDir;
  QByteArray m_previousPinDir;
  ClipHistBrowser *m_browser = nullptr;
};

void ActionsTest::init() {
  m_pinDir = std::make_unique<QTemporaryDir>();
  QVERIFY(m_pinDir->isValid());
  m_previousPinDir = qgetenv("CLIPHIST_GUI_PIN_DIR");
  qputenv("CLIPHIST_GUI_PIN_DIR", m_pinDir->path().toUtf8());

  m_browser = new ClipHistBrowser();
  m_browser->show();
  m_browser->activateWindow();
  QVERIFY(QTest::qWaitForWindowActive(m_browser));

  QVERIFY(listView());
  QVERIFY(searchEdit());
  QVERIFY(deleteButton());
  QVERIFY(listModel());

  QTRY_COMPARE_WITH_TIMEOUT(listView()->model()->rowCount(), 3, 10000);
}

void ActionsTest::cleanup() {
  delete m_browser;
  m_browser = nullptr;

  qunsetenv("CLIPHIST_MOCK_DECODE_FAIL");
  qunsetenv("CLIPHIST_MOCK_DECODE_UTF16");
  qunsetenv("CLIPHIST_MOCK_DECODE_TEXT");
  qunsetenv("CLIPHIST_MOCK_LIST_TEXT");
  qunsetenv("CLIPHIST_MOCK_WLCOPY_MARKER");
  qunsetenv("CLIPHIST_MOCK_YDOTOOL_MARKER");
  qunsetenv("CLIPHIST_MOCK_KDOTOOL_CLASS");
  qunsetenv("CLIPHIST_GUI_PASTE_DELAY_MS");
  qunsetenv("CLIPHIST_GUI_FOCUS_TIMEOUT_MS");
  qunsetenv("CLIPHIST_GUI_KEEP_OPEN_AFTER_PASTE");
  qunsetenv("CLIPHIST_MOCK_DELETE_MARKER");
  qunsetenv("CLIPHIST_MOCK_DELETE_FAIL");
  qunsetenv("CLIPHIST_MOCK_SONG_URL");
  qunsetenv("CLIPHIST_GUI_SONG_DOWNLOADER_COMMAND");

  if (m_previousPinDir.isNull()) {
    qunsetenv("CLIPHIST_GUI_PIN_DIR");
  } else {
    qputenv("CLIPHIST_GUI_PIN_DIR", m_previousPinDir);
  }
  m_pinDir.reset();
}

void ActionsTest::decodeFailureKeepsPickerOpen() {
  QTemporaryDir markerDir;
  QVERIFY(markerDir.isValid());
  const QString marker = markerDir.filePath("wl-copy-called");

  qputenv("CLIPHIST_MOCK_DECODE_FAIL", "1");
  qputenv("CLIPHIST_MOCK_WLCOPY_MARKER", marker.toUtf8());
  qputenv("CLIPHIST_GUI_PASTE_DELAY_MS", "10000");

  auto *list = listView();
  auto *model = listModel();
  // Use an uncached row so the pinned-text fallback cannot mask the failure.
  list->setCurrentIndex(model->index(1, 0));
  searchEdit()->setFocus();
  QTest::keyClick(searchEdit(), Qt::Key_Return);

  auto *title = m_browser->findChild<QLabel *>("previewTitle");
  QVERIFY(title);
  QTRY_COMPARE_WITH_TIMEOUT(title->text(), QStringLiteral("Could not copy item"), 5000);

  QVERIFY(m_browser->isVisible());
  QVERIFY(!QFile::exists(marker));

  qunsetenv("CLIPHIST_MOCK_DECODE_FAIL");
  qunsetenv("CLIPHIST_MOCK_WLCOPY_MARKER");
  qunsetenv("CLIPHIST_GUI_PASTE_DELAY_MS");
}

void ActionsTest::pastesUtf16EntryAsNormalizedUtf8WithExplicitMime() {
  QTemporaryDir markerDir;
  QVERIFY(markerDir.isValid());
  const QString copyMarker = markerDir.filePath("wl-copy");
  const QString injectMarker = markerDir.filePath("ydotool");

  qputenv("CLIPHIST_MOCK_DECODE_UTF16", "1");
  qputenv("CLIPHIST_MOCK_WLCOPY_MARKER", copyMarker.toUtf8());
  qputenv("CLIPHIST_MOCK_YDOTOOL_MARKER", injectMarker.toUtf8());
  qputenv("CLIPHIST_GUI_PASTE_DELAY_MS", "0");
  qputenv("CLIPHIST_GUI_FOCUS_TIMEOUT_MS", "0");
  qputenv("CLIPHIST_GUI_KEEP_OPEN_AFTER_PASTE", "1");

  listView()->setCurrentIndex(listModel()->index(0, 0));
  searchEdit()->setFocus();
  QTest::keyClick(searchEdit(), Qt::Key_Return);

  QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(copyMarker + ".content"), 5000);

  QFile args(copyMarker + ".args");
  QVERIFY(args.open(QIODevice::ReadOnly));
  const QByteArray arguments = args.readAll();
  QVERIFY2(arguments.contains("text/plain;charset=utf-8"), arguments.constData());

  QFile content(copyMarker + ".content");
  QVERIFY(content.open(QIODevice::ReadOnly));
  QCOMPARE(content.readAll(), QByteArray("https://example.com/hello?x=1"));

  QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(injectMarker), 5000);
}

void ActionsTest::pastesMalformedJsonAsValidJson_data() {
  QTest::addColumn<QByteArray>("payload");
  QTest::addColumn<QByteArray>("expected");

  QTest::newRow("markdown-backslashes-and-html-spaces")
      << QByteArray("{\\\n&#x20; \"summary\": \"Example\",\\\n&#x20; \"operations\": [],\\\n&#x20; \"context_requests\": []\\\n}")
      << QByteArray("{\n  \"summary\": \"Example\",\n  \"operations\": [],\n  \"context_requests\": []\n}");

  QTest::newRow("nested-objects-and-arrays")
      << QByteArray("{\\\n&#x20; \"items\": [\\\n&#x20;   {\\\n&#x20;     \"op\": \"read\"\\\n&#x20;   }\\\n&#x20; ]\\\n}")
      << QByteArray("{\n  \"items\": [\n    {\n      \"op\": \"read\"\n    }\n  ]\n}");

  QTest::newRow("html-whitespace-variants")
      << QByteArray("{&nbsp;&#32;&#x20;&#160;&#xA0;\"value\":&#9;&#10;&#13;1}")
      << QByteArray("{     \"value\":   1}");

  QTest::newRow("crlf-and-trailing-whitespace")
      << QByteArray("{\\ \t\r\n&#x20;\"value\": true\\\r\n}")
      << QByteArray("{\r\n \"value\": true\r\n}");

  QTest::newRow("fenced-json")
      << QByteArray("```json\n{\"value\": true}\n```")
      << QByteArray("{\"value\": true}");

  QTest::newRow("fenced-malformed-json")
      << QByteArray("```json\n{\\\n&#x20;\"value\": true\\\n}\n```")
      << QByteArray("{\n \"value\": true\n}");

  QTest::newRow("array")
      << QByteArray("[\\\n&#x20;1,\\\n&#x20;2\\\n]")
      << QByteArray("[\n 1,\n 2\n]");

  QTest::newRow("preserve-string-contents")
      << QByteArray("{\\\n&#x20;\"value\": \"&#x20; &nbsp; \\n \\t \\\\ \\\"quoted\\\"\"\\\n}")
      << QByteArray("{\n \"value\": \"&#x20; &nbsp; \\n \\t \\\\ \\\"quoted\\\"\"\n}");

  QTest::newRow("markdown-escaped-path-and-punctuation")
      << QByteArray(R"JSON({\
&#x20; "path": "apps/cliphist-gui/src/mainwindow\.cpp",\
&#x20; "value": "\<QJsonDocument> \* \` \(example)"\
})JSON")
      << QByteArray(R"JSON({
  "path": "apps/cliphist-gui/src/mainwindow.cpp",
  "value": "<QJsonDocument> * ` (example)"
})JSON");

  QTest::newRow("markdown-escaped-json-string-escapes")
      << QByteArray(R"JSON({\
&#x20; "path": "mainwindow\.cpp",\
&#x20; "replace": "first\\nsecond\\tvalue \\"quoted\\" \\\\ path"\
})JSON")
      << QByteArray(R"JSON({
  "path": "mainwindow.cpp",
  "replace": "first\nsecond\tvalue \"quoted\" \\ path"
})JSON");

  QTest::newRow("markdown-escaped-html-entities-in-strings")
      << QByteArray(R"JSON({\
&#x20; "path": "mainwindow\.cpp",\
&#x20; "value": "\&#x20; \&nbsp;"\
})JSON")
      << QByteArray(R"JSON({
  "path": "mainwindow.cpp",
  "value": "&#x20; &nbsp;"
})JSON");

  QTest::newRow("markdown-escaped-nested-patch")
      << QByteArray(R"JSON({\
&#x20; "operations": [\
&#x20;   {\
&#x20;     "op": "update",\
&#x20;     "path": "src/mainwindow\.cpp",\
&#x20;     "edits": [\
&#x20;       {\
&#x20;         "find": "#include \<QWidget>\n",\
&#x20;         "replace": "#include \<QWidget>\n#include \<QJsonDocument>\n"\
&#x20;       }\
&#x20;     ]\
&#x20;   }\
&#x20; ]\
})JSON")
      << QByteArray(R"JSON({
  "operations": [
    {
      "op": "update",
      "path": "src/mainwindow.cpp",
      "edits": [
        {
          "find": "#include <QWidget>\n",
          "replace": "#include <QWidget>\n#include <QJsonDocument>\n"
        }
      ]
    }
  ]
})JSON");

  const QByteArray validJson = " \n{\"value\": \"&#x20;\", \"items\": [1, 2]}\n ";
  QTest::newRow("preserve-valid-json") << validJson << validJson;

  const QByteArray ordinaryText = "Ordinary text\\\n&#x20; must remain unchanged.";
  QTest::newRow("preserve-ordinary-text") << ordinaryText << ordinaryText;

  const QByteArray invalidJson = "{\\\n&#x20;\"value\": }";
  QTest::newRow("preserve-unrecoverable-json") << invalidJson << invalidJson;

  const QByteArray invalidString = "{\"value\": \"first\\\nsecond\"}";
  QTest::newRow("preserve-invalid-string") << invalidString << invalidString;

  const QByteArray fencedCode = "```cpp\n{\\\n&#x20;int value = 1;\n}\n```";
  QTest::newRow("preserve-non-json-code") << fencedCode << fencedCode;

  const QByteArray invalidUtf8 = QByteArray("{\"value\": \"") + char(0xff) + "\"}";
  QTest::newRow("preserve-invalid-utf8") << invalidUtf8 << invalidUtf8;
}

void ActionsTest::pastesMalformedJsonAsValidJson() {
  QFETCH(QByteArray, payload);
  QFETCH(QByteArray, expected);

  QTemporaryDir markerDir;
  QVERIFY(markerDir.isValid());
  const QString copyMarker = markerDir.filePath("wl-copy");
  const QString injectMarker = markerDir.filePath("ydotool");

  qputenv("CLIPHIST_MOCK_DECODE_TEXT", payload);
  qputenv("CLIPHIST_MOCK_WLCOPY_MARKER", copyMarker.toUtf8());
  qputenv("CLIPHIST_MOCK_YDOTOOL_MARKER", injectMarker.toUtf8());
  qputenv("CLIPHIST_GUI_PASTE_DELAY_MS", "0");
  qputenv("CLIPHIST_GUI_FOCUS_TIMEOUT_MS", "0");
  qputenv("CLIPHIST_GUI_KEEP_OPEN_AFTER_PASTE", "1");

  listView()->setCurrentIndex(listModel()->index(0, 0));
  searchEdit()->setFocus();
  QTest::keyClick(searchEdit(), Qt::Key_Return);

  QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(copyMarker + ".content"), 5000);
  QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(injectMarker), 5000);

  QFile args(copyMarker + ".args");
  QVERIFY(args.open(QIODevice::ReadOnly));
  const QByteArray arguments = args.readAll();
  QVERIFY2(arguments.contains("text/plain;charset=utf-8"), arguments.constData());

  QFile content(copyMarker + ".content");
  QVERIFY(content.open(QIODevice::ReadOnly));
  QCOMPARE(content.readAll(), expected);
}

void ActionsTest::pastesIntoFootWithTerminalShortcut() {
  QTemporaryDir markerDir;
  QVERIFY(markerDir.isValid());
  const QString injectMarker = markerDir.filePath("ydotool");

  qputenv("CLIPHIST_MOCK_YDOTOOL_MARKER", injectMarker.toUtf8());
  qputenv("CLIPHIST_MOCK_KDOTOOL_CLASS", "foot");
  qputenv("CLIPHIST_GUI_PASTE_DELAY_MS", "0");
  qputenv("CLIPHIST_GUI_FOCUS_TIMEOUT_MS", "0");
  qputenv("CLIPHIST_GUI_KEEP_OPEN_AFTER_PASTE", "1");

  listView()->setCurrentIndex(listModel()->index(0, 0));
  searchEdit()->setFocus();
  QTest::keyClick(searchEdit(), Qt::Key_Return);

  QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(injectMarker + ".args"), 5000);
  QFile args(injectMarker + ".args");
  QVERIFY(args.open(QIODevice::ReadOnly));
  const QByteArray arguments = args.readAll();
  QVERIFY2(arguments.contains("42:1"), arguments.constData());
  QVERIFY2(arguments.contains("42:0"), arguments.constData());
}

void ActionsTest::songDownloadButtonCopiesUrlAndStartsDownloader() {
  const QString songUrl = QStringLiteral("https://open.spotify.com/track/4cOdK2wGLETKBW3PvgPWqT");
  QTemporaryDir markerDir;
  QVERIFY(markerDir.isValid());
  const QString copyMarker = markerDir.filePath("wl-copy");
  const QString commandMarker = markerDir.filePath("downloader-started");

  delete m_browser;
  qputenv("CLIPHIST_MOCK_SONG_URL", songUrl.toUtf8());
  qputenv("CLIPHIST_MOCK_WLCOPY_MARKER", copyMarker.toUtf8());
  qputenv("CLIPHIST_GUI_SONG_DOWNLOADER_COMMAND",
          QStringLiteral("printf started > '%1'").arg(commandMarker).toUtf8());

  m_browser = new ClipHistBrowser();
  m_browser->show();
  m_browser->activateWindow();
  QVERIFY(QTest::qWaitForWindowActive(m_browser));
  QVERIFY(listView());
  QVERIFY(listModel());

  QTRY_COMPARE_WITH_TIMEOUT(listView()->model()->rowCount(), 4, 10000);
  const QModelIndex songIndex = listModel()->index(3, 0);
  QVERIFY(songIndex.data(ClipListModel::IsSongUrlRole).toBool());
  QCOMPARE(songIndex.data(ClipListModel::SongUrlRole).toString(), songUrl);

  const QRect rowRect = listView()->visualRect(songIndex);
  const QRect buttonRect = ClipItemDelegate::downloadButtonRect(rowRect);
  QTest::mouseClick(listView()->viewport(), Qt::LeftButton, Qt::NoModifier, buttonRect.center());

  QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(copyMarker + ".content"), 5000);
  QFile content(copyMarker + ".content");
  QVERIFY(content.open(QIODevice::ReadOnly));
  QCOMPARE(content.readAll(), songUrl.toUtf8());

  QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(commandMarker), 5000);
}

// The download button keeps a filled surface inside a visible hairline with a
// glyph that reads against that fill.
void ActionsTest::songDownloadButtonHasALightOutline() {
  QStandardItemModel model(1, 1);
  const QModelIndex index = model.index(0, 0);
  model.setData(index, QStringLiteral("https://open.spotify.com/track/4cOdK2wGLETKBW3PvgPWqT"));
  model.setData(index, true, ClipListModel::IsSongUrlRole);

  QStyleOptionViewItem option;
  option.rect = QRect(0, 0, 400, 36);
  option.state = QStyle::State_Enabled;
  option.font = QApplication::font();

  // 4x keeps the small glyph clear of antialiasing blends.
  constexpr int kScale = 4;
  const QColor backdrop(12, 34, 56);
  QImage image(option.rect.size() * kScale, QImage::Format_ARGB32_Premultiplied);
  image.fill(backdrop);
  QPainter painter(&image);
  painter.scale(kScale, kScale);
  ClipItemDelegate delegate;
  delegate.paint(&painter, option, index);
  painter.end();

  const QRect button = ClipItemDelegate::downloadButtonRect(option.rect);
  const QRect icon = ClipItemDelegate::downloadIconRect(option.rect);
  const QColor fill = image.pixelColor((button.left() + 2) * kScale,
                                       button.center().y() * kScale);
  QVERIFY(fill != backdrop);

  bool glyphVisible = false;
  for (int x = icon.left(); x <= icon.right() && !glyphVisible; ++x) {
    for (int y = icon.top(); y <= icon.bottom(); ++y) {
      if (image.pixelColor(x * kScale, y * kScale) != fill) {
        glyphVisible = true;
        break;
      }
    }
  }
  QVERIFY2(glyphVisible, "download glyph is not distinguishable from the button fill");

  const QColor topEdge = image.pixelColor(button.center().x() * kScale,
                                          button.top() * kScale + 1);
  QVERIFY2(topEdge != fill, "download button has no visible outline");
}

// The colour swatch and the image preview keep a visible outline so they read as
// artwork on the row instead of a fill that happens to end.
void ActionsTest::artworkInClipRowsHasALightOutline() {
  constexpr int kScale = 4;
  const QColor backdrop(12, 34, 56);
  const auto paintIndex = [&backdrop](const QModelIndex &index, const QRect &rect) {
    QStyleOptionViewItem option;
    option.rect = rect;
    option.state = QStyle::State_Enabled;
    option.font = QApplication::font();
    QImage image(rect.size() * kScale, QImage::Format_ARGB32_Premultiplied);
    image.fill(backdrop);
    QPainter painter(&image);
    painter.scale(kScale, kScale);
    ClipItemDelegate delegate;
    delegate.paint(&painter, option, index);
    painter.end();
    return image;
  };

  QStandardItemModel colorModel(1, 1);
  const QModelIndex colorIndex = colorModel.index(0, 0);
  colorModel.setData(colorIndex, true, ClipListModel::IsColorRole);
  colorModel.setData(colorIndex, QColor(QStringLiteral("#112233")), ClipListModel::ColorRole);
  const QRect rowRect(0, 0, 400, 36);
  const QImage swatchShot = paintIndex(colorIndex, rowRect);
  const QRect swatch = ClipItemDelegate::colorSwatchRect(rowRect);
  const QColor swatchFill = swatchShot.pixelColor(swatch.center().x() * kScale,
                                                  swatch.center().y() * kScale);
  const QColor swatchEdge = swatchShot.pixelColor(swatch.center().x() * kScale,
                                                  swatch.top() * kScale + 1);
  QVERIFY(swatchFill != backdrop);
  QVERIFY(swatchEdge != swatchFill);

  QStandardItemModel imageModel(1, 1);
  const QModelIndex imageIndex = imageModel.index(0, 0);
  imageModel.setData(imageIndex, true, ClipListModel::IsBinaryRole);
  QPixmap thumbnail(96, 50);
  thumbnail.fill(QColor(QStringLiteral("#123456")));
  imageModel.setData(imageIndex, thumbnail, Qt::DecorationRole);
  const QRect binaryRow(0, 0, 400, 56);
  const QImage imageShot = paintIndex(imageIndex, binaryRow);
  const QRect cell = binaryRow.adjusted(2, 1, -2, -1);
  const QRect preview(cell.left() + 8, cell.top() + (cell.height() - 50) / 2, 96, 50);
  const QColor previewFill = imageShot.pixelColor(preview.center().x() * kScale,
                                                  preview.center().y() * kScale);
  const QColor previewEdge = imageShot.pixelColor(preview.center().x() * kScale,
                                                  preview.top() * kScale + 1);
  QVERIFY(previewFill != backdrop);
  QVERIFY(previewEdge != previewFill);
}

void ActionsTest::colorSwatchIsAnAdjustAction() {
  QStandardItemModel model(1, 1);
  const QModelIndex index = model.index(0, 0);
  model.setData(index, true, ClipListModel::IsColorRole);
  model.setData(index, QColor(QStringLiteral("#112233")), ClipListModel::ColorRole);

  QStyleOptionViewItem option;
  option.rect = QRect(0, 0, 400, 36);

  ClipItemDelegate delegate;
  const QVector<CommonUi::CardAction> areas = delegate.actionAreas(option, index);
  QCOMPARE(areas.size(), 1);
  QCOMPARE(areas.first().actionId, static_cast<int>(ClipItemDelegate::AdjustColorAction));
  QCOMPARE(areas.first().rect, ClipItemDelegate::colorSwatchRect(option.rect));
}

void ActionsTest::colorSwatchClickEmitsAdjustAction() {
  QStandardItemModel model(1, 1);
  const QModelIndex index = model.index(0, 0);
  model.setData(index, true, ClipListModel::IsColorRole);
  model.setData(index, QColor(QStringLiteral("#112233")), ClipListModel::ColorRole);

  QStyleOptionViewItem option;
  option.rect = QRect(0, 0, 400, 36);

  // editorEvent() is the view's click entry point and is protected.
  struct ExposingDelegate : ClipItemDelegate {
    using ClipItemDelegate::editorEvent;
  } delegate;
  QSignalSpy clicks(&delegate, &CommonUi::StandardListItemDelegate::actionClicked);

  const QPoint swatch = ClipItemDelegate::colorSwatchRect(option.rect).center();
  QMouseEvent release(QEvent::MouseButtonRelease, QPointF(swatch), QPointF(swatch),
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
  QVERIFY(delegate.editorEvent(&release, &model, option, index));
  QCOMPARE(clicks.count(), 1);
  QCOMPARE(clicks.first().at(1).toInt(), static_cast<int>(ClipItemDelegate::AdjustColorAction));

  // Elsewhere in the row is not the swatch hit area.
  QMouseEvent elsewhere(QEvent::MouseButtonRelease, QPointF(300, 18), QPointF(300, 18),
                        Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
  QVERIFY(!delegate.editorEvent(&elsewhere, &model, option, index));
  QCOMPARE(clicks.count(), 1);
}

void ActionsTest::hoveringClipActionAreasShowsTheHandCursor() {
  CommonUi::installProxyStyle(qApp);

  QStandardItemModel model(2, 1);
  const QModelIndex colorIndex = model.index(0, 0);
  model.setData(colorIndex, true, ClipListModel::IsColorRole);
  model.setData(colorIndex, QColor(QStringLiteral("#112233")), ClipListModel::ColorRole);
  const QModelIndex songIndex = model.index(1, 0);
  model.setData(songIndex, true, ClipListModel::IsSongUrlRole);
  model.setData(songIndex, QStringLiteral("https://open.spotify.com/track/4cOdK2wGLETKBW3PvgPWqT"),
                 ClipListModel::SongUrlRole);

  QListView view;
  view.setModel(&model);
  view.setItemDelegate(new ClipItemDelegate(&view));
  view.resize(480, 160);
  view.show();
  QVERIFY(QTest::qWaitForWindowExposed(&view));
  QVERIFY(view.viewport()->hasMouseTracking());

  const auto hover = [&view](const QPoint &point) {
    QMouseEvent event(QEvent::MouseMove, QPointF(point),
                      QPointF(view.viewport()->mapToGlobal(point)), Qt::NoButton,
                      Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(view.viewport(), &event);
    QApplication::processEvents();
  };

  const QRect colorRow = view.visualRect(colorIndex);
  hover(ClipItemDelegate::colorSwatchRect(colorRow).center());
  QCOMPARE(view.viewport()->cursor().shape(), Qt::PointingHandCursor);
  hover(QPoint(colorRow.right() - 4, colorRow.center().y()));
  QCOMPARE(view.viewport()->cursor().shape(), Qt::ArrowCursor);

  const QRect songRow = view.visualRect(songIndex);
  hover(ClipItemDelegate::downloadButtonRect(songRow).center());
  QCOMPARE(view.viewport()->cursor().shape(), Qt::PointingHandCursor);
  hover(QPoint(songRow.right() - 4, songRow.center().y()));
  QCOMPARE(view.viewport()->cursor().shape(), Qt::ArrowCursor);
}

void ActionsTest::deleteKeepsSelectionAtSameVisualRow() {
  QTemporaryDir markerDir;
  QVERIFY(markerDir.isValid());
  const QString marker = markerDir.filePath("deleted-ids");
  qputenv("CLIPHIST_MOCK_DELETE_MARKER", marker.toUtf8());

  auto *model = listModel();
  auto *list = listView();
  QCOMPARE(model->rowCount(), 3);
  const QString firstId = model->entryAt(0)->entryId;
  const QString secondId = model->entryAt(1)->entryId;
  const QString thirdId = model->entryAt(2)->entryId;

  list->setCurrentIndex(model->index(1, 0));
  deleteButton()->click();
  deleteButton()->click();
  // cliphist delete runs asynchronously; wait for the model to settle.
  QTRY_COMPARE(model->rowCount(), 2);
  QCOMPARE(model->entryAt(0)->entryId, firstId);
  QCOMPARE(model->entryAt(1)->entryId, thirdId);
  QCOMPARE(list->currentIndex().row(), 1);
  QCOMPARE(model->entryAt(list->currentIndex().row())->entryId, thirdId);

  QFile deleted(marker);
  QVERIFY(deleted.open(QIODevice::ReadOnly));
  QCOMPARE(QString::fromUtf8(deleted.readAll()).trimmed(), secondId);

  list->setCurrentIndex(model->index(0, 0));
  deleteButton()->click();
  deleteButton()->click();
  QTRY_COMPARE(model->rowCount(), 1);
  QCOMPARE(model->entryAt(0)->entryId, thirdId);
  QCOMPARE(list->currentIndex().row(), 0);
  QCOMPARE(model->entryAt(list->currentIndex().row())->entryId, thirdId);

  deleteButton()->click();
  deleteButton()->click();
  QTRY_COMPARE(model->rowCount(), 0);
  QVERIFY(!list->currentIndex().isValid());
  QVERIFY(!deleteButton()->isEnabled());
}

void ActionsTest::deletionFailureKeepsEntry() {
  qputenv("CLIPHIST_MOCK_DELETE_FAIL", "1");

  auto *model = listModel();
  const QString firstId = model->entryAt(0)->entryId;
  QSignalSpy deleted(m_browser, &ClipHistBrowser::deleteFinished);
  listView()->setCurrentIndex(model->index(0, 0));
  deleteButton()->click();
  deleteButton()->click();

  // The failure is asynchronous too: wait for the attempt to settle before
  // asserting nothing was removed.
  QTRY_COMPARE(deleted.count(), 1);
  QCOMPARE(deleted.first().at(1).toBool(), false);
  QCOMPARE(model->rowCount(), 3);
  QCOMPARE(model->entryAt(0)->entryId, firstId);
  QCOMPARE(listView()->currentIndex().row(), 0);
  QCOMPARE(model->entryAt(listView()->currentIndex().row())->entryId, firstId);
}

void ActionsTest::replaceBrowserWithDecodedText(const QString &text) {
  qputenv("CLIPHIST_MOCK_DECODE_TEXT", text.toUtf8());
  qputenv("CLIPHIST_MOCK_LIST_TEXT", text.toUtf8());
  delete m_browser;
  m_browser = new ClipHistBrowser();
  m_browser->show();
  m_browser->activateWindow();
}

void ActionsTest::filePathEntriesPreviewContentsBelowClipboardText() {
  QTemporaryDir folder(QDir(QDir::homePath()).filePath(QStringLiteral("cliphist-home-XXXXXX")));
  QVERIFY(folder.isValid());

  const QString filePath = folder.filePath(QStringLiteral("preview.txt"));
  const QString fileContents = QStringLiteral("unique file preview contents\nsecond line\n");
  const QByteArray fileContentsBytes = fileContents.toUtf8();
  QFile file(filePath);
  QVERIFY(file.open(QIODevice::WriteOnly));
  QCOMPARE(file.write(fileContentsBytes), static_cast<qint64>(fileContentsBytes.size()));
  file.close();

  const QString relativePath = QDir(QDir::homePath()).relativeFilePath(filePath);
  const QStringList entries = {
      QStringLiteral("  \t") + filePath,
      QStringLiteral("  ") + QUrl::fromLocalFile(filePath).toString(),
      QStringLiteral("  $HOME/") + relativePath,
      QStringLiteral("  ~/") + relativePath,
  };
  for (const QString &entry : entries) {
    replaceBrowserWithDecodedText(entry);
    QVERIFY(QTest::qWaitForWindowActive(m_browser));
    QVERIFY(listView());
    QVERIFY(listModel());
    QTRY_COMPARE_WITH_TIMEOUT(listModel()->rowCount(), 3, 10000);

    auto *clipboardPane = m_browser->findChild<CommonUi::FilePreviewPane *>(
        QStringLiteral("clipboardEntryPreviewPane"));
    auto *filePane = m_browser->findChild<CommonUi::FilePreviewPane *>(
        QStringLiteral("fileContentsPreviewPane"));
    auto *splitter = m_browser->findChild<QSplitter *>(QStringLiteral("entryPreviewSplitter"));
    QVERIFY(clipboardPane);
    QVERIFY(filePane);
    QVERIFY(splitter);
    QVERIFY(dynamic_cast<CommonUi::GripSplitter *>(splitter));
    QCOMPARE(splitter->orientation(), Qt::Vertical);
    QCOMPARE(splitter->count(), 2);

    listView()->setCurrentIndex(listModel()->index(0, 0));
    QTRY_COMPARE_WITH_TIMEOUT(filePane->currentFilePath(), filePath, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(
        filePane->textView()->toPlainText().contains(QStringLiteral("unique file preview contents")),
        5000);
    QVERIFY(filePane->isVisible());
    QCOMPARE(clipboardPane->textView()->toPlainText(), entry);
    QString expectedListText = entry;
    expectedListText.replace(QLatin1Char('\t'), QLatin1Char(' '));
    QCOMPARE(listModel()->data(listModel()->index(0, 0), Qt::DisplayRole).toString(),
             expectedListText);
  }

  const QString wrappedText(300, QLatin1Char('w'));
  replaceBrowserWithDecodedText(wrappedText);
  QVERIFY(QTest::qWaitForWindowActive(m_browser));
  QTRY_COMPARE_WITH_TIMEOUT(listModel()->rowCount(), 3, 10000);
  auto *clipboardPane = m_browser->findChild<CommonUi::FilePreviewPane *>(
      QStringLiteral("clipboardEntryPreviewPane"));
  auto *filePane = m_browser->findChild<CommonUi::FilePreviewPane *>(
      QStringLiteral("fileContentsPreviewPane"));
  auto *splitter = m_browser->findChild<QSplitter *>(QStringLiteral("entryPreviewSplitter"));
  QVERIFY(clipboardPane);
  QVERIFY(filePane);
  QVERIFY(splitter);
  listView()->setCurrentIndex(listModel()->index(0, 0));
  QTRY_COMPARE_WITH_TIMEOUT(clipboardPane->textView()->toPlainText(), wrappedText, 5000);
  QTRY_COMPARE_WITH_TIMEOUT(clipboardPane->textView()->verticalScrollBar()->maximum(), 0, 5000);
  QVERIFY(filePane->isHidden());

  replaceBrowserWithDecodedText(QString(6000, QLatin1Char('w')));
  QVERIFY(QTest::qWaitForWindowActive(m_browser));
  QTRY_COMPARE_WITH_TIMEOUT(listModel()->rowCount(), 3, 10000);
  clipboardPane = m_browser->findChild<CommonUi::FilePreviewPane *>(
      QStringLiteral("clipboardEntryPreviewPane"));
  splitter = m_browser->findChild<QSplitter *>(QStringLiteral("entryPreviewSplitter"));
  QVERIFY(clipboardPane);
  QVERIFY(splitter);
  const int windowHeightBeforeFit = m_browser->height();
  listView()->setCurrentIndex(listModel()->index(0, 0));
  QTRY_VERIFY_WITH_TIMEOUT(clipboardPane->textView()->verticalScrollBar()->maximum() > 0, 5000);
  QTest::qWait(200);
  QCOMPARE(m_browser->height(), windowHeightBeforeFit);
}

void ActionsTest::directoryEntryShowsNavigableTree() {
  QTemporaryDir folder;
  QVERIFY(folder.isValid());
  QVERIFY(QDir(folder.path()).mkpath(QStringLiteral("subfolder")));

  QFile visible(folder.filePath(QStringLiteral("visible.txt")));
  QVERIFY(visible.open(QIODevice::WriteOnly));
  visible.write("x");
  visible.close();

  QFile nested(folder.filePath(QStringLiteral("subfolder/nested.txt")));
  QVERIFY(nested.open(QIODevice::WriteOnly));
  nested.write("x");
  nested.close();

  replaceBrowserWithDecodedText(folder.path());
  QVERIFY(QTest::qWaitForWindowActive(m_browser));
  QVERIFY(listView());
  QVERIFY(listModel());
  QTRY_COMPARE_WITH_TIMEOUT(listView()->model()->rowCount(), 3, 10000);

  auto *pane = m_browser->findChild<CommonUi::FilePreviewPane *>(
      QStringLiteral("clipboardEntryPreviewPane"));
  auto *filePane = m_browser->findChild<CommonUi::FilePreviewPane *>(
      QStringLiteral("fileContentsPreviewPane"));
  QVERIFY(pane);
  QVERIFY(filePane);
  QCOMPARE(listModel()->data(listModel()->index(0, 0), Qt::DisplayRole).toString(), folder.path());
  QTRY_COMPARE_WITH_TIMEOUT(pane->textView()->toPlainText(), folder.path(), 5000);
  auto *tree = filePane->directoryTree();
  QVERIFY(tree);

  listView()->setCurrentIndex(listModel()->index(0, 0));
  QTRY_COMPARE_WITH_TIMEOUT(tree->rootPaths(), QStringList({QDir::cleanPath(folder.path())}), 5000);
  QCOMPARE(tree->topLevelItemCount(), 1);

  auto *root = tree->topLevelItem(0);
  QVERIFY(root->isExpanded());
  QStringList names;
  for (int row = 0; row < root->childCount(); ++row) {
    names.append(root->child(row)->text(0));
  }
  QVERIFY(names.contains(QStringLiteral("subfolder")));
  QVERIFY(names.contains(QStringLiteral("visible.txt")));
  QVERIFY(names.indexOf(QStringLiteral("subfolder")) <
          names.indexOf(QStringLiteral("visible.txt")));
}

void ActionsTest::previewEditsAreTransientAndCopyOriginal() {
  QTemporaryDir markerDir;
  QVERIFY(markerDir.isValid());
  const QString copyMarker = markerDir.filePath("wl-copy");
  qputenv("CLIPHIST_MOCK_WLCOPY_MARKER", copyMarker.toUtf8());
  qputenv("CLIPHIST_GUI_PASTE_DELAY_MS", "10000");

  auto *clipboardPane = m_browser->findChild<CommonUi::FilePreviewPane *>(
      QStringLiteral("clipboardEntryPreviewPane"));
  QVERIFY(clipboardPane);
  auto *preview = clipboardPane->textView();
  QVERIFY(preview);
  QVERIFY(!preview->isReadOnly());

  auto *list = listView();
  auto *model = listModel();
  list->setCurrentIndex(model->index(0, 0));
  QTRY_COMPARE_WITH_TIMEOUT(preview->toPlainText(), QStringLiteral("First clip entry"), 5000);

  QTextCursor cursor = preview->textCursor();
  cursor.movePosition(QTextCursor::End);
  preview->setTextCursor(cursor);
  preview->insertPlainText(QStringLiteral(" plus extra"));
  QCOMPARE(preview->toPlainText(), QStringLiteral("First clip entry plus extra"));
  QCOMPARE(model->entryAt(0)->displayText, QStringLiteral("First clip entry"));

  // Switching rows must discard the scratch edit instead of saving it.
  list->setCurrentIndex(model->index(1, 0));
  QTRY_COMPARE_WITH_TIMEOUT(preview->toPlainText(), QStringLiteral("First clip entry"), 5000);
  list->setCurrentIndex(model->index(0, 0));
  QTRY_COMPARE_WITH_TIMEOUT(preview->toPlainText(), QStringLiteral("First clip entry"), 5000);

  cursor = preview->textCursor();
  cursor.movePosition(QTextCursor::End);
  preview->setTextCursor(cursor);
  preview->insertPlainText(QStringLiteral(" more"));
  auto *copyButton = m_browser->findChild<QPushButton *>(QStringLiteral("copyButton"));
  QVERIFY(copyButton);
  QVERIFY(copyButton->isEnabled());
  copyButton->click();

  QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(copyMarker + ".content"), 5000);
  {
    QFile content(copyMarker + ".content");
    QVERIFY(content.open(QIODevice::ReadOnly));
    QCOMPARE(content.readAll(), QByteArray("First clip entry"));
  }
  QCOMPARE(model->entryAt(0)->displayText, QStringLiteral("First clip entry"));

  // Double-clicking the edited item also copies the original entry; the scratch
  // edit remains preview-only.
  QFile::remove(copyMarker + ".content");
  QTest::qWait(50);
  QVERIFY(!QFile::exists(copyMarker + ".content"));
  const QRect rowRect = list->visualRect(model->index(0, 0));
  // A real double-click is press/release followed by the double-click event;
  // QAbstractItemView needs the press to record the clicked index.
  QTest::mousePress(list->viewport(), Qt::LeftButton, Qt::NoModifier, rowRect.center());
  QTest::mouseRelease(list->viewport(), Qt::LeftButton, Qt::NoModifier, rowRect.center());
  QTest::mouseDClick(list->viewport(), Qt::LeftButton, Qt::NoModifier, rowRect.center());
  QTest::mouseRelease(list->viewport(), Qt::LeftButton, Qt::NoModifier, rowRect.center());
  QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(copyMarker + ".content"), 5000);
  {
    QFile content(copyMarker + ".content");
    QVERIFY(content.open(QIODevice::ReadOnly));
    QCOMPARE(content.readAll(), QByteArray("First clip entry"));
  }
  QCOMPARE(model->entryAt(0)->displayText, QStringLiteral("First clip entry"));
}

QTEST_MAIN(ActionsTest)
#include "actions_test.moc"
