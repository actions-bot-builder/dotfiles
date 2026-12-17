#include <common-qt/path_list_editor.h>

// Core search-window tests cover search actions and dialog flows without the
// heavyweight full-window integration suite.
#include "mainwindow.h"
#include "search_model.h"
#include "settings_dialog.h"

#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QDir>
#include <QDateTime>
#include <QDialog>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QPair>
#include <QSet>
#include <QSignalBlocker>
#include <QProcess>
#include <QTemporaryDir>
#include <QTimer>
#include <QTableView>
#include <QUrl>
#include <QList>
#include <QtTest>

#include <chrono>
#include <filesystem>
#include <memory>

#include <fcntl.h>
#include <unistd.h>

namespace {

/// Fixtures live on tmpfs so repeated runs never write test trees to the SSD.
/// The fallback keeps the suite runnable on a machine without /dev/shm.
std::unique_ptr<QTemporaryDir> tmpfsTempDir() {
  auto directory =
      std::make_unique<QTemporaryDir>(QStringLiteral("/dev/shm/everything-search-gui-XXXXXX"));
  if (!directory->isValid()) {
    directory = std::make_unique<QTemporaryDir>();
  }
  return directory;
}

/// A modification time far outside any freshness window, so only the inode
/// change time (which a copy always updates) can reveal the entry.
void setOldMtime(const QString &path) {
  const auto old = std::filesystem::file_time_type::clock::now() - std::chrono::hours(24 * 400);
  std::filesystem::last_write_time(std::filesystem::path(path.toStdString()), old);
}

QString writeConfig(const QString &dataRoot, const QString &indexRoot) {
  const QJsonObject config{
      {QStringLiteral("extra_roots"), QJsonArray{dataRoot}},
      {QStringLiteral("exclude_patterns"), QJsonArray{}},
      {QStringLiteral("excluded_editor_extensions"), QJsonArray{}},
      {QStringLiteral("exclude_path_prefixes"), QJsonArray{}},
      {QStringLiteral("fd_changed_within"), QStringLiteral("7d")},
      {QStringLiteral("hdd_roots"), QJsonArray{}},
      {QStringLiteral("hdd_index_path"), indexRoot},
      {QStringLiteral("follow_symlinks_roots"), QJsonArray{}},
      {QStringLiteral("query_history"), QJsonArray{}},
      {QStringLiteral("deprioritized_folder_names"), QJsonArray{}},
  };
  const QByteArray configBytes = QJsonDocument(config).toJson(QJsonDocument::Compact);
  char *error = nullptr;
  const bool accepted = es_config_set_json(configBytes.constData(), &error);
  const QString errorMessage =
      accepted ? QString() : (error ? QString::fromUtf8(error)
                                    : QStringLiteral("config rejected"));
  es_string_free(error);
  return errorMessage;
}

class ScopedXdgEnvironment {
public:
  explicit ScopedXdgEnvironment(const QString &root) {
    set("HOME", root);
    set("XDG_CONFIG_HOME", QDir(root).filePath(QStringLiteral("config")));
    set("XDG_CACHE_HOME", QDir(root).filePath(QStringLiteral("cache")));
    set("XDG_DATA_HOME", QDir(root).filePath(QStringLiteral("data")));
  }

  ~ScopedXdgEnvironment() {
    for (auto it = m_previous.crbegin(); it != m_previous.crend(); ++it) {
      if (it->second.wasSet) {
        qputenv(it->first.constData(), it->second.value);
      } else {
        qunsetenv(it->first.constData());
      }
    }
  }

  ScopedXdgEnvironment(const ScopedXdgEnvironment &) = delete;
  ScopedXdgEnvironment &operator=(const ScopedXdgEnvironment &) = delete;

private:
  void set(const char *name, const QString &value) {
    m_previous.append({QByteArray(name),
                       {qEnvironmentVariableIsSet(name), qgetenv(name)}});
    qputenv(name, value.toUtf8());
  }

