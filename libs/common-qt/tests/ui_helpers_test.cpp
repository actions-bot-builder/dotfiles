#include <common-qt/auto_save_buffer.h>
#include <common-qt/button_group.h>
#include <common-qt/clipboard.h>
#include <common-qt/escape_handler.h>
#include <common-qt/entity_list_model.h>
#include <common-qt/icons.h>
#include <common-qt/model_utils.h>
#include <common-qt/multi_token_filter_proxy_model.h>
#include <common-qt/path_utils.h>
#include <common-qt/query_sequence.h>
#include <common-qt/resizable_text_edit.h>
#include <common-qt/search_list_controller.h>
#include <common-qt/small_button.h>
#include <common-qt/status_controller.h>
#include <common-qt/theme.h>

#include <common-qt/widgets.h>
#include <QAbstractItemModelTester>
#include <QStringConverter>
#include <QtTest>

namespace {

const QByteArray kUrl = QByteArrayLiteral("https://example.com/hello?x=1");

class ScopedEnvironmentVariable {
public:
  ScopedEnvironmentVariable(const char *name, const QByteArray &value)
      : m_name(name), m_wasSet(qEnvironmentVariableIsSet(name)), m_previous(qgetenv(name)) {
    qputenv(m_name.constData(), value);
  }

  ~ScopedEnvironmentVariable() {
    if (m_wasSet) {
      qputenv(m_name.constData(), m_previous);
    } else {
      qunsetenv(m_name.constData());
    }
  }

  ScopedEnvironmentVariable(const ScopedEnvironmentVariable &) = delete;
  ScopedEnvironmentVariable &operator=(const ScopedEnvironmentVariable &) = delete;

private:
  QByteArray m_name;
  bool m_wasSet;
  QByteArray m_previous;
};

QByteArray utf16(const QByteArray &ascii, QStringConverter::Encoding encoding) {
  QStringEncoder encoder(encoding);
  return QByteArray(encoder.encode(QString::fromLatin1(ascii)));
}

/// Text as QString holds it after UTF-16 bytes were decoded as UTF-8.
QString nulSeparated(const QByteArray &ascii) {
  QString text;
  for (const char c : ascii) {
    text.append(QChar(c)).append(QChar(0));
  }
  return text;
}

/// The shortcut is parented to the widget it binds to, so it lives there.
void pressEscape(CommonUi::EscapeHandler *handler) {
  auto *shortcut =
      handler->target()->findChild<QShortcut *>(QStringLiteral("commonUiEscapeHandler"));
  QVERIFY(shortcut);
  QVERIFY(QMetaObject::invokeMethod(shortcut, "activated"));
}

struct ListFixture {
  QWidget window;
  QLineEdit *search = new QLineEdit(&window);
  QListWidget *list = new QListWidget(&window);
  CommonUi::SearchListController controller{search, list, &window};

  explicit ListFixture(const QStringList &items) { list->addItems(items); }
};

} // namespace

class UiHelpersTest : public QObject {
  Q_OBJECT

private slots:
  void expandsPaths();
  void formatsPathsForDisplay();
  void formatsByteSizes();
  void iconsResolveFromThemeOrResource();

  void repairsMislabelledUtf16();
  void suppressesHelpersOffscreen();

  void escapeNeedsTwoPresses();
  void handledEscapeDoesNotPrimeClose();

  void searchDownSelectsAndFocusesList();
  void searchEnterActivatesFirstRow();
  void listUpOnFirstRowReturnsToSearch();
  void typingInListForwardsToSearch();

  void copiesSelectedRowsText();
  void searchTokensUseCaseFoldedWhitespace();
  void searchTokensKeepQuotedPhrasesTogether();
  void multiTokenFilterMatchesAcrossRoles();
  void entityListModelMaintainsProxyAndSourceInvariants();
  void multiTokenFilterDefaultsToNonEditable();
  void querySequenceDropsSupersededTokens();

  void autoSaveBufferDebounces();
  void autoSaveBufferFlushIsKeyed();
  void autoSaveBufferDiscardDropsPendingValue();

  void statusControllerRevertsToDefaultText();
  void statusControllerReentrantMessageOwnsItsTimeout();
  void buttonGroupKeepsOneChoiceChecked();
};

