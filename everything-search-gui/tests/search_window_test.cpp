// Tests search window output, interactions, and settings snapshots.
#include "mainwindow.h"
#include "search_delegate.h"
#include "search_model.h"
#include "settings_dialog.h"

#include <common-qt/path_list_editor.h>
#include <common-qt/search_bar.h>
#include <common-qt/theme.h>
#include <common-qt/proxy_style.h>

#include <QSplitter>
#include <QSplitterHandle>
#include <QTabWidget>
#include <QHoverEvent>

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QHeaderView>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QSemaphore>
#include <QToolButton>
#include <QtTest>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>

struct EsSearchSession {
  EsSearchCallback callback;
  void *userData;
};

// Drive the window through the public search ABI without starting an indexer.
namespace {
EsSearchSession *search = nullptr;
QSemaphore crawlStarted, finishCrawl, crawlReturned;
int searchStarts = 0;
QString lastQuery;
uint32_t lastLimit = 0;
bool lastFuzzy = false;
bool nextCrawlOk = true;
std::string nextCrawlError;

void deliver(std::initializer_list<const char *> names, const char *warning = nullptr,
             bool isPreview = false) {
  std::vector<EsResultItem> rows;
  for (const char *name : names) {
    EsResultItem row{};
    row.full_path = name;
    row.full_path_bytes = reinterpret_cast<const uint8_t *>(name);
    row.full_path_bytes_len = std::strlen(name);
    row.name = name;
    row.sort_time_sec = static_cast<int64_t>(names.size() - rows.size());
    row.dir = "";
    row.symlink_target = "";
    rows.push_back(row);
  }
  EsSearchResultPayload payload{};
  payload.items = rows.data();
  payload.count = payload.total_matched = rows.size();
  payload.warning_message = warning;
  payload.is_preview = isPreview;
  search->callback(&payload, search->userData);
}

/// Delivers a batch built at runtime. The caller keeps the byte arrays alive
/// for the duration of the callback; the payload only points into them.
void deliverPaths(const std::vector<QByteArray> &paths, bool isPreview = false) {
  std::vector<EsResultItem> rows;
  rows.reserve(paths.size());
  for (const QByteArray &path : paths) {
    EsResultItem row{};
    row.full_path = path.constData();
    row.full_path_bytes = reinterpret_cast<const uint8_t *>(path.constData());
    row.full_path_bytes_len = static_cast<size_t>(path.size());
    row.name = path.constData();
    row.dir = "";
    row.symlink_target = "";
    row.sort_time_sec = static_cast<int64_t>(paths.size());
    rows.push_back(row);
  }

  EsSearchResultPayload payload{};
  payload.items = rows.data();
  payload.count = rows.size();
  payload.total_matched = rows.size();
  payload.is_preview = isPreview;
  search->callback(&payload, search->userData);
}

void deliverRaw(std::initializer_list<std::pair<const char *, QByteArray>> entries) {
  std::vector<QByteArray> identities;
  identities.reserve(entries.size());
  for (const auto &entry : entries) {
    identities.push_back(entry.second);
  }
  std::vector<EsResultItem> rows;
  rows.reserve(entries.size());
  size_t index = 0;
  for (const auto &entry : entries) {
    EsResultItem row{};
    row.full_path = entry.first;
    row.full_path_bytes = reinterpret_cast<const uint8_t *>(identities[index].constData());
    row.full_path_bytes_len = static_cast<size_t>(identities[index].size());
    row.name = entry.first;
    row.dir = "";
    row.symlink_target = "";
    rows.push_back(row);
    ++index;
  }
  EsSearchResultPayload payload{};
  payload.items = rows.data();
  payload.count = payload.total_matched = rows.size();
  search->callback(&payload, search->userData);
}
}

QString snapshotPath(const QString &name) {
  return QDir(QFileInfo(QString::fromUtf8(__FILE__)).absolutePath())
      .filePath(QStringLiteral("snapshots/%1.png").arg(name));
}

QString textSnapshotPath(const QString &name) {
  return QDir(QFileInfo(QString::fromUtf8(__FILE__)).absolutePath())
      .filePath(QStringLiteral("snapshots/%1.tsv").arg(name));
}

QString escapeTsvField(QString value) {
  value.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
  value.replace(QLatin1Char('\t'), QStringLiteral("\\t"));
  value.replace(QLatin1Char('\n'), QStringLiteral("\\n"));
  value.replace(QLatin1Char('\r'), QStringLiteral("\\r"));
  return value;
}

QString tableToTsv(const QTableView &table, const QAbstractItemModel &model) {
  QStringList lines;
  QStringList headers;
  QList<int> visibleColumns;
  for (int column = 0; column < model.columnCount(); ++column) {
    if (table.isColumnHidden(column)) {
      continue;
    }
    const QString header = model.headerData(column, Qt::Horizontal).toString();
    if (header.isEmpty()) {
      continue;
    }
    visibleColumns.append(column);
    headers.append(escapeTsvField(header));
  }
  lines.append(headers.join(QLatin1Char('\t')));

  for (int row = 0; row < model.rowCount(); ++row) {
    QStringList fields;
    for (int column : visibleColumns) {
      fields.append(escapeTsvField(model.index(row, column).data().toString()));
    }
    lines.append(fields.join(QLatin1Char('\t')));
  }
  return lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

QString compareTextSnapshot(const QString &name, const QString &actual) {
  const QString path = textSnapshotPath(name);
  const QByteArray actualBytes = actual.toUtf8();
  if (qEnvironmentVariableIsSet("EVERYTHING_SEARCH_UPDATE_SNAPSHOTS")) {
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
      return QStringLiteral("could not create snapshot directory for %1").arg(path);
    }
    QSaveFile output(path);
    if (!output.open(QIODevice::WriteOnly)) {
      return QStringLiteral("could not write snapshot %1: %2").arg(path, output.errorString());
    }
    if (output.write(actualBytes) != actualBytes.size() || !output.commit()) {
      return QStringLiteral("could not commit snapshot %1: %2").arg(path, output.errorString());
    }
    return {};
  }

  QFile approved(path);
  if (!approved.open(QIODevice::ReadOnly)) {
    return QStringLiteral("could not read snapshot %1: %2").arg(path, approved.errorString());
  }
  const QString expected = QString::fromUtf8(approved.readAll());
  if (expected == actual) {
    return {};
  }

  const QStringList expectedLines = expected.split(QLatin1Char('\n'));
  const QStringList actualLines = actual.split(QLatin1Char('\n'));
  const qsizetype lineCount = qMax(expectedLines.size(), actualLines.size());
  for (qsizetype line = 0; line < lineCount; ++line) {
    const QString expectedLine = line < expectedLines.size() ? expectedLines.at(line) : QString();
    const QString actualLine = line < actualLines.size() ? actualLines.at(line) : QString();
    if (expectedLine != actualLine) {
      return QStringLiteral("%1 differs at line %2: expected [%3], got [%4]")
          .arg(path)
          .arg(line + 1)
          .arg(expectedLine, actualLine);
    }
  }
  return QStringLiteral("%1 differs from its approval file").arg(path);
}