  struct PreviousValue {
    bool wasSet = false;
    QByteArray value;
  };
  QList<QPair<QByteArray, PreviousValue>> m_previous;
};

/// The PDF directories the engine currently holds, as Settings would load
/// them back.
QStringList pdfTextRootsFromEngine() {
  char *json = es_config_get_json();
  if (!json) {
    return {};
  }
  const QJsonObject config = QJsonDocument::fromJson(QByteArray(json)).object();
  es_string_free(json);
  QStringList roots;
  for (const auto &value : config.value(QStringLiteral("pdf_text_roots")).toArray()) {
    roots.append(value.toString());
  }
  return roots;
}

bool modelHasPath(const SearchModel *model, const QString &path) {
  for (int row = 0; row < model->rowCount(); ++row) {
    if (model->itemAt(row)->fullPath == path) {
      return true;
    }
  }
  return false;
}

bool writeFile(const QString &path) {
  QFile file(path);
  return file.open(QIODevice::WriteOnly) && file.write("fixture") == 7;
}

bool writeNativeFile(const QByteArray &path) {
  const int fd = open(path.constData(), O_WRONLY | O_CREAT | O_EXCL, 0600);
  if (fd < 0) {
    return false;
  }
  const bool ok = write(fd, "fixture", 7) == 7;
  close(fd);
  return ok;
}

QLineEdit *queryEdit(MainWindow &window) {
  for (QLineEdit *edit : window.findChildren<QLineEdit *>()) {
    if (edit->placeholderText().startsWith(QStringLiteral("Search"))) {
      return edit;
    }
  }
  return nullptr;
}

QLineEdit *limitEdit(MainWindow &window) {
  for (QLineEdit *edit : window.findChildren<QLineEdit *>()) {
    if (edit->text() == QStringLiteral("1000")) {
      return edit;
    }
  }
  return nullptr;
}

struct SearchCoreWorkspace {
  std::unique_ptr<QTemporaryDir> temporary = tmpfsTempDir();
  QString home;
  QString dataRoot;
  std::unique_ptr<ScopedXdgEnvironment> environment;

  QString initialize() {
    if (!temporary->isValid()) {
      return QStringLiteral("could not create the temporary search workspace");
    }

    home = temporary->path();
    dataRoot = QDir(home).filePath(QStringLiteral("files"));
    environment = std::make_unique<ScopedXdgEnvironment>(home);
    if (!QDir().mkpath(QDir(home).filePath(QStringLiteral("config"))) ||
        !QDir().mkpath(dataRoot)) {
      return QStringLiteral("could not create the search workspace directories");
    }
    return writeConfig(dataRoot, QDir(home).filePath(QStringLiteral("index")));
  }
};

struct SearchWindowCoreWidgets {
  SearchModel *model;
  QLineEdit *query;
  QLineEdit *limit;
  QTableView *table;

  explicit SearchWindowCoreWidgets(MainWindow &window)
      : model(window.findChild<SearchModel *>()), query(queryEdit(window)),
        limit(limitEdit(window)), table(window.findChild<QTableView *>()) {}
};

} // namespace

class SearchWindowCoreTest : public QObject {
  Q_OBJECT

private slots:
  void quotedAccentQueryAtLimitOneShowsTheCoreMatch() {
    SearchCoreWorkspace workspace;
    const QString setupError = workspace.initialize();
    QVERIFY2(setupError.isEmpty(), qPrintable(setupError));
    QVERIFY(writeFile(QDir(workspace.dataRoot).filePath(QStringLiteral("résumé.txt"))));
    QVERIFY(writeFile(QDir(workspace.dataRoot).filePath(QStringLiteral("resume.txt"))));

    MainWindow window;
    SearchWindowCoreWidgets widgets(window);
    QVERIFY(widgets.model && widgets.query && widgets.limit);

    QSignalBlocker queryBlocker(widgets.query);
    QSignalBlocker limitBlocker(widgets.limit);
    widgets.query->setText(QStringLiteral("\"résumé\""));
    widgets.limit->setText(QStringLiteral("1"));
    QVERIFY(QMetaObject::invokeMethod(&window, "triggerSearch", Qt::DirectConnection));

    QTRY_COMPARE_WITH_TIMEOUT(widgets.model->rowCount(), 1, 15000);
    QCOMPARE(widgets.model->itemAt(0)->fullPath,
             QDir(workspace.dataRoot).filePath(QStringLiteral("résumé.txt")));
    QCOMPARE(widgets.model->itemAt(0)->name, QStringLiteral("résumé.txt"));
  }