void UiHelpersTest::expandsPaths() {
  ScopedEnvironmentVariable testVar("COMMON_QT_TEST_VAR", "value");
  const QString home = QDir::homePath();
  const struct {
    QString input;
    QString expected;
  } cases[] = {
      {QStringLiteral("~"), home},
      {QStringLiteral("~/Documents"), home + QStringLiteral("/Documents")},
      {QStringLiteral("/tmp/$COMMON_QT_TEST_VAR"), QStringLiteral("/tmp/value")},
      {QStringLiteral("/tmp/${COMMON_QT_TEST_VAR}"), QStringLiteral("/tmp/value")},
      {QStringLiteral(" /tmp/x "), QStringLiteral("/tmp/x")},
  };

  for (const auto &entry : cases) {
    QCOMPARE(CommonUi::PathUtils::expand(entry.input), entry.expected);
  }
}

void UiHelpersTest::formatsPathsForDisplay() {
  // expandHome leaves `~user` alone; only a plain `~` is the current user.
  QCOMPARE(CommonUi::PathUtils::expandHome(QStringLiteral("~big")), QStringLiteral("~big"));

  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  QCOMPARE(CommonUi::PathUtils::expand(QUrl::fromLocalFile(dir.path()).toString()), dir.path());

  const QString path = dir.filePath(QStringLiteral("file.txt"));
  QFile file(path);
  QVERIFY(file.open(QIODevice::WriteOnly));
  QCOMPARE(CommonUi::PathUtils::cleanCanonical(dir.path() + "/./file.txt"),
           QFileInfo(path).canonicalFilePath());
  QCOMPARE(CommonUi::PathUtils::cleanCanonical(QStringLiteral("/nope/../x")), QStringLiteral("/x"));

  const QString home = QDir::homePath();
  QCOMPARE(CommonUi::PathUtils::toDisplay(home), QStringLiteral("~"));
  QCOMPARE(CommonUi::PathUtils::toDisplay(home + "/x/y"), QStringLiteral("~/x/y"));
  QCOMPARE(CommonUi::PathUtils::toDisplay(QStringLiteral("/etc/hosts")),
           QStringLiteral("/etc/hosts"));
}

void UiHelpersTest::formatsByteSizes() {
  const struct {
    quint64 bytes;
    QString expected;
  } cases[] = {
      {512, QStringLiteral("512 B")},
      {1536, QStringLiteral("1.5 KB")},
      {5 * 1024 * 1024, QStringLiteral("5.0 MB")},
      {3ULL * 1024 * 1024 * 1024, QStringLiteral("3.00 GB")},
  };

  for (const auto &entry : cases) {
    QCOMPARE(CommonUi::PathUtils::formatBytes(entry.bytes), entry.expected);
  }
}

void UiHelpersTest::iconsResolveFromThemeOrResource() {
  // The bundled icons must be addressable at ":/icons/<file>": the resource
  // alias used to include the source subdirectory, so every custom icon
  // silently loaded as a null QIcon.
  QVERIFY(QFile::exists(QStringLiteral(":/icons/settings-symbolic.svg")));
  QVERIFY(QFile::exists(QStringLiteral(":/icons/calendar-symbolic.svg")));
  QVERIFY(QFile::exists(QStringLiteral(":/icons/trash-symbolic.svg")));
  QVERIFY(QFile::exists(QStringLiteral(":/icons/fluent_arrow_shuffle.svg")));
  QVERIFY(QFile::exists(QStringLiteral(":/icons/fluent_arrow_shuffle_off.svg")));

  // Every helper resolves at least the style's standard icon when the desktop
  // theme provides none, so no button is ever left with an empty glyph.
  const QList<QIcon> icons = {
      CommonUi::Icons::openFolder(), CommonUi::Icons::settings(), CommonUi::Icons::refresh(),
      CommonUi::Icons::play(),       CommonUi::Icons::remove(),   CommonUi::Icons::trash(),
      CommonUi::Icons::calendar(),   CommonUi::Icons::video(),    CommonUi::Icons::book(),
      CommonUi::Icons::manga(),      CommonUi::Icons::game(),     CommonUi::Icons::web(),
      CommonUi::Icons::link(),       CommonUi::Icons::shuffle(),  CommonUi::Icons::shuffleOff()};
  for (const QIcon &icon : icons) {
    QVERIFY(!icon.isNull());
  }
}