/// Compares `image` with its recorded snapshot, writing it when
/// EVERYTHING_SEARCH_UPDATE_SNAPSHOTS is set. Antialiasing along text and icons
/// moves a few pixels by a few levels; a colour or layout change moves many.
QString compareSnapshot(const QString &name, const QImage &image) {
  const QString path = snapshotPath(name);
  if (image.isNull()) {
    return QStringLiteral("%1 snapshot image is null").arg(name);
  }
  if (qEnvironmentVariableIsSet("EVERYTHING_SEARCH_UPDATE_SNAPSHOTS")) {
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
      return QStringLiteral("could not create snapshot directory for %1").arg(path);
    }
    if (!image.save(path)) {
      return QStringLiteral("could not write snapshot %1").arg(path);
    }
    return {};
  }
  const QImage expected(path);
  if (expected.isNull()) {
    return QStringLiteral("missing snapshot %1").arg(path);
  }
  if (image.size() != expected.size()) {
    return QStringLiteral("%1 has size %2x%3; expected %4x%5")
        .arg(path)
        .arg(image.width())
        .arg(image.height())
        .arg(expected.width())
        .arg(expected.height());
  }

  const QImage actual = image.convertToFormat(QImage::Format_ARGB32);
  const QImage recorded = expected.convertToFormat(QImage::Format_ARGB32);
  int differing = 0;
  for (int y = 0; y < actual.height(); ++y) {
    for (int x = 0; x < actual.width(); ++x) {
      const QRgb left = actual.pixel(x, y);
      const QRgb right = recorded.pixel(x, y);
      const int channel = std::max({std::abs(qRed(left) - qRed(right)),
                                    std::abs(qGreen(left) - qGreen(right)),
                                    std::abs(qBlue(left) - qBlue(right))});
      if (channel > 12) {
        ++differing;
      }
    }
  }
  const int budget = std::max(64, (actual.width() * actual.height()) / 50);
  if (differing > budget) {
    return QStringLiteral("%1 differs in %2 of %3 pixels")
        .arg(path)
        .arg(differing)
        .arg(actual.width() * actual.height());
  }
  return {};
}

/// The offscreen platform reports no cursor, so the test delivers the pointer
/// position the paint code should see.
class PointerDelegate : public SearchDelegate {
public:
  using SearchDelegate::SearchDelegate;
  std::optional<QPoint> pointer;

protected:
  std::optional<QPoint> pointerGlobalPosition() const override { return pointer; }
};

/// Stable access to the controls the window integration tests exercise.
/// Widgets are found once per window so the test bodies describe behavior
/// instead of repeating layout-tree searches.
struct SearchWindowWidgets {
  SearchModel *model;
  QTableView *table;
  QLineEdit *query;
  QLineEdit *limit;
  QCheckBox *fuzzy;
  QLabel *status;
  QLabel *warningBar;
  QWidget *warningNotice;
  QComboBox *backend;
  QToolButton *indexIssueButton;
  CommonUi::SearchBar *searchBar;

  explicit SearchWindowWidgets(MainWindow &window)
      : model(window.findChild<SearchModel *>()),
        table(window.findChild<QTableView *>()),
        query(findSearchEdit(window)), limit(findLimitEdit(window)),
        fuzzy(findCheckBox(window, QStringLiteral("Fuzzy"))),
        status(window.findChild<QLabel *>(QStringLiteral("statusText"))),
        warningBar(window.findChild<QLabel *>(QStringLiteral("systemWarningBar"))),
        warningNotice(window.findChild<QWidget *>(QStringLiteral("systemWarningNotice"))),
        backend(window.findChild<QComboBox *>()),
        indexIssueButton(window.findChild<QToolButton *>(QStringLiteral("indexIssueButton"))),
        searchBar(window.findChild<CommonUi::SearchBar *>()) {}

private:
  static QLineEdit *findSearchEdit(MainWindow &window) {
    for (QLineEdit *edit : window.findChildren<QLineEdit *>()) {
      if (edit->placeholderText().startsWith(QStringLiteral("Search"))) {
        return edit;
      }
    }
    return nullptr;
  }

  static QLineEdit *findLimitEdit(MainWindow &window) {
    for (QLineEdit *edit : window.findChildren<QLineEdit *>()) {
      if (edit->text() == QStringLiteral("1000")) {
        return edit;
      }
    }
    return nullptr;
  }

  static QCheckBox *findCheckBox(MainWindow &window, const QString &text) {
    for (QCheckBox *check : window.findChildren<QCheckBox *>()) {
      if (check->text() == text) {
        return check;
      }
    }
    return nullptr;
  }
};

