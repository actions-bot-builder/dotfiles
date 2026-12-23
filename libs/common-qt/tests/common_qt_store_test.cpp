#include <common-qt/app_config.h>
#include <common-qt/json_store.h>

#include <common-qt/widgets.h>
#include <QFile>
#include <QJsonDocument>
#include <QProcess>
#include <QTest>

#include <limits>

namespace {

struct RevisionedConfig : CommonUi::AppConfigBase<RevisionedConfig> {
  static constexpr int kDataRevision = 2;
  QString name;

  static const auto &jsonFields() {
    using CommonUi::JsonMapping::field;
    static const auto fields = std::tuple{field("name", &RevisionedConfig::name)};
    return fields;
  }
};

struct TwoFieldConfig : CommonUi::AppConfigBase<TwoFieldConfig> {
  static constexpr int kDataRevision = 1;
  QString name;
  QString other;

  static const auto &jsonFields() {
    using CommonUi::JsonMapping::field;
    static const auto fields = std::tuple{field("name", &TwoFieldConfig::name),
                                          field("other", &TwoFieldConfig::other)};
    return fields;
  }
};

struct ComparableProbe {
  QString name;
  std::optional<int> rank;
  QDateTime at;
  bool flag = false;

  static const auto &jsonFields() {
    using CommonUi::JsonMapping::field;
    static const auto fields =
        std::tuple{field("name", &ComparableProbe::name), field("rank", &ComparableProbe::rank),
                   field("at", &ComparableProbe::at), field("flag", &ComparableProbe::flag)};
    return fields;
  }
};

struct WideIntegerProbe {
  qint64 signedValue = 0;
  long long longLongValue = 0;
  int smallValue = 0;

  static const auto &jsonFields() {
    using CommonUi::JsonMapping::field;
    static const auto fields =
        std::tuple{field("signed", &WideIntegerProbe::signedValue),
                   field("long-long", &WideIntegerProbe::longLongValue),
                   field("small", &WideIntegerProbe::smallValue)};
    return fields;
  }
};

QByteArray fileBytes(const QString &path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

class ScopedXdgDirs {
public:
  explicit ScopedXdgDirs(const QString &root) {
    m_previousConfig = qgetenv("XDG_CONFIG_HOME");
    m_previousData = qgetenv("XDG_DATA_HOME");
    m_hadConfig = qEnvironmentVariableIsSet("XDG_CONFIG_HOME");
    m_hadData = qEnvironmentVariableIsSet("XDG_DATA_HOME");
    qputenv("XDG_CONFIG_HOME", QDir(root + "/config").absolutePath().toUtf8());
    qputenv("XDG_DATA_HOME", QDir(root + "/data").absolutePath().toUtf8());
  }

  ~ScopedXdgDirs() {
    m_hadConfig ? qputenv("XDG_CONFIG_HOME", m_previousConfig)
                : qunsetenv("XDG_CONFIG_HOME");
    m_hadData ? qputenv("XDG_DATA_HOME", m_previousData)
              : qunsetenv("XDG_DATA_HOME");
  }

private:
  QByteArray m_previousConfig;
  QByteArray m_previousData;
  bool m_hadConfig = false;
  bool m_hadData = false;
};

} // namespace

/// JSON persistence, shared config updates, XDG paths and saved window state.
class JsonStoreTest : public QObject {
  Q_OBJECT

private slots:
  void resolvesXdgDirectories();
  void comparesEveryMappedField();
  void roundTripsWideIntegersExactly();
  void readsUnreadableFilesAsEmptyObject();
  void writesAtomicallyAndCreatesParentDirectories();
  void failedAtomicWritePreservesExistingFile();
  void reportsReadErrors();
  void reportsWriteErrors();
  void updatePreservesExistingKeys();
  void updatesAreSerializedAcrossProcesses();
  void conditionalUpdateCanDeclineWithoutRewriting();
  void hostConfigPathIsScopedToThisMachine();
  void dataRevisionRejectsCorruptMarkers();
  void saveSharedKeepsUnknownKeysAndStampsRevision();
  void saveSharedRefusesANewerRevision();
  void mergeListEditKeepsConcurrentAdditions();
  void appConfigSavesThroughSaveShared();
  void appConfigPatchesOnlyChangedFields();
  void appConfigReportsUnwritableTarget();
};

void JsonStoreTest::resolvesXdgDirectories() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  ScopedXdgDirs xdg(directory.path());