void UiHelpersTest::repairsMislabelledUtf16() {
  QByteArray withBom = QByteArray::fromHex("fffe") + utf16(kUrl, QStringConverter::Utf16LE);
  QByteArray withNewline = utf16(kUrl, QStringConverter::Utf16LE) + '\n';
  const struct {
    QByteArray input;
    QByteArray expected;
  } cases[] = {
      {utf16(kUrl, QStringConverter::Utf16LE), kUrl},
      {utf16(kUrl, QStringConverter::Utf16BE), kUrl},
      {withBom, kUrl},
      {withNewline, kUrl + '\n'},
  };

  for (const auto &entry : cases) {
    QCOMPARE(CommonUi::Clipboard::normalizeTextBytes(entry.input), entry.expected);
  }

  // NUL-separated text repairs too, and copyText puts the repaired form on the clipboard.
  QCOMPARE(CommonUi::Clipboard::normalizeString(nulSeparated(kUrl)), QString::fromLatin1(kUrl));
  QApplication::clipboard()->clear();
  QVERIFY(CommonUi::Clipboard::copyText(nulSeparated(kUrl)));
  QCOMPARE(QApplication::clipboard()->text(), QString::fromLatin1(kUrl));

  const QByteArray png = QByteArray::fromHex("89504e470d0a1a0a0000000d49484452");
  QCOMPARE(CommonUi::Clipboard::normalizeTextBytes(kUrl), kUrl);
  QCOMPARE(CommonUi::Clipboard::normalizeTextBytes(png), png);
  QCOMPARE(CommonUi::Clipboard::normalizeString(QStringLiteral("a\nb\tc")),
           QStringLiteral("a\nb\tc"));
}

void UiHelpersTest::suppressesHelpersOffscreen() {
  if (CommonUi::Clipboard::waylandCopyAvailable()) {
    return;
  }
  QVERIFY(!CommonUi::Clipboard::copyBytes("bytes", "image/png"));
  QVERIFY(!CommonUi::Notification::sendNotification("title", "body"));
}

void UiHelpersTest::escapeNeedsTwoPresses() {
  QWidget window;
  int closes = 0;
  auto *handler =
      CommonUi::EscapeHandler::install(&window, {.onSingleEscape = [] { return false; },
                                                 .onDoubleEscape = [&closes] { ++closes; },
                                                 .doubleEscapeTimeoutMs = 600});

  pressEscape(handler);
  QCOMPARE(closes, 0);
  pressEscape(handler);
  QCOMPARE(closes, 1);
}

void UiHelpersTest::handledEscapeDoesNotPrimeClose() {
  QWidget window;
  int dismissals = 0;
  int closes = 0;
  auto *handler = CommonUi::EscapeHandler::install(
      &window, {.onSingleEscape = [&dismissals] { return ++dismissals == 1; },
                .onDoubleEscape = [&closes] { ++closes; },
                .doubleEscapeTimeoutMs = 600});

  pressEscape(handler); // handled; restarts the double-escape window
  QCOMPARE(dismissals, 1);
  QCOMPARE(closes, 0);

  pressEscape(handler); // unhandled; primes the close
  QCOMPARE(closes, 0);

  pressEscape(handler);
  QCOMPARE(closes, 1);
}

void UiHelpersTest::searchDownSelectsAndFocusesList() {
  ListFixture fixture({QStringLiteral("one"), QStringLiteral("two")});
  fixture.controller.setOptions(
      {.searchNavigationMovesSelection = true, .focusListOnSearchNavigation = true});

  QTest::keyClick(fixture.search, Qt::Key_Down);

  QCOMPARE(fixture.list->currentRow(), 0);
  QVERIFY(fixture.list->hasFocus() || fixture.window.focusWidget() == fixture.list);
}

void UiHelpersTest::searchEnterActivatesFirstRow() {
  ListFixture fixture({QStringLiteral("one"), QStringLiteral("two")});
  QSignalSpy activated(&fixture.controller, &CommonUi::SearchListController::activated);

  QTest::keyClick(fixture.search, Qt::Key_Return);

  QCOMPARE(activated.count(), 1);
  QCOMPARE(activated.first().first().toModelIndex().row(), 0);
}