/// Sends the press/move/release a grip drag produces. The grips read the
/// global position, which the widget overload of QTest::mouseMove does not
/// carry.
void dragGrip(QWidget *handle, const QPoint &offset) {
  const QPoint start = handle->rect().center();
  const auto send = [&](QEvent::Type type, const QPoint &delta) {
    const Qt::MouseButton buttons =
        type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton;
    QMouseEvent event(type, QPointF(start), QPointF(handle->mapToGlobal(start) + delta),
                      Qt::LeftButton, buttons, Qt::NoModifier);
    QCoreApplication::sendEvent(handle, &event);
    QApplication::processEvents();
  };
  send(QEvent::MouseButtonPress, QPoint());
  send(QEvent::MouseMove, offset / 2);
  send(QEvent::MouseMove, offset);
  send(QEvent::MouseButtonRelease, offset);
}

EsSearchSession *es_search_start(const EsSearchRequest *request, EsSearchCallback callback, void *data) {
  ++searchStarts;
  lastQuery = QString::fromUtf8(request->query);
  lastLimit = request->max_results;
  lastFuzzy = request->fuzzy;
  search = new EsSearchSession{callback, data};
  return search;
}
void es_search_cancel(EsSearchSession *) {}
void es_search_free(EsSearchSession *session) {
  delete session;
  search = nullptr;
}
size_t es_in_memory_index_len() { return 0; }
bool es_is_hdd_stale() { return false; }
void es_report_removed_paths(const char *const *, size_t) {}
void es_report_removed_paths_bytes(const uint8_t *const *, const size_t *, size_t) {}
char *es_config_get_json() { return nullptr; }
bool es_config_set_json(const char *, char **) { return true; }
bool es_remember_query(const char *, char **) { return true; }
void es_string_free(char *) {}
void es_set_ui_active(bool) {}
void es_core_trim_memory() {}
bool es_index_hdd(char **error) {
  crawlStarted.release();
  finishCrawl.acquire();
  crawlReturned.release();
  if (!nextCrawlOk && error && !nextCrawlError.empty()) {
    *error = const_cast<char *>(nextCrawlError.c_str());
  }
  return nextCrawlOk;
}

class SearchWindowTest : public QObject {
  Q_OBJECT

private slots:
  // The look the app's main() installs; pixel assertions and the snapshot need
  // it, and the default theme keeps them the same on every machine.
  void initTestCase() {
    QLocale::setDefault(QLocale::c());
    CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
    CommonUi::setUiScaleFactor(1.0);
    CommonUi::installProxyStyle(qApp);
  }

  // The row band used to come from QStyle::State_MouseOver, which the view
  // keeps across a click and across a leave no move follows: a row the pointer
  // had left stayed painted. It now follows the pointer at paint time.
  void hoverBandFollowsThePointerInsteadOfTheViewsState() {
    MainWindow window;
    SearchWindowWidgets widgets(window);
    window.resize(900, 520);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *table = widgets.table;
    QVERIFY(table && search);
    deliver({"/a", "/b", "/c", "/d"});
    QTRY_COMPARE(table->model()->rowCount(), 4);
    QApplication::processEvents();

    auto *delegate = new PointerDelegate(&window);
    table->setItemDelegate(delegate);
    delegate->pointer = QPoint(-500, -500);

    const auto center = [&](int row) {
      return table->visualRect(table->model()->index(row, SearchModel::ColName)).center();
    };
    const auto pixel = [&](int row) {
      return table->viewport()->grab().toImage().pixelColor(center(row));
    };
    // Row 0 is selected by the first response; the others are plain rows.
    const QColor plain = pixel(2);

    // The view records row 1 as hovered, the way the platform's own hover
    // events do; the band has to follow the pointer, not that record.
    QHoverEvent hoverMove(QEvent::HoverMove, QPointF(center(1)),
                          QPointF(table->viewport()->mapToGlobal(center(1))),
                          QPointF(center(0)));
    QCoreApplication::sendEvent(table->viewport(), &hoverMove);
    delegate->pointer = table->viewport()->mapToGlobal(center(1));
    QTRY_VERIFY2(pixel(1) != plain, "the hover band was never painted");

    // Clicking a row moves the pointer without a hover event; the band goes
    // with it and leaves nothing behind on the row it left.
    delegate->pointer = table->viewport()->mapToGlobal(center(0));
    QTest::mouseClick(table->viewport(), Qt::LeftButton, Qt::NoModifier, center(0));
    QApplication::processEvents();
    QVERIFY2(pixel(1) == plain, "the row the pointer left kept its hover band");

    // Off the table: no row may keep a band, whatever the view still reports.
    delegate->pointer = QPoint(-500, -500);
    QCOMPARE(pixel(1), plain);
    QCOMPARE(pixel(2), plain);
    QCOMPARE(pixel(3), plain);
  }

  // Keep the table's user-visible text in a reviewable approval file. The
  // hover band and row selection have their own focused behavior tests, so this
  // check stays independent of fonts, icons, and platform rendering.
  void resultsTableContentsMatchApproval() {
    QTableView table;

    const auto row = [](const char *name, const char *dir, EsFileKind kind, uint64_t size) {
      SearchResultItem item;
      item.name = QString::fromUtf8(name);
      item.dir = QString::fromUtf8(dir);
      item.fullPath = item.dir + QLatin1Char('/') + item.name;
      item.fullPathBytes = item.fullPath.toUtf8();
      item.kind = kind;
      item.isDir = kind == ES_KIND_DIR;
      item.sizeBytes = size;
      return item;
    };
    SearchModel model;
    model.setResults({
        row("watchlist.go", "/fixture/src", ES_KIND_FILE, 4096),
        row("screenshots", "/fixture/Pictures", ES_KIND_DIR, 0),
        row("media", "/fixture/config/watchers", ES_KIND_SYMLINK, 0),
        row("summary.md", "/fixture/notes", ES_KIND_FILE, 512),
    });
    table.setModel(&model);
    table.setColumnHidden(SearchModel::ColModified, true);
    const QString snapshotError = compareTextSnapshot(
        QStringLiteral("results-table"), tableToTsv(table, model));
    QVERIFY2(snapshotError.isEmpty(), qPrintable(snapshotError));
  }