  QCOMPARE(CommonUi::JsonStore::configDir("app"),
           directory.path() + "/config/app");
  QCOMPARE(CommonUi::JsonStore::dataDir("app"),
           directory.path() + "/data/app");
  QCOMPARE(CommonUi::JsonStore::configPath("app", "config.json"),
           directory.path() + "/config/app/config.json");
  QCOMPARE(CommonUi::JsonStore::dataPath("app", "cache.json"),
           directory.path() + "/data/app/cache.json");
}

/// `equals()` must compare every member the table names: a field the struct
/// gained but the check forgot would silently stop refreshes.
void JsonStoreTest::comparesEveryMappedField() {
  ComparableProbe a;
  a.name = QStringLiteral("Example Series A");
  a.rank = 2;
  a.at = QDateTime::fromString(QStringLiteral("2026-11-25T10:00:00Z"), Qt::ISODate);
  a.flag = true;
  const auto same = [](const ComparableProbe &left, const ComparableProbe &right) {
    return CommonUi::JsonMapping::equals(left, right, ComparableProbe::jsonFields());
  };

  ComparableProbe b = a;
  QVERIFY(same(a, b));

  b = a;
  b.name = QStringLiteral("Example Series A (2025)");
  QVERIFY(!same(a, b));

  b = a;
  b.rank = std::nullopt;
  QVERIFY(!same(a, b));

  b = a;
  b.at = a.at.addSecs(1);
  QVERIFY(!same(a, b));

  b = a;
  b.flag = false;
  QVERIFY(!same(a, b));
}

void JsonStoreTest::roundTripsWideIntegersExactly() {
  const QList<qint64> values = {
      (qint64{1} << 53) + 1,
      std::numeric_limits<qint64>::min(),
      std::numeric_limits<qint64>::max(),
  };

  for (const qint64 value : values) {
    WideIntegerProbe original;
    original.signedValue = value;
    original.longLongValue = static_cast<long long>(value);
    original.smallValue = 37;

    const QJsonObject encoded =
        CommonUi::JsonMapping::toObject(original, WideIntegerProbe::jsonFields());
    const QByteArray bytes = QJsonDocument(encoded).toJson(QJsonDocument::Compact);
    const QJsonObject parsed = QJsonDocument::fromJson(bytes).object();
    WideIntegerProbe decoded;
    CommonUi::JsonMapping::readInto(parsed, decoded, WideIntegerProbe::jsonFields());

    QCOMPARE(decoded.signedValue, value);
    QCOMPARE(decoded.longLongValue, static_cast<long long>(value));
    QCOMPARE(decoded.smallValue, 37);
  }
}

void JsonStoreTest::readsUnreadableFilesAsEmptyObject() {
  for (const QByteArray &contents :
       {QByteArray(), QByteArrayLiteral("{ not json")}) {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("state.json"));

    if (!contents.isNull()) {
      QFile file(path);
      QVERIFY(file.open(QIODevice::WriteOnly));
      file.write(contents);
    }

    QVERIFY(CommonUi::JsonStore::read(path).isEmpty());
  }
}

void JsonStoreTest::writesAtomicallyAndCreatesParentDirectories() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QString path = directory.filePath("nested/deeper/state.json");

  QVERIFY(CommonUi::JsonStore::write(
      path, QJsonObject{{QStringLiteral("answer"), 42}}));
  QVERIFY(QFileInfo::exists(path));

  const QJsonObject stored = CommonUi::JsonStore::read(path);
  QCOMPARE(stored.value(QStringLiteral("answer")).toInt(), 42);
}

void JsonStoreTest::failedAtomicWritePreservesExistingFile() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QString path = directory.filePath(QStringLiteral("state.json"));
  QVERIFY(CommonUi::JsonStore::write(path, QJsonObject{{QStringLiteral("answer"), 42}}));
  const QByteArray originalContents = fileBytes(path);
  QVERIFY(!originalContents.isEmpty());

  const QFile::Permissions originalDirectoryPermissions = QFile::permissions(directory.path());
  const QFile::Permissions originalFilePermissions = QFile::permissions(path);
  QVERIFY(QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner));
  if (!QFile::setPermissions(directory.path(), QFileDevice::ReadOwner | QFileDevice::ExeOwner)) {
    QFile::setPermissions(directory.path(), originalDirectoryPermissions);
    QFile::setPermissions(path, originalFilePermissions);
    QSKIP("could not make the temporary directory read-only");
  }

  QFile probe(directory.filePath(QStringLiteral("replacement-probe")));
  const bool replacementIsBlocked = !probe.open(QIODevice::WriteOnly);
  if (probe.isOpen()) {
    probe.close();
    QFile::remove(probe.fileName());
  }

  QString error;
  bool saved = true;
  QByteArray afterFailedWrite;
  if (replacementIsBlocked) {
    saved = CommonUi::JsonStore::write(
        path, QJsonObject{{QStringLiteral("answer"), 99}}, &error);
    afterFailedWrite = fileBytes(path);
  }

  const bool restoredDirectory = QFile::setPermissions(directory.path(), originalDirectoryPermissions);
  const bool restoredFile = QFile::setPermissions(path, originalFilePermissions);
  QVERIFY(restoredDirectory);
  QVERIFY(restoredFile);
  if (!replacementIsBlocked) {
    QSKIP("filesystem permissions do not block sibling-file creation for this process");
  }

  QVERIFY2(!saved, qPrintable(error));
  QCOMPARE(afterFailedWrite, originalContents);
}