  void basenameMatchRanksAheadOfPathOnlyMatch() {
    SearchCoreWorkspace workspace;
    const QString setupError = workspace.initialize();
    QVERIFY2(setupError.isEmpty(), qPrintable(setupError));

    const QString basenameHit =
        QDir(workspace.dataRoot).filePath(QStringLiteral("needle-other.txt"));
    const QString pathOnlyHit = QDir(workspace.dataRoot)
                                    .filePath(QStringLiteral("needle-folder/other-newer.txt"));
    QVERIFY(writeFile(basenameHit));
    QVERIFY(QDir().mkpath(QFileInfo(pathOnlyHit).path()));
    QVERIFY(writeFile(pathOnlyHit));
    QFile oldFile(basenameHit);
    QVERIFY(oldFile.open(QIODevice::ReadOnly));
    QVERIFY(oldFile.setFileTime(QDateTime::fromSecsSinceEpoch(1000000000),
                                QFileDevice::FileModificationTime));

    MainWindow window;
    SearchWindowCoreWidgets widgets(window);
    QVERIFY(widgets.model && widgets.query && widgets.limit);

    // The directory itself must not match both terms, or it would be another
    // basename hit and could legitimately outrank the file by recency.
    QSignalBlocker queryBlocker(widgets.query);
    QSignalBlocker limitBlocker(widgets.limit);
    widgets.query->setText(QStringLiteral("needle other"));
    widgets.limit->setText(QStringLiteral("10"));
    QVERIFY(QMetaObject::invokeMethod(&window, "triggerSearch", Qt::DirectConnection));
    QLabel *status = nullptr;
    for (QLabel *label : window.findChildren<QLabel *>()) {
      if (label->text().startsWith(QStringLiteral("Searching")) ||
          label->text().startsWith(QStringLiteral("Showing"))) {
        status = label;
      }
    }
    QVERIFY(status);
    QTRY_VERIFY_WITH_TIMEOUT(status->text().startsWith(QStringLiteral("Showing")), 15000);
    const QString actualPath = widgets.model->rowCount() == 0
                                   ? QStringLiteral("<none>")
                                   : widgets.model->itemAt(0)->fullPath;
    const QString rankingDetail =
        QStringLiteral("shown=%1 expected=%2 priority=%3 mtime=%4")
            .arg(actualPath, basenameHit)
            .arg(widgets.model->rowCount() == 0 ? false
                                                : widgets.model->itemAt(0)->matchPriority)
            .arg(widgets.model->rowCount() == 0 ? 0
                                                : widgets.model->itemAt(0)->sortTimeSec);
    QVERIFY2(actualPath == basenameHit, qPrintable(rankingDetail));
    QVERIFY(QFileInfo(pathOnlyHit).lastModified() > oldFile.fileTime(QFileDevice::FileModificationTime));
  }