  // Growing a pane with its grip used to push the field past the row the tab
  // layout gave it, so it painted over the field underneath. The drag has to
  // move the boundary between the fields instead.
  void growingAnExclusionFieldDoesNotPaintOverTheNextOne() {
    SettingsDialog dialog;
    dialog.resize(760, 580);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    auto *tabs = dialog.findChild<QTabWidget *>();
    QVERIFY(tabs && tabs->count() > 1);
    tabs->setCurrentIndex(1);
    QApplication::processEvents();

    QWidget *page = tabs->widget(1);
    QVERIFY(page);
    auto *prefixes = page->findChild<CommonUi::PathListEditor *>();
    QVERIFY(prefixes);
    // The grippable separator is the one under the path list's viewport.
    QSplitterHandle *grip = nullptr;
    for (QSplitterHandle *handle : prefixes->findChildren<QSplitterHandle *>()) {
      if (!grip || handle->y() > grip->y()) {
        grip = handle;
      }
    }
    QVERIFY(grip);

    // Top to bottom, whatever order the widget tree hands them out in.
    const auto fields = [page]() {
      QList<QWidget *> widgets;
      if (auto *list = page->findChild<CommonUi::PathListEditor *>()) {
        widgets.append(list);
      }
      for (auto *edit : page->findChildren<CommonUi::ResizableTextEdit *>()) {
        widgets.append(edit);
      }
      std::sort(widgets.begin(), widgets.end(), [page](QWidget *left, QWidget *right) {
        return left->mapTo(page, QPoint()).y() < right->mapTo(page, QPoint()).y();
      });
      return widgets;
    };
    const auto verifyStack = [&](const char *stage) -> QString {
      const QList<QWidget *> widgets = fields();
      if (widgets.size() != 3) {
        return QStringLiteral("%1: expected 3 fields, found %2")
            .arg(QString::fromLatin1(stage))
            .arg(widgets.size());
      }
      for (int i = 0; i < widgets.size(); ++i) {
        const QRect rect(widgets.at(i)->mapTo(page, QPoint()), widgets.at(i)->size());
        if (!page->rect().contains(rect)) {
          return QStringLiteral("%1: %2 at %3,%4 %5x%6 does not fit in its %7x%8 page")
              .arg(QString::fromLatin1(stage),
                   widgets.at(i)->metaObject()->className())
              .arg(rect.x())
              .arg(rect.y())
              .arg(rect.width())
              .arg(rect.height())
              .arg(page->width())
              .arg(page->height());
        }
        if (i == 0) {
          continue;
        }
        const QRect above(widgets.at(i - 1)->mapTo(page, QPoint()),
                          widgets.at(i - 1)->size());
        if (above.bottom() >= rect.top()) {
          return QStringLiteral("%1: %2 at %3,%4 %5x%6 overlaps the field above it "
                                "(bottom %7)")
              .arg(QString::fromLatin1(stage),
                   widgets.at(i)->metaObject()->className())
              .arg(rect.x())
              .arg(rect.y())
              .arg(rect.width())
              .arg(rect.height())
              .arg(above.bottom());
        }
      }
      return {};
    };
    QString stackError = verifyStack("before the drag");
    QVERIFY2(stackError.isEmpty(), qPrintable(stackError));

    dragGrip(grip, QPoint(0, 150));
    stackError = verifyStack("after growing the path list");
    QVERIFY2(stackError.isEmpty(), qPrintable(stackError));
    dragGrip(grip, QPoint(0, -240));
    stackError = verifyStack("after shrinking the path list");
    QVERIFY2(stackError.isEmpty(), qPrintable(stackError));
  }

  // The Exclusions tab with every field filled: a layout change that squeezes a
  // pane, or a grip painted over a neighbour, shows up in the image.
  void exclusionsTabSnapshot() {
    SettingsDialog dialog;
    dialog.resize(620, 560);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    auto *tabs = dialog.findChild<QTabWidget *>();
    QVERIFY(tabs && tabs->count() > 1);
    tabs->setCurrentIndex(1);
    QApplication::processEvents();

    QWidget *page = tabs->widget(1);
    QVERIFY(page);
    auto *prefixes = page->findChild<CommonUi::PathListEditor *>();
    QVERIFY(prefixes);
    // Directories every Linux install has, so the rows stay valid (not the
    // error colour) on any machine that runs the snapshot.
    prefixes->setPaths({QStringLiteral("/proc"), QStringLiteral("/sys"),
                        QStringLiteral("/dev")});
    QList<CommonUi::ResizableTextEdit *> edits =
        page->findChildren<CommonUi::ResizableTextEdit *>();
    QCOMPARE(edits.size(), 2);
    std::sort(edits.begin(), edits.end(), [page](QWidget *left, QWidget *right) {
      return left->mapTo(page, QPoint()).y() < right->mapTo(page, QPoint()).y();
    });
    edits.at(0)->setItems({QStringLiteral(".cache"), QStringLiteral("**/node_modules"),
                           QStringLiteral("*.tmp")});
    edits.at(1)->setItems({QStringLiteral(".git"), QStringLiteral("target"),
                           QStringLiteral("dist")});
    QApplication::processEvents();

    const QString snapshotError =
        compareSnapshot(QStringLiteral("exclusions-tab"), page->grab().toImage());
    QVERIFY2(snapshotError.isEmpty(), qPrintable(snapshotError));
  }