void JsonStoreTest::reportsReadErrors() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());

  QString error;
  QVERIFY(CommonUi::JsonStore::readObject(directory.filePath("missing.json"), &error)
              .isEmpty());
  QVERIFY(!error.isEmpty());

  const QString invalid = directory.filePath("invalid.json");
  {
    QFile file(invalid);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("{ not json");
  }
  error.clear();
  QVERIFY(CommonUi::JsonStore::readObject(invalid, &error).isEmpty());
  QVERIFY(error.contains(QStringLiteral("Invalid JSON")));

  const QString array = directory.filePath("array.json");
  QVERIFY(CommonUi::JsonStore::writeArray(array, QJsonArray{1}));
  error.clear();
  QVERIFY(CommonUi::JsonStore::readObject(array, &error).isEmpty());
  QVERIFY(error.contains(QStringLiteral("object")));

  const QString valid = directory.filePath("valid.json");
  QVERIFY(CommonUi::JsonStore::write(valid, QJsonObject{{QStringLiteral("answer"), 42}}));
  error.clear();
  QCOMPARE(CommonUi::JsonStore::readObject(valid, &error)
               .value(QStringLiteral("answer"))
               .toInt(),
           42);
  QVERIFY(error.isEmpty());
}

void JsonStoreTest::reportsWriteErrors() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QString blocker = directory.filePath("plain.txt");
  {
    QFile file(blocker);
    QVERIFY(file.open(QIODevice::WriteOnly));
  }

  QString error;
  QVERIFY(!CommonUi::JsonStore::write(blocker + QStringLiteral("/child.json"),
                                      QJsonObject{{QStringLiteral("answer"), 42}}, &error));
  QVERIFY(!error.isEmpty());
}

void JsonStoreTest::updatePreservesExistingKeys() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QString path = directory.filePath("state.json");
  QVERIFY(CommonUi::JsonStore::write(
      path, QJsonObject{{QStringLiteral("plugin_key"), true}}));

  QVERIFY(CommonUi::JsonStore::update(path, [](QJsonObject &object) {
    object.insert(QStringLiteral("app_key"), QStringLiteral("value"));
  }));

  const QJsonObject stored = CommonUi::JsonStore::read(path);
  QCOMPARE(stored.value(QStringLiteral("plugin_key")).toBool(), true);
  QCOMPARE(stored.value(QStringLiteral("app_key")).toString(),
           QStringLiteral("value"));
}

void JsonStoreTest::updatesAreSerializedAcrossProcesses() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QString path = directory.filePath(QStringLiteral("shared-state.json"));
  QVERIFY(CommonUi::JsonStore::write(path, QJsonObject{{QStringLiteral("count"), 0}}));

  const QString executable = QCoreApplication::applicationFilePath();
  QProcess first;
  QProcess second;
  const QStringList workerArguments = {QStringLiteral("--json-store-worker"), path,
                                       QStringLiteral("100")};
  first.start(executable, workerArguments);
  second.start(executable, workerArguments);
  QVERIFY(first.waitForStarted());
  QVERIFY(second.waitForStarted());
  QVERIFY(first.waitForFinished(15000));
  QVERIFY(second.waitForFinished(15000));
  QVERIFY2(first.exitStatus() == QProcess::NormalExit && first.exitCode() == 0,
           qPrintable(QString::fromLocal8Bit(first.readAllStandardError())));
  QVERIFY2(second.exitStatus() == QProcess::NormalExit && second.exitCode() == 0,
           qPrintable(QString::fromLocal8Bit(second.readAllStandardError())));

  QCOMPARE(CommonUi::JsonStore::read(path).value(QStringLiteral("count")).toInt(), 200);
}