  void rawPathIdentityKeepsSameDisplayNamesSeparateWhenTrashSelected() {
    SearchCoreWorkspace workspace;
    const QString setupError = workspace.initialize();
    QVERIFY2(setupError.isEmpty(), qPrintable(setupError));

    const QByteArray duplicatePrefix = QFile::encodeName(workspace.dataRoot) + "/duplicate-";
    const QByteArray invalidFfPath = duplicatePrefix + QByteArray(1, char(0xff)) + ".txt";
    const QByteArray invalidFePath = duplicatePrefix + QByteArray(1, char(0xfe)) + ".txt";
    QVERIFY(writeNativeFile(invalidFfPath));
    QVERIFY(writeNativeFile(invalidFePath));

    MainWindow window;
    SearchWindowCoreWidgets widgets(window);
    QVERIFY(widgets.model && widgets.query && widgets.limit && widgets.table);
    QSignalBlocker queryBlocker(widgets.query);
    QSignalBlocker limitBlocker(widgets.limit);
    widgets.query->setText(QStringLiteral("duplicate"));
    widgets.limit->setText(QStringLiteral("10"));
    QVERIFY(QMetaObject::invokeMethod(&window, "triggerSearch", Qt::DirectConnection));
    QTRY_COMPARE_WITH_TIMEOUT(widgets.model->rowCount(), 2, 15000);
    QCOMPARE(widgets.model->itemAt(0)->fullPath, widgets.model->itemAt(1)->fullPath);
    QVERIFY(widgets.model->itemAt(0)->pathIdentity() != widgets.model->itemAt(1)->pathIdentity());
    QSet<QByteArray> identities{widgets.model->itemAt(0)->pathIdentity(),
                                 widgets.model->itemAt(1)->pathIdentity()};
    QCOMPARE(identities.size(), 2);

    const QModelIndexList draggedRows{widgets.model->index(0, 0),
                                      widgets.model->index(1, 0)};
    std::unique_ptr<QMimeData> mime(widgets.model->mimeData(draggedRows));
    QVERIFY(mime);
    QCOMPARE(mime->urls().size(), 2);
    QSet<QByteArray> uriBytes;
    for (const QUrl &url : mime->urls()) {
      uriBytes.insert(url.toEncoded());
    }
    QCOMPARE(uriBytes.size(), 2);

    int selectedRow = -1;
    for (int row = 0; row < widgets.model->rowCount(); ++row) {
      if (widgets.model->itemAt(row)->pathIdentity() == invalidFePath) {
        selectedRow = row;
      }
    }
    QVERIFY(selectedRow >= 0);
    widgets.table->selectRow(selectedRow);
    bool confirmationClicked = false;
    int dialogChecks = 0;
    QTimer dismissConfirmation;
    dismissConfirmation.setInterval(20);
    connect(&dismissConfirmation, &QTimer::timeout, &window, [&] {
      for (QWidget *widget : QApplication::topLevelWidgets()) {
        auto *dialog = qobject_cast<QDialog *>(widget);
        if (!dialog || !dialog->isVisible()) {
          continue;
        }
        if (QAbstractButton *confirm =
                dialog->findChild<QAbstractButton *>(QStringLiteral("confirmationConfirmButton"))) {
          confirmationClicked = true;
          dismissConfirmation.stop();
          confirm->click();
          return;
        }
      }
      ++dialogChecks;
      if (dialogChecks >= 100) {
        // Keep a broken dialog hook from hanging the suite in QDialog::exec().
        for (QWidget *widget : QApplication::topLevelWidgets()) {
          if (auto *dialog = qobject_cast<QDialog *>(widget); dialog && dialog->isVisible()) {
            dialog->reject();
          }
        }
        dismissConfirmation.stop();
      }
    });
    dismissConfirmation.start();
    QVERIFY(QMetaObject::invokeMethod(&window, "trashSelected", Qt::DirectConnection));
    dismissConfirmation.stop();
    QVERIFY2(confirmationClicked, "confirmation dialog button was not found");
    QVERIFY(access(invalidFePath.constData(), F_OK) != 0);
    QCOMPARE(access(invalidFfPath.constData(), F_OK), 0);

    // Qt cannot map this name back through QString, so remove the survivor by
    // the raw bytes it was created with; otherwise the tmpfs fixture tree
    // (and with it the QTemporaryDir) cannot be cleaned up.
    QCOMPARE(unlink(invalidFfPath.constData()), 0);
  }

  /// The launch view is the recent-entries view. A folder copied in after the
  /// search ran must appear as a recent item, even with its source timestamps
  /// preserved (`cp -a`), which hides it from every mtime-based pass. The
  /// folder row itself has no file inside to leak it in: only the directory
  /// half of the recent scan can find it.
  void emptyQueryListsAFolderCopiedInAfterTheSearchStarted() {
    const auto temporary = tmpfsTempDir();
    QVERIFY(temporary->isValid());
    if (!temporary->path().startsWith(QStringLiteral("/dev/shm"))) {
      QSKIP("no tmpfs at /dev/shm; this test needs one to keep fixtures off the SSD");
    }

    const QString home = temporary->path();
    const QString dataRoot = QDir(home).filePath(QStringLiteral("files"));
    QVERIFY(QDir().mkpath(dataRoot));
    QVERIFY(writeFile(QDir(dataRoot).filePath(QStringLiteral("seed.txt"))));

    // A source tree with old timestamps, the shape a `cp -a` copy keeps.
    const QString sourceTree = QDir(home).filePath(QStringLiteral("outside/copied-old-tree"));
    const QString nested = QDir(sourceTree).filePath(QStringLiteral("nested"));
    QVERIFY(QDir().mkpath(nested));
    QVERIFY(writeFile(QDir(sourceTree).filePath(QStringLiteral("2020-note.txt"))));
    QVERIFY(writeFile(QDir(nested).filePath(QStringLiteral("2021-note.txt"))));
    setOldMtime(QDir(sourceTree).filePath(QStringLiteral("2020-note.txt")));
    setOldMtime(QDir(nested).filePath(QStringLiteral("2021-note.txt")));
    setOldMtime(nested);
    setOldMtime(sourceTree);

    ScopedXdgEnvironment xdgEnvironment(home);
    Q_UNUSED(xdgEnvironment);
    const QString configError = writeConfig(dataRoot, QDir(home).filePath(QStringLiteral("index")));
    QVERIFY2(configError.isEmpty(), qPrintable(configError));

    MainWindow window;
    auto *model = window.findChild<SearchModel *>();
    QVERIFY(model);
    // Wait for the launch search to answer, then copy while the window lives.
    QTRY_VERIFY_WITH_TIMEOUT(model->rowCount() >= 1, 15000);

    QProcess copy;
    copy.start(QStringLiteral("cp"),
               {QStringLiteral("-a"), sourceTree, dataRoot});
    QVERIFY(copy.waitForFinished(15000));
    QCOMPARE(copy.exitCode(), 0);
    const QString copiedTree = QDir(dataRoot).filePath(QStringLiteral("copied-old-tree"));

    QVERIFY(QMetaObject::invokeMethod(&window, "triggerSearch", Qt::DirectConnection));
    QTRY_VERIFY_WITH_TIMEOUT(modelHasPath(model, copiedTree), 15000);
    QTRY_VERIFY_WITH_TIMEOUT(
        modelHasPath(model, QDir(copiedTree).filePath(QStringLiteral("2020-note.txt"))), 15000);

    // Folders-only (`type:dir`, Ctrl+3) with an empty query is the same recent
    // view restricted to directories.
    QCheckBox *foldersOnly = nullptr;
    for (QCheckBox *check : window.findChildren<QCheckBox *>()) {
      if (check->text() == QStringLiteral("Search folders only")) {
        foldersOnly = check;
      }
    }
    QVERIFY(foldersOnly);
    foldersOnly->setChecked(true);
    // Wait for the new response itself: until it arrives the table still shows
    // the previous (all-kinds) rows.
    const auto foldersOnlyViewHasCopiedTree = [&]() {
      if (model->rowCount() == 0) {
        return false;
      }
      bool found = false;
      for (int row = 0; row < model->rowCount(); ++row) {
        if (!model->itemAt(row)->isDir) {
          return false;
        }
        found = found || model->itemAt(row)->fullPath == copiedTree;
      }
      return found;
    };
    QTRY_VERIFY_WITH_TIMEOUT(foldersOnlyViewHasCopiedTree(), 15000);
  }