  void previewUsesStatusTextWithoutAWarningNotice() {
    MainWindow window;
    SearchWindowWidgets widgets(window);
    QVERIFY(search);
    auto *status = widgets.status;
    auto *notice = widgets.warningNotice;
    QVERIFY(status && notice);
    deliver({"/recent"}, nullptr, true);
    QTRY_VERIFY(status->text().contains(QStringLiteral("Index preview")));
    QVERIFY(notice->isHidden());

    deliver({"/recent", "/other"});
    QTRY_VERIFY(status->text().contains(QStringLiteral("2 of 2 matches")));
    QVERIFY(notice->isHidden());
  }

  void liveFdProgressShowsCompletedDisksAndNamesPendingDisks() {
    MainWindow window;
    SearchWindowWidgets widgets(window);
    auto *model = widgets.model;
    auto *warning = widgets.warningBar;
    auto *notice = widgets.warningNotice;
    auto *backend = widgets.backend;
    QVERIFY(model && warning && notice && backend && search);
    backend->setCurrentIndex(1);

    deliver({"/fast-disk/first.txt"},
            "Live fd is still searching these disks; their results are not shown yet: "
            "/slow-disk.");
    QTRY_COMPARE(model->rowCount(), 1);
    QVERIFY(!notice->isHidden());
    QVERIFY(warning->text().contains(QStringLiteral("/slow-disk")));

    deliver({"/fast-disk/first.txt", "/another-disk/second.txt"},
            "Live fd is still searching these disks; their results are not shown yet: "
            "/slowest-disk.");
    QTRY_COMPARE(model->rowCount(), 2);
    QVERIFY(warning->text().contains(QStringLiteral("/slowest-disk")));
    QVERIFY(!warning->text().contains(QStringLiteral("/slow-disk")));

    deliver({"/fast-disk/first.txt", "/another-disk/second.txt", "/slowest-disk/third.txt"});
    QTRY_COMPARE(model->rowCount(), 3);
    QVERIFY(notice->isHidden());

    deliver({"/slow-disk/first.txt"},
            "Live fd is still searching these disks; their results are not shown yet: "
            "/another-slow-disk.");
    QTRY_VERIFY(!notice->isHidden());
    backend->setCurrentIndex(0);
    QVERIFY(QMetaObject::invokeMethod(&window, "triggerSearch", Qt::DirectConnection));
    QVERIFY(notice->isHidden());
  }

  /// The warning strip lives under the results. The callout it replaced sat
  /// between the search field and the table, so every arriving or clearing
  /// warning pushed the rows down while the user was clicking them.
  void warningNoticeSitsBelowTheResultsAndKeepsRowsInPlace() {
    MainWindow window;
    SearchWindowWidgets widgets(window);
    window.resize(900, 520);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *table = widgets.table;
    auto *model = widgets.model;
    auto *notice = widgets.warningNotice;
    auto *warning = widgets.warningBar;
    QVERIFY(table && model && notice && warning && search);

    deliver({"/first", "/second", "/third"});
    QTRY_COMPARE(model->rowCount(), 3);
    const QPoint tableTop = table->mapTo(&window, QPoint(0, 0));
    QVERIFY(notice->isHidden());

    deliver({"/first", "/second", "/third"},
            "Live fd is still searching these disks; their results are not shown yet: "
            "/slow-disk.");
    QTRY_VERIFY(!notice->isHidden());
    // The rows did not move when the warning appeared.
    QCOMPARE(table->mapTo(&window, QPoint(0, 0)), tableTop);
    const QRect tableRect(tableTop, table->size());
    const QRect noticeRect(notice->mapTo(&window, QPoint(0, 0)), notice->size());
    QVERIFY2(noticeRect.top() >= tableRect.bottom() + 1,
             qPrintable(QStringLiteral("notice at %1, table ends at %2")
                            .arg(noticeRect.top())
                            .arg(tableRect.bottom())));
    QVERIFY(!noticeRect.intersects(tableRect));

    // The notice does not cover the rows: the row under the pointer is still
    // the row the click selects.
    const QPoint rowCenter = table->visualRect(model->index(1, SearchModel::ColName)).center();
    QTest::mouseClick(table->viewport(), Qt::LeftButton, Qt::NoModifier, rowCenter);
    QCOMPARE(table->currentIndex().row(), 1);

    // Persistent: nothing takes it away while the scan still reports it.
    QTest::qWait(250);
    QVERIFY(!notice->isHidden());
    QVERIFY(warning->text().contains(QStringLiteral("/slow-disk")));

    // A response with no warning clears it.
    deliver({"/first", "/second", "/third"});
    QTRY_VERIFY(notice->isHidden());
  }

  void refreshDropsAlreadyQueuedResults() {
    MainWindow window;
    SearchWindowWidgets widgets(window);
    auto *model = widgets.model;
    QVERIFY(model && search);
    deliver({"/old"});
    QVERIFY(QMetaObject::invokeMethod(&window, "triggerSearch", Qt::DirectConnection));
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QCOMPARE(model->rowCount(), 0);
    deliver({"/current"});
    QTRY_COMPARE(model->rowCount(), 1);
    QCOMPARE(model->index(0, SearchModel::ColName).data().toString(), QString("/current"));
  }

  void warmRefreshKeepsTheSelectedPathAndDropsVanishedSelection() {
    MainWindow window;
    SearchWindowWidgets widgets(window);
    auto *table = widgets.table;
    QVERIFY(table && search);
    deliver({"/first", "/chosen", "/also-chosen"});
    QTRY_COMPARE(table->model()->rowCount(), 3);
    table->selectRow(1);
    table->selectionModel()->select(table->model()->index(2, 0),
                                    QItemSelectionModel::Select | QItemSelectionModel::Rows);
    deliver({"/also-chosen", "/first", "/chosen"});
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QCOMPARE(table->selectionModel()->selectedRows().size(), 2);
    QCOMPARE(table->currentIndex().data(SearchModel::FullPathRole).toString(), QString("/chosen"));
    QVERIFY(table->selectionModel()->isRowSelected(0));
    QVERIFY(table->selectionModel()->isRowSelected(2));

    deliver({"/different"});
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QCOMPARE(table->model()->rowCount(), 1);
    QVERIFY(table->selectionModel()->selectedRows().isEmpty());
    QVERIFY(!table->currentIndex().isValid());
  }