void UiHelpersTest::listUpOnFirstRowReturnsToSearch() {
  ListFixture fixture({QStringLiteral("one"), QStringLiteral("two")});
  fixture.search->setFocus();
  fixture.list->setCurrentRow(0);
  fixture.list->setFocus();

  QTest::keyClick(fixture.list, Qt::Key_Up);

  QCOMPARE(fixture.window.focusWidget(), static_cast<QWidget *>(fixture.search));
}

void UiHelpersTest::typingInListForwardsToSearch() {
  ListFixture fixture({QStringLiteral("alpha")});
  fixture.list->setFocus();

  QTest::keyClick(fixture.list, Qt::Key_A);

  QCOMPARE(fixture.search->text(), QStringLiteral("a"));
  QCOMPARE(fixture.window.focusWidget(), static_cast<QWidget *>(fixture.search));
}

void UiHelpersTest::copiesSelectedRowsText() {
  QApplication::clipboard()->clear();
  QListWidget list;
  for (const QString &text :
       {QStringLiteral("first"), QStringLiteral("second"), QStringLiteral("third")}) {
    auto *item = new QListWidgetItem(text, &list);
    item->setData(Qt::UserRole + 1, text.toUpper());
  }

  list.selectionModel()->select(list.model()->index(2, 0), QItemSelectionModel::ClearAndSelect);
  list.selectionModel()->select(list.model()->index(0, 0), QItemSelectionModel::Select);
  QVERIFY(CommonUi::ModelUtils::copySelectedRowsText(&list, Qt::UserRole + 1));
  QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("FIRST\nTHIRD"));

  // Nothing selected: the current row is copied instead.
  list.clearSelection();
  list.setCurrentRow(1);
  QVERIFY(CommonUi::ModelUtils::copySelectedRowsText(&list));
  QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("second"));

  list.clearSelection();
  QVERIFY(!CommonUi::ModelUtils::copySelectedRowsText(nullptr));
}

void UiHelpersTest::searchTokensUseCaseFoldedWhitespace() {
  QCOMPARE(CommonUi::ModelUtils::searchTokens(QStringLiteral("  A\tB\nC  ")),
           QStringList({QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("c")}));
  QCOMPARE(CommonUi::ModelUtils::searchTokens(QStringLiteral("   ")), QStringList());
}

void UiHelpersTest::searchTokensKeepQuotedPhrasesTogether() {
  // A quoted phrase is one term even though it contains whitespace, and the
  // field prefix outside the quotes stays attached to it.
  QCOMPARE(CommonUi::ModelUtils::searchTokens(
               QStringLiteral("author:\"Led Zeppelin\" album:IV")),
           QStringList({QStringLiteral("author:led zeppelin"), QStringLiteral("album:iv")}));

  // Escaped quotes and backslashes belong to the phrase; the backslash itself
  // is not part of the search term.
  QCOMPARE(CommonUi::ModelUtils::searchTokens(
               QStringLiteral("\"a \\\"b\\\" c\" back\\\\slash")),
           QStringList({QStringLiteral("a \"b\" c"), QStringLiteral("back\\\\slash")}));

  // An unmatched quote keeps the remaining words in the same term, and empty
  // quotes produce no term.
  QCOMPARE(CommonUi::ModelUtils::searchTokens(QStringLiteral("\"open phrase ")),
           QStringList({QStringLiteral("open phrase ")}));
  QCOMPARE(CommonUi::ModelUtils::searchTokens(QStringLiteral("\"\" plain")),
           QStringList({QStringLiteral("plain")}));

  // A backslash outside quotes is literal, and a dangling backslash inside
  // quotes is not silently dropped.
  QCOMPARE(CommonUi::ModelUtils::searchTokens(QStringLiteral("C:\\path\"tail\\")),
           QStringList({QStringLiteral("c:\\pathtail\\")}));
}