  /// The PDF text option is saved where the indexer reads it: a directory in
  /// the Settings list becomes `pdf_text_roots`, and removing it is saved as an
  /// empty list, which is how the feature is turned off.
  void settingsDialogPersistsPdfTextRoots() {
    const auto temporary = tmpfsTempDir();
    QVERIFY(temporary->isValid());
    const QString home = temporary->path();
    QVERIFY(QDir().mkpath(QDir(home).filePath(QStringLiteral("config"))));
    const QString dataRoot = QDir(home).filePath(QStringLiteral("files"));
    QVERIFY(QDir().mkpath(dataRoot));
    ScopedXdgEnvironment xdgEnvironment(home);
    Q_UNUSED(xdgEnvironment);
    const QString configError = writeConfig(dataRoot, QDir(home).filePath(QStringLiteral("index")));
    QVERIFY2(configError.isEmpty(), qPrintable(configError));

    const QString books = QDir(home).filePath(QStringLiteral("books"));
    QVERIFY(QDir().mkpath(books));
    // Each save needs a fresh dialog: the base runs its handlers once per
    // instance.
    const auto saveWith = [&](const QStringList &roots,
                              const QStringList &expected) -> QString {
      SettingsDialog dialog;
      auto *pdfRoots =
          dialog.findChild<CommonUi::PathListEditor *>(QStringLiteral("pdfTextRoots"));
      if (!pdfRoots) {
        return QStringLiteral("settings dialog has no PDF roots editor");
      }
      pdfRoots->setPaths(roots);
      if (!dialog.saveNow()) {
        return QStringLiteral("settings dialog did not save PDF roots");
      }
      const QStringList actual = pdfTextRootsFromEngine();
      if (actual != expected) {
        return QStringLiteral("saved PDF roots were [%1], expected [%2]")
            .arg(actual.join(QStringLiteral(", ")),
                 expected.join(QStringLiteral(", ")));
      }
      return {};
    };

    QString saveError = saveWith({}, {});
    QVERIFY2(saveError.isEmpty(), qPrintable(saveError));
    saveError = saveWith({books}, {books});
    QVERIFY2(saveError.isEmpty(), qPrintable(saveError));
    saveError = saveWith({}, {});
    QVERIFY2(saveError.isEmpty(), qPrintable(saveError));
  }
};

QTEST_MAIN(SearchWindowCoreTest)
#include "search_window_core_test.moc"