  void closingWhileIndexingReleasesTheWindow() {
    {
      MainWindow window;
      QVERIFY(QMetaObject::invokeMethod(&window, "reindexHdd", Qt::DirectConnection));
      QVERIFY(crawlStarted.tryAcquire(1, 5000));
    }
    QVERIFY(!search);
    finishCrawl.release();
    QVERIFY(crawlReturned.tryAcquire(1, 5000));
    QCoreApplication::processEvents();
  }

  void successfulRebuildRerunsLatestQueryAndPreservesSelection() {
    MainWindow window;
    SearchWindowWidgets widgets(window);
    auto *table = widgets.table;
    auto *model = widgets.model;
    QVERIFY(table && model && search);
    deliver({"/keep", "/old"});
    QTRY_COMPARE(model->rowCount(), 2);

    int keepRow = -1;
    for (int row = 0; row < model->rowCount(); ++row) {
      if (model->itemAt(row)->fullPath == QStringLiteral("/keep")) {
        keepRow = row;
      }
    }
    QVERIFY(keepRow >= 0);
    table->selectRow(keepRow);

    nextCrawlOk = true;
    nextCrawlError.clear();
    const int previousSearchStarts = searchStarts;
    QVERIFY(QMetaObject::invokeMethod(&window, "reindexHdd", Qt::DirectConnection));
    QVERIFY(crawlStarted.tryAcquire(1, 5000));

    QVERIFY(widgets.query && widgets.limit && widgets.fuzzy);
    QSignalBlocker queryBlocker(widgets.query);
    QSignalBlocker limitBlocker(widgets.limit);
    QSignalBlocker fuzzyBlocker(widgets.fuzzy);
    widgets.query->setText(QStringLiteral("new-query"));
    widgets.limit->setText(QStringLiteral("7"));
    widgets.fuzzy->setChecked(true);

    finishCrawl.release();
    QVERIFY(crawlReturned.tryAcquire(1, 5000));
    QTRY_COMPARE(searchStarts, previousSearchStarts + 1);
    QCOMPARE(lastQuery, QStringLiteral("new-query"));
    QCOMPARE(lastLimit, 7U);
    QVERIFY(lastFuzzy);

    deliver({"/other", "/keep"});
    QTRY_COMPARE(model->rowCount(), 2);
    QCOMPARE(table->selectionModel()->selectedRows().size(), 1);
    QCOMPARE(table->currentIndex().data(SearchModel::FullPathRole).toString(), QStringLiteral("/keep"));
  }

  void partialRebuildReportsCoverageAndRefreshesResults() {
    MainWindow window;
    SearchWindowWidgets widgets(window);
    QVERIFY(search);
    nextCrawlOk = false;
    nextCrawlError = "Partial crawl: completed /home, failed /mnt/data (permission denied)";
    const int previousSearchStarts = searchStarts;
    QVERIFY(QMetaObject::invokeMethod(&window, "reindexHdd", Qt::DirectConnection));
    QVERIFY(crawlStarted.tryAcquire(1, 5000));
    finishCrawl.release();
    QVERIFY(crawlReturned.tryAcquire(1, 5000));
    QTRY_COMPARE(searchStarts, previousSearchStarts + 1);
    deliver({"/healthy"}, "Search also incomplete");
    auto *model = widgets.model;
    QVERIFY(model);
    QTRY_COMPARE(model->rowCount(), 1);

    auto *warningBar = widgets.warningBar;
    auto *notice = widgets.warningNotice;
    QVERIFY(warningBar && notice);
    QVERIFY(!notice->isHidden());
    QVERIFY(warningBar->text().contains(QStringLiteral("Search also incomplete")));
    QVERIFY(!warningBar->text().contains(QStringLiteral("Partial crawl:")));

    auto *issueButton = widgets.indexIssueButton;
    QVERIFY(issueButton);
    QVERIFY(!issueButton->isHidden());
    QVERIFY(issueButton->toolTip().contains(QStringLiteral("1 warning")));
    QCOMPARE(lastQuery, QString());
  }