void JsonStoreTest::conditionalUpdateCanDeclineWithoutRewriting() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QString path = directory.filePath("state.json");
  const QByteArray original =
      "{\n  \"revision\": 9,\n  \"unknown\": 9007199254740993\n}\n";
  QFile file(path);
  QVERIFY(file.open(QIODevice::WriteOnly));
  QCOMPARE(file.write(original), qint64(original.size()));
  file.close();

  bool inspectedRoot = false;
  QVERIFY(!CommonUi::JsonStore::updateIf(path, [&inspectedRoot](QJsonObject &root) {
    inspectedRoot = root.value(QStringLiteral("revision")).toInt() == 9;
    return false;
  }));
  QVERIFY(inspectedRoot);

  QVERIFY(file.open(QIODevice::ReadOnly));
  QCOMPARE(file.readAll(), original);
}

void JsonStoreTest::hostConfigPathIsScopedToThisMachine() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  ScopedXdgDirs xdg(directory.path());

  const QString path =
      CommonUi::JsonStore::hostConfigPath("app", "window_state.json");
  const QString host = CommonUi::JsonStore::hostName();
  QVERIFY(!host.isEmpty());
  QCOMPARE(QFileInfo(path).fileName(),
           QStringLiteral("window_state_%1.json").arg(host));
  QCOMPARE(QFileInfo(path).absolutePath(),
           directory.path() + "/config/app");
}

void JsonStoreTest::dataRevisionRejectsCorruptMarkers() {
  using CommonUi::JsonStore;
  constexpr int unreadable = std::numeric_limits<int>::max();

  QCOMPARE(JsonStore::dataRevision(QJsonObject{}), 0);
  QCOMPARE(JsonStore::dataRevision(QJsonObject{{"data_revision", 3}}), 3);
  for (const QJsonValue &broken : {QJsonValue(QStringLiteral("one")), QJsonValue(-1),
                                   QJsonValue(1.5), QJsonValue(QJsonValue::Null)}) {
    QCOMPARE(JsonStore::dataRevision(QJsonObject{{"data_revision", broken}}), unreadable);
  }
}

void JsonStoreTest::saveSharedKeepsUnknownKeysAndStampsRevision() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QString path = directory.filePath(QStringLiteral("shared.json"));
  QVERIFY(CommonUi::JsonStore::write(
      path, QJsonObject{{"known", "old"}, {"future", 7}}));

  QVERIFY(CommonUi::JsonStore::saveShared(path, QJsonObject{{"known", "new"}}, 3));

  const QJsonObject stored = CommonUi::JsonStore::read(path);
  QCOMPARE(stored.value(QStringLiteral("known")).toString(), QStringLiteral("new"));
  QCOMPARE(stored.value(QStringLiteral("future")).toInt(), 7);
  QCOMPARE(stored.value(QStringLiteral("data_revision")).toInt(), 3);

  // Revision 0 opts out of stamping, and leaves an existing stamp untouched.
  QVERIFY(CommonUi::JsonStore::saveShared(path, QJsonObject{{"other", true}}, 0));
  const QJsonObject unguarded = CommonUi::JsonStore::read(path);
  QCOMPARE(unguarded.value(QStringLiteral("data_revision")).toInt(), 3);
  QCOMPARE(unguarded.value(QStringLiteral("other")).toBool(), true);
}

void JsonStoreTest::saveSharedRefusesANewerRevision() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QString path = directory.filePath(QStringLiteral("shared.json"));

  QVERIFY(CommonUi::JsonStore::write(
      path, QJsonObject{{"name", "newer-build"}, {"data_revision", 4}}));
  const QByteArray newer = fileBytes(path);
  QVERIFY(!CommonUi::JsonStore::saveShared(path, QJsonObject{{"name", "this-build"}}, 3));
  QCOMPARE(fileBytes(path), newer);

  QVERIFY(CommonUi::JsonStore::write(path, QJsonObject{{"data_revision", "one"}}));
  const QByteArray corrupt = fileBytes(path);
  QVERIFY(!CommonUi::JsonStore::saveShared(path, QJsonObject{{"name", "this-build"}}, 3));
  QCOMPARE(fileBytes(path), corrupt);

  // An unparsable file is left alone rather than replaced with a fresh document.
  {
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write("{ broken");
  }
  const QByteArray invalid = fileBytes(path);
  QVERIFY(!CommonUi::JsonStore::saveShared(path, QJsonObject{{"name", "this-build"}}, 3));
  QCOMPARE(fileBytes(path), invalid);
}