void UiHelpersTest::multiTokenFilterMatchesAcrossRoles() {
  QStandardItemModel source;
  auto *first = new QStandardItem(QStringLiteral("Blue Planet"));
  first->setData(QStringLiteral("Documentary"), Qt::UserRole + 1);
  source.appendRow(first);
  source.appendRow(new QStandardItem(QStringLiteral("Planet Earth")));

  CommonUi::MultiTokenFilterProxyModel proxy;
  proxy.setSourceModel(&source);
  QAbstractItemModelTester sourceTester(&source);
  QAbstractItemModelTester proxyTester(&proxy);
  proxy.setSearchRoles({Qt::DisplayRole, Qt::UserRole + 1});
  proxy.setSearchText(QStringLiteral("BLUE documentary"));

  QCOMPARE(proxy.rowCount(), 1);
  QCOMPARE(proxy.mapToSource(proxy.index(0, 0)).row(), 0);
}

void UiHelpersTest::entityListModelMaintainsProxyAndSourceInvariants() {
  CommonUi::EntityListModel<QString> model;
  model.setRowBuilder([](const QString &value) { return new QStandardItem(value); });
  QAbstractItemModelTester tester(&model);

  model.setEntities({QStringLiteral("alpha"), QStringLiteral("beta")});
  QCOMPARE(model.rowCount(), 2);
  model.appendEntity(QStringLiteral("gamma"));
  QCOMPARE(model.rowCount(), 3);
  QVERIFY(model.removeEntityAt(1));
  QCOMPARE(model.rowCount(), 2);
  QCOMPARE(*model.entityAt(1), QStringLiteral("gamma"));
}

void UiHelpersTest::multiTokenFilterDefaultsToNonEditable() {
  QStandardItemModel source;
  source.appendRow(new QStandardItem(QStringLiteral("Item")));

  CommonUi::MultiTokenFilterProxyModel proxy;
  proxy.setSourceModel(&source);

  QVERIFY(!proxy.isEditable());
  QVERIFY(!(proxy.flags(proxy.index(0, 0)) & Qt::ItemIsEditable));

  proxy.setEditable(true);
  QVERIFY(proxy.isEditable());
  QVERIFY(proxy.flags(proxy.index(0, 0)) & Qt::ItemIsEditable);
}

void UiHelpersTest::querySequenceDropsSupersededTokens() {
  CommonUi::QuerySequence sequence;
  const quint64 first = sequence.next();
  const quint64 second = sequence.next();

  QVERIFY(sequence.isCurrent(second));
  QVERIFY(!sequence.isCurrent(first));
  QVERIFY(!sequence.isCurrent(0));

  sequence.invalidate();
  QVERIFY(!sequence.isCurrent(second));
  QVERIFY(sequence.isCurrent(sequence.next()));
}

void UiHelpersTest::autoSaveBufferDebounces() {
  QList<QPair<QString, QString>> commits;
  CommonUi::AutoSaveBuffer<QString> buffer(
      20, [&commits](const QString &key, const QString &value) { commits.append({key, value}); });

  buffer.stage(QStringLiteral("a"), QStringLiteral("1"));
  buffer.stage(QStringLiteral("a"), QStringLiteral("2"));
  QVERIFY(buffer.isDirty(QStringLiteral("a")));
  QCOMPARE(commits.size(), 0);

  QTRY_COMPARE_WITH_TIMEOUT(commits.size(), 1, 2000);
  QCOMPARE(commits.first(), qMakePair(QStringLiteral("a"), QStringLiteral("2")));
  QVERIFY(!buffer.isDirty(QStringLiteral("a")));
}

void UiHelpersTest::autoSaveBufferFlushIsKeyed() {
  QList<QPair<QString, QString>> commits;
  CommonUi::AutoSaveBuffer<QString> buffer(
      5000, [&commits](const QString &key, const QString &value) { commits.append({key, value}); });

  // The pending text still belongs to the item it was typed for.
  buffer.stage(QStringLiteral("first"), QStringLiteral("typed"));
  buffer.stage(QStringLiteral("second"), QStringLiteral("later"));
  buffer.flushNow();

  QStringList written;
  for (const auto &commit : commits) {
    written.append(commit.first + '=' + commit.second);
  }
  QCOMPARE(written, QStringList({QStringLiteral("first=typed"), QStringLiteral("second=later")}));
  QVERIFY(!buffer.hasPendingWrites());
}