  void tableHeaderSortTogglesRepeatedClicksAndPreservesTheIncomingRank() {
    MainWindow window;
    SearchWindowWidgets widgets(window);
    auto *table = widgets.table;
    QVERIFY(table && search);
    window.show();
    deliver({"/old-ranked-first", "/new-ranked-second"});
    QTRY_COMPARE(table->model()->rowCount(), 2);
    QCOMPARE(table->model()->index(0, SearchModel::ColName).data().toString(),
             QStringLiteral("/old-ranked-first"));

    auto *header = table->horizontalHeader();
    const int column = SearchModel::ColModified;
    const QPoint clickPoint(header->sectionViewportPosition(column) + header->sectionSize(column) / 2,
                            header->height() / 2);
    QTest::mouseClick(header->viewport(), Qt::LeftButton, Qt::NoModifier, clickPoint);
    QCOMPARE(table->model()->index(0, SearchModel::ColName).data().toString(),
             QStringLiteral("/new-ranked-second"));
    QVERIFY(header->isSortIndicatorShown());
    QCOMPARE(header->sortIndicatorSection(), column);
    QCOMPARE(header->sortIndicatorOrder(), Qt::AscendingOrder);

    QTest::mouseClick(header->viewport(), Qt::LeftButton, Qt::NoModifier, clickPoint);
    QCOMPARE(header->sortIndicatorOrder(), Qt::DescendingOrder);
    QCOMPARE(table->model()->index(0, SearchModel::ColName).data().toString(),
             QStringLiteral("/old-ranked-first"));

    QTest::mouseClick(header->viewport(), Qt::LeftButton, Qt::NoModifier, clickPoint);
    QCOMPARE(table->model()->index(0, SearchModel::ColName).data().toString(),
             QStringLiteral("/new-ranked-second"));
    QCOMPARE(header->sortIndicatorOrder(), Qt::AscendingOrder);

    const int nameColumn = SearchModel::ColName;
    const QPoint nameClickPoint(header->sectionViewportPosition(nameColumn) +
                                    header->sectionSize(nameColumn) / 2,
                                header->height() / 2);
    QTest::mouseClick(header->viewport(), Qt::LeftButton, Qt::NoModifier, nameClickPoint);
    QCOMPARE(header->sortIndicatorSection(), nameColumn);
    QCOMPARE(header->sortIndicatorOrder(), Qt::AscendingOrder);

    QTest::mouseClick(header->viewport(), Qt::LeftButton, Qt::NoModifier, nameClickPoint);
    QCOMPARE(table->model()->index(0, SearchModel::ColName).data().toString(),
             QStringLiteral("/old-ranked-first"));
    QCOMPARE(header->sortIndicatorOrder(), Qt::DescendingOrder);

    const int iconColumn = SearchModel::ColIcon;
    const QPoint iconClickPoint(header->sectionViewportPosition(iconColumn) +
                                    header->sectionSize(iconColumn) / 2,
                                header->height() / 2);
    QTest::mouseClick(header->viewport(), Qt::LeftButton, Qt::NoModifier, iconClickPoint);
    QCOMPARE(header->sortIndicatorSection(), nameColumn);
    QCOMPARE(table->model()->index(0, SearchModel::ColName).data().toString(),
             QStringLiteral("/old-ranked-first"));
  }

  void refreshPreservesSelectionByRawPathIdentity() {
    MainWindow window;
    SearchWindowWidgets widgets(window);
    auto *table = widgets.table;
    auto *model = widgets.model;
    QVERIFY(table && model && search);
    const QByteArray first = QByteArrayLiteral("/fixture/same-") + char(0xff);
    const QByteArray second = QByteArrayLiteral("/fixture/same-") + char(0xfe);
    const char *sameDisplay = "/fixture/same-\xef\xbf\xbd";
    deliverRaw({{sameDisplay, first}, {sameDisplay, second}});
    QTRY_COMPARE(model->rowCount(), 2);
    QCOMPARE(model->itemAt(0)->fullPath, model->itemAt(1)->fullPath);

    int selected = -1;
    for (int row = 0; row < model->rowCount(); ++row) {
      if (model->itemAt(row)->pathIdentity() == second) {
        selected = row;
      }
    }
    QVERIFY(selected >= 0);
    table->selectRow(selected);

    deliverRaw({{sameDisplay, second}, {sameDisplay, first}});
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QCOMPARE(table->selectionModel()->selectedRows().size(), 1);
    QCOMPARE(table->currentIndex().data(SearchModel::PathIdentityRole).toByteArray(), second);
  }

  /// Every row a response carries must reach the table, with the same raw
  /// identity and exactly once, whatever the batch size. A preview response
  /// must not cap or poison the full response that follows it.
  void payloadRowsReachTheModel_data() {
    QTest::addColumn<int>("count");
    QTest::addColumn<bool>("previewFirst");

    for (int count : {0, 1, 2, 9, 1000}) {
      QTest::newRow(qPrintable(QStringLiteral("%1 rows").arg(count))) << count << false;
      QTest::newRow(qPrintable(QStringLiteral("%1 rows after a preview").arg(count)))
          << count << true;
    }
  }

  void payloadRowsReachTheModel() {
    QFETCH(int, count);
    QFETCH(bool, previewFirst);

    MainWindow window;
    SearchWindowWidgets widgets(window);
    auto *model = widgets.model;
    QVERIFY(model && search);

    if (previewFirst) {
      deliverPaths({QByteArrayLiteral("/fixture/recent-preview.txt")}, /*isPreview=*/true);
    }

    std::vector<QByteArray> paths;
    QSet<QByteArray> expected;
    paths.reserve(static_cast<size_t>(count));
    for (int row = 0; row < count; ++row) {
      const QByteArray path =
          QByteArrayLiteral("/fixture/row-") + QByteArray::number(row) + ".txt";
      paths.push_back(path);
      expected.insert(path);
    }
    deliverPaths(paths);

    QTRY_COMPARE(model->rowCount(), count);
    QSet<QByteArray> actual;
    for (int row = 0; row < model->rowCount(); ++row) {
      actual.insert(model->itemAt(row)->pathIdentity());
    }
    QCOMPARE(actual, expected);
  }

  /// A response that arrives after a preview replaces it completely; a second
  /// response replaces the first instead of appending to it.
  void aLaterResponseReplacesTheEarlierOne() {
    MainWindow window;
    SearchWindowWidgets widgets(window);
    auto *model = widgets.model;
    QVERIFY(model && search);

    deliverPaths({QByteArrayLiteral("/fixture/preview-only.txt")}, /*isPreview=*/true);
    QTRY_COMPARE(model->rowCount(), 1);

    deliverPaths({
        QByteArrayLiteral("/fixture/full-a.txt"),
        QByteArrayLiteral("/fixture/full-b.txt"),
        QByteArrayLiteral("/fixture/full-c.txt"),
    });
    QTRY_COMPARE(model->rowCount(), 3);
    for (int row = 0; row < model->rowCount(); ++row) {
      QVERIFY(model->itemAt(row)->fullPath != QStringLiteral("/fixture/preview-only.txt"));
    }

    deliverPaths({QByteArrayLiteral("/fixture/second.txt")});
    QTRY_COMPARE(model->rowCount(), 1);
    QCOMPARE(model->itemAt(0)->fullPath, QStringLiteral("/fixture/second.txt"));
  }