void JsonStoreTest::mergeListEditKeepsConcurrentAdditions() {
  const QStringList current = {QStringLiteral("removed"), QStringLiteral("kept"),
                               QStringLiteral("added-by-other")};
  const QStringList before = {QStringLiteral("removed"), QStringLiteral("kept")};
  const QStringList after = {QStringLiteral("kept"), QStringLiteral("new")};
  QCOMPARE(CommonUi::JsonStore::mergeListEdit(current, before, after),
           (QStringList{QStringLiteral("kept"), QStringLiteral("added-by-other"),
                        QStringLiteral("new")}));

  // A stale editor that kept an entry must not resurrect it after another
  // writer removed it; only values newly added by the stale edit are applied.
  QCOMPARE(CommonUi::JsonStore::mergeListEdit(
               {QStringLiteral("added-by-other")}, before,
               {QStringLiteral("removed"), QStringLiteral("kept"), QStringLiteral("new")}),
           (QStringList{QStringLiteral("added-by-other"), QStringLiteral("new")}));
}

void JsonStoreTest::appConfigSavesThroughSaveShared() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QString path = directory.filePath(QStringLiteral("config.json"));
  QVERIFY(CommonUi::JsonStore::write(
      path, QJsonObject{{"name", "stored"}, {"future", true}}));

  RevisionedConfig config;
  config.name = QStringLiteral("edited");
  QVERIFY(config.saveTo(path));

  const QJsonObject stored = CommonUi::JsonStore::read(path);
  QCOMPARE(stored.value(QStringLiteral("name")).toString(), QStringLiteral("edited"));
  QCOMPARE(stored.value(QStringLiteral("future")).toBool(), true);
  QCOMPARE(stored.value(QStringLiteral("data_revision")).toInt(), 2);

  QVERIFY(CommonUi::JsonStore::write(
      path, QJsonObject{{"name", "newer"}, {"data_revision", 9}}));
  const QByteArray newer = fileBytes(path);
  QVERIFY(!config.saveTo(path));
  QCOMPARE(fileBytes(path), newer);

  // Reading a newer document still yields the keys this build understands.
  QCOMPARE(RevisionedConfig::loadFrom(path).name, QStringLiteral("newer"));
}

/// A dialog opened before another writer edited a different field must not roll
/// that edit back when it saves its own change.
void JsonStoreTest::appConfigPatchesOnlyChangedFields() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QString path = directory.filePath(QStringLiteral("config.json"));
  QVERIFY(CommonUi::JsonStore::write(
      path, QJsonObject{{"name", "before"}, {"other", "keep"}}));

  TwoFieldConfig editor = TwoFieldConfig::loadFrom(path);
  QCOMPARE(editor.other, QStringLiteral("keep"));

  // Another process changes a field this editor is not touching.
  QVERIFY(CommonUi::JsonStore::saveShared(path, QJsonObject{{"other", "external"}}, 1));

  editor.name = QStringLiteral("after");
  QVERIFY(editor.saveTo(path));

  const QJsonObject stored = CommonUi::JsonStore::read(path);
  QCOMPARE(stored.value(QStringLiteral("name")).toString(), QStringLiteral("after"));
  QCOMPARE(stored.value(QStringLiteral("other")).toString(), QStringLiteral("external"));
}

void JsonStoreTest::appConfigReportsUnwritableTarget() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QString blocker = directory.filePath(QStringLiteral("blocker"));
  {
    QFile file(blocker);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QVERIFY(file.write("not a directory") > 0);
  }

  TwoFieldConfig config;
  config.name = QStringLiteral("value");
  QVERIFY(!config.saveTo(blocker + QStringLiteral("/config.json")));
}

int main(int argc, char *argv[]) {
  QApplication application(argc, argv);
  if (argc == 4 && QString::fromLocal8Bit(argv[1]) == QStringLiteral("--json-store-worker")) {
    bool iterationsOk = false;
    const int iterations = QString::fromLocal8Bit(argv[3]).toInt(&iterationsOk);
    if (!iterationsOk || iterations < 0) {
      return 2;
    }
    const QString path = QString::fromLocal8Bit(argv[2]);
    for (int i = 0; i < iterations; ++i) {
      if (!CommonUi::JsonStore::update(path, [](QJsonObject &root) {
            root.insert(QStringLiteral("count"),
                        root.value(QStringLiteral("count")).toInt() + 1);
          })) {
        return 3;
      }
    }
    return 0;
  }
  int status = 0;
  JsonStoreTest jsonStore;
  status |= QTest::qExec(&jsonStore, argc, argv);
  return status;
}

#include "common_qt_store_test.moc"