void UiHelpersTest::autoSaveBufferDiscardDropsPendingValue() {
  int commits = 0;
  CommonUi::AutoSaveBuffer<QString> buffer(
      5000, [&commits](const QString &, const QString &) { ++commits; });

  buffer.stage(QStringLiteral("a"), QStringLiteral("1"));
  buffer.discard(QStringLiteral("a"));
  buffer.flushNow();
  QCOMPARE(commits, 0);
}

void UiHelpersTest::statusControllerRevertsToDefaultText() {
  QLabel label;
  CommonUi::StatusController status(&label, CommonUi::TextStyles::Caption);
  status.setDefaultText(QStringLiteral("Ready"));
  QCOMPARE(label.text(), QStringLiteral("Ready"));

  status.showSuccess(QStringLiteral("Saved"), 20);
  QCOMPARE(label.text(), QStringLiteral("Saved"));
  QTRY_COMPARE_WITH_TIMEOUT(label.text(), QStringLiteral("Ready"), 2000);

  // A newer message wins over the pending revert of the previous one.
  status.showError(QStringLiteral("Failed"), 1000);
  status.showWarning(QStringLiteral("Warning"), 1000);
  QTest::qWait(150);
  QCOMPARE(label.text(), QStringLiteral("Warning"));

  status.showError(QStringLiteral("Sticky"), 0);
  QTest::qWait(150);
  QCOMPARE(label.text(), QStringLiteral("Sticky"));

  // The severity is painted as the label's ink role, so it is the palette that
  // carries it - not a stylesheet that would freeze the colour under a theme
  // change.
  QVERIFY(label.styleSheet().isEmpty());
  QCOMPARE(label.palette().color(QPalette::WindowText),
           CommonUi::themeColor(CommonUi::ColorRole::ErrorText));

  status.setDefaultText(QStringLiteral("Updated ready"));
  QCOMPARE(label.text(), QStringLiteral("Sticky"));
  status.revert();
  QCOMPARE(label.text(), QStringLiteral("Updated ready"));
}

void UiHelpersTest::statusControllerReentrantMessageOwnsItsTimeout() {
  QLabel label;
  CommonUi::StatusController status(&label);
  status.setDefaultText(QStringLiteral("Ready"));

  bool replaced = false;
  connect(&status, &CommonUi::StatusController::messageShown, &status,
          [&](CommonUi::StatusController::Severity severity) {
            if (!replaced && severity == CommonUi::StatusController::Severity::Success) {
              replaced = true;
              status.showError(QStringLiteral("Newer"), 300);
            }
          });

  status.showSuccess(QStringLiteral("Older"), 20);
  QVERIFY(replaced);
  QCOMPARE(label.text(), QStringLiteral("Newer"));
  QTest::qWait(50);
  QCOMPARE(label.text(), QStringLiteral("Newer"));
  QTRY_COMPARE_WITH_TIMEOUT(label.text(), QStringLiteral("Ready"), 2000);
}

void UiHelpersTest::buttonGroupKeepsOneChoiceChecked() {
  QWidget window;
  auto *group = new CommonUi::ButtonGroup(CommonUi::ButtonSize::S, &window);
  auto *off = group->addButton(QStringLiteral("Off"), 0);
  auto *one = group->addButton(QStringLiteral("1"), 1);
  auto *all = group->addButton(QStringLiteral("All"), 2);

  QVERIFY(off->isCheckable());
  QVERIFY(one->isCheckable());
  QVERIFY(all->isCheckable());

  group->setCheckedId(1);
  QCOMPARE(group->checkedId(), 1);
  QVERIFY(one->isChecked());
  QVERIFY(!off->isChecked());

  group->setCheckedId(-1);
  QCOMPARE(group->checkedId(), -1);
  QVERIFY(!off->isChecked());
  QVERIFY(!one->isChecked());

  QSignalSpy clicked(group, &CommonUi::ButtonGroup::buttonClicked);
  all->click();
  QCOMPARE(clicked.count(), 1);
  QCOMPARE(clicked.first().first().toInt(), 2);
  QCOMPARE(group->checkedId(), 2);
  QVERIFY(all->isChecked());
}

QTEST_MAIN(UiHelpersTest)
#include "ui_helpers_test.moc"