  /// The integer limit the user typed is what the core receives; the window
  /// must not clamp it (a clamp is a silent way to hide results).
  void searchLimitIsForwardedUnchanged_data() {
    QTest::addColumn<QString>("limit");
    QTest::addColumn<uint32_t>("expected");

    QTest::newRow("one") << QStringLiteral("1") << uint32_t(1);
    QTest::newRow("seven") << QStringLiteral("7") << uint32_t(7);
    QTest::newRow("default") << QStringLiteral("1000") << uint32_t(1000);
    QTest::newRow("large") << QStringLiteral("2500") << uint32_t(2500);
  }

  void searchLimitIsForwardedUnchanged() {
    QFETCH(QString, limit);
    QFETCH(uint32_t, expected);

    MainWindow window;
    SearchWindowWidgets widgets(window);
    QVERIFY(widgets.limit);
    widgets.limit->setText(limit);

    QVERIFY(search);
    QVERIFY(QMetaObject::invokeMethod(&window, "triggerSearch", Qt::DirectConnection));
    QCOMPARE(lastLimit, expected);
  }

  /// Every file kind, a symlink target, deprioritization, size and timestamp
  /// survive the C payload -> model adapter.
  void everyFieldOfAResultReachesTheModel() {
    MainWindow window;
    SearchWindowWidgets widgets(window);
    auto *model = widgets.model;
    QVERIFY(model && search);

    const std::vector<EsFileKind> kinds = {
        ES_KIND_FILE,     ES_KIND_DIR,     ES_KIND_SYMLINK, ES_KIND_SYMLINK_DIR,
        ES_KIND_BROKEN_SYMLINK, ES_KIND_HARDLINK, ES_KIND_PIPE, ES_KIND_SOCKET,
        ES_KIND_BLOCK_DEV, ES_KIND_CHAR_DEV, ES_KIND_UNKNOWN,
    };
    std::vector<QByteArray> paths;
    std::vector<QByteArray> targets;
    std::vector<EsResultItem> rows;
    paths.reserve(kinds.size());
    targets.reserve(kinds.size());
    rows.reserve(kinds.size());
    for (size_t index = 0; index < kinds.size(); ++index) {
      paths.push_back(QByteArrayLiteral("/fixture/kind-") + QByteArray::number(int(index)));
      targets.push_back(QByteArrayLiteral("/mnt/target-") + QByteArray::number(int(index)));
    }
    for (size_t index = 0; index < kinds.size(); ++index) {
      EsResultItem row{};
      row.full_path = paths[index].constData();
      row.full_path_bytes = reinterpret_cast<const uint8_t *>(paths[index].constData());
      row.full_path_bytes_len = static_cast<size_t>(paths[index].size());
      row.name = paths[index].constData();
      row.dir = "/fixture";
      row.symlink_target = targets[index].constData();
      row.size_bytes = 1000 + index;
      row.mtime_sec = 1'700'000'000 + int64_t(index);
      row.sort_time_sec = 1'800'000'000 + int64_t(index);
      row.kind = int32_t(kinds[index]);
      row.dolphin_status = int32_t(index % 5);
      row.is_dir = kinds[index] == ES_KIND_DIR || kinds[index] == ES_KIND_SYMLINK_DIR;
      row.deprioritized = index % 3 == 0;
      row.match_priority = index % 2 == 0;
      rows.push_back(row);
    }

    EsSearchResultPayload payload{};
    payload.items = rows.data();
    payload.count = rows.size();
    payload.total_matched = rows.size();
    search->callback(&payload, search->userData);

    QTRY_COMPARE(model->rowCount(), int(kinds.size()));
    for (size_t index = 0; index < kinds.size(); ++index) {
      const auto *item = model->itemAt(int(index));
      QVERIFY(item);
      QCOMPARE(item->pathIdentity(), paths[index]);
      QCOMPARE(item->kind, kinds[index]);
      QCOMPARE(item->symlinkTarget, QString::fromUtf8(targets[index]));
      QCOMPARE(item->sizeBytes, uint64_t(1000 + index));
      QCOMPARE(item->mtimeSec, qint64(1'700'000'000 + int64_t(index)));
      QCOMPARE(item->sortTimeSec, qint64(1'800'000'000 + int64_t(index)));
      QCOMPARE(item->dolphinStatus, EsDolphinStatus(index % 5));
      QCOMPARE(item->deprioritized, index % 3 == 0);
      QCOMPARE(item->matchPriority, index % 2 == 0);
      QCOMPARE(item->isDir, kinds[index] == ES_KIND_DIR || kinds[index] == ES_KIND_SYMLINK_DIR);
    }
  }

  void tabCompletesSearchFiltersAndHistoryBeforeMovingFocus() {
    MainWindow window;
    SearchWindowWidgets widgets(window);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *bar = widgets.searchBar;
    auto *table = widgets.table;
    QVERIFY(bar && table);
    bar->setHistoryEntries({QStringLiteral("cooking"), QStringLiteral("report")});
    bar->setFocus();
    QApplication::processEvents();

    bar->setText(QStringLiteral("r"));
    QCOMPARE(bar->inlineCompletionSuffix(), QStringLiteral("eport"));
    QTest::keyClick(bar, Qt::Key_Tab);
    QCOMPARE(bar->text(), QStringLiteral("report"));
    QVERIFY(bar->hasFocus());

    // Filters take precedence over matching history at 2+ chars.
    bar->setText(QStringLiteral("co"));
    QCOMPARE(bar->inlineCompletionSuffix(), QStringLiteral("ntent:"));
    QTest::keyClick(bar, Qt::Key_Tab);
    QCOMPARE(bar->text(), QStringLiteral("content:"));
    QVERIFY(bar->hasFocus());

    // With no active suggestion, Tab still moves focus to the results table.
    QTest::keyClick(bar, Qt::Key_Tab);
    QTRY_VERIFY(table->hasFocus() || table->viewport()->hasFocus());
  }
};

QTEST_MAIN(SearchWindowTest)
#include "search_window_test.moc"
