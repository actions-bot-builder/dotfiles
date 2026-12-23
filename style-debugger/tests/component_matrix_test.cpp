#include "components/component_catalog.h"
#include "tabs/component_matrix_tab.h"

#include <QDir>
#include <QGroupBox>
#include <QLabel>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <QWidget>
#include <QtTest>

#include <algorithm>

namespace {

/// Qt classes whose subclasses are something the gallery can show. A library
/// class deriving from one of these (directly or through another library
/// class) counts as visual and needs a catalog row or an allowlist entry.
const QSet<QString> &visualBases() {
  static const QSet<QString> bases{
      QStringLiteral("QWidget"),      QStringLiteral("QFrame"),
      QStringLiteral("QDialog"),      QStringLiteral("QLineEdit"),
      QStringLiteral("QPlainTextEdit"), QStringLiteral("QPushButton"),
      QStringLiteral("QLabel"),       QStringLiteral("QSpinBox"),
      QStringLiteral("QDoubleSpinBox"), QStringLiteral("QComboBox"),
      QStringLiteral("QTabWidget"),   QStringLiteral("QTabBar"),
      QStringLiteral("QTableWidget"), QStringLiteral("QTreeWidget"),
      QStringLiteral("QMenu"),        QStringLiteral("QCompleter"),
      QStringLiteral("QSplitter"),    QStringLiteral("QStyledItemDelegate"),
      QStringLiteral("QAbstractItemView"), QStringLiteral("QTextEdit"),
  };
  return bases;
}

/// `class Foo : public Base` as written by the public headers.
QMap<QString, QString> classBases(const QString &directory) {
  QMap<QString, QString> bases;
  const QRegularExpression declaration(
      QStringLiteral(R"(^class\s+(\w+)\s*(?:final\s*)?:\s*public\s+([\w:]+))"),
      QRegularExpression::MultilineOption);

  const QDir headers(directory);
  for (const QString &name : headers.entryList({QStringLiteral("*.h")}, QDir::Files)) {
    QFile file(headers.filePath(name));
    if (!file.open(QIODevice::ReadOnly)) {
      continue;
    }
    const QString text = QString::fromUtf8(file.readAll());
    auto match = declaration.globalMatch(text);
    while (match.hasNext()) {
      const QRegularExpressionMatch hit = match.next();
      bases.insert(hit.captured(1), hit.captured(2).section(QLatin1String("::"), -1));
    }
  }
  return bases;
}

/// Every library class that renders something, resolved through inheritance.
QSet<QString> visualClasses(const QMap<QString, QString> &bases) {
  QSet<QString> visual;
  for (auto it = bases.cbegin(); it != bases.cend(); ++it) {
    if (visualBases().contains(it.value())) {
      visual.insert(it.key());
    }
  }

  bool changed = true;
  while (changed) {
    changed = false;
    for (auto it = bases.cbegin(); it != bases.cend(); ++it) {
      if (!visual.contains(it.key()) && visual.contains(it.value())) {
        visual.insert(it.key());
        changed = true;
      }
    }
  }
  return visual;
}

} // namespace

/// The gallery must build one instance of every row it advertises, and the rows
/// must stay unique: a duplicated id silently overwrites snapshots and test
/// lookups.
class ComponentMatrixTest : public QObject {
  Q_OBJECT

private slots:
  void buildsEveryEntry();
  void matrixTabShowsEveryRow();
  void coversEveryVisualClass();
  void allowlistEntriesPointAtRealClasses();
};

void ComponentMatrixTest::buildsEveryEntry() {
  const QVector<StyleDebugger::ComponentGroup> groups = StyleDebugger::componentCatalog();
  QVERIFY2(groups.size() >= 8, "the catalog lost whole groups");

  QWidget host;
  QSet<QString> ids;
  int entryCount = 0;
  int classCount = 0;
  QSet<QString> classes;

  for (const StyleDebugger::ComponentGroup &group : groups) {
    QVERIFY2(!group.title.isEmpty(), "a catalog group has no title");
    QVERIFY2(!group.entries.isEmpty(),
             qPrintable(QStringLiteral("group '%1' has no entries").arg(group.title)));

    for (const StyleDebugger::ComponentSpec &entry : group.entries) {
      ++entryCount;
      QVERIFY2(!entry.id.isEmpty(), "a catalog row has no id");
      QVERIFY2(!ids.contains(entry.id),
               qPrintable(QStringLiteral("duplicate catalog id '%1'").arg(entry.id)));
      ids.insert(entry.id);

      QVERIFY2(!entry.label.isEmpty(), qPrintable(entry.id));
      QVERIFY2(!entry.notes.isEmpty(),
               qPrintable(QStringLiteral("row '%1' does not say what it shows").arg(entry.id)));
      QVERIFY2(!entry.componentClass.isEmpty(), qPrintable(entry.id));
      QVERIFY2(entry.build != nullptr, qPrintable(entry.id));

      QWidget *widget = entry.build(&host);
      QVERIFY2(widget != nullptr,
               qPrintable(QStringLiteral("row '%1' built nothing").arg(entry.id)));
      // The gallery hands over its container and relies on the row taking it.
      // Popovers and dialogs are top-level windows by design; everything else
      // has to be owned by the container.
      const bool embedded = widget == &host || host.isAncestorOf(widget);
      QVERIFY2(embedded || widget->isWindow(),
               qPrintable(QStringLiteral("row '%1' built a widget outside the gallery")
                              .arg(entry.id)));

      if (!classes.contains(entry.componentClass)) {
        classes.insert(entry.componentClass);
        ++classCount;
      }
    }
  }

  // A floor rather than an exact number: adding rows must never need this test
  // edited, but a table that loses half its entries should fail.
  QVERIFY2(entryCount >= 60, qPrintable(QStringLiteral("only %1 catalog rows").arg(entryCount)));
  QVERIFY2(classCount >= 40,
           qPrintable(QStringLiteral("only %1 distinct components").arg(classCount)));
}

void ComponentMatrixTest::matrixTabShowsEveryRow() {
  ComponentMatrixTab tab;
  tab.resize(1280, 800);
  tab.show();
  QVERIFY(QTest::qWaitForWindowExposed(&tab));

  const QVector<StyleDebugger::ComponentGroup> groups = StyleDebugger::componentCatalog();
  const auto boxes = tab.findChildren<QGroupBox *>();
  QCOMPARE(boxes.size(), groups.size());

  QSet<QString> titles;
  int entryCount = 0;
  for (const QGroupBox *box : boxes) {
    titles.insert(box->title());
  }

  for (const StyleDebugger::ComponentGroup &group : groups) {
    QVERIFY2(titles.contains(group.title),
             qPrintable(QStringLiteral("group '%1' is not in the tab").arg(group.title)));
    for (const StyleDebugger::ComponentSpec &entry : group.entries) {
      ++entryCount;
      QVERIFY2(tab.findChild<QWidget *>(entry.id) != nullptr,
               qPrintable(QStringLiteral("row '%1' is not in the tab").arg(entry.id)));
    }
  }

  const QString expectedCount = QStringLiteral("%1 configurations").arg(entryCount);
  const auto labels = tab.findChildren<QLabel *>();
  QVERIFY(std::any_of(labels.cbegin(), labels.cend(), [&expectedCount](const QLabel *label) {
    return label->text().contains(expectedCount);
  }));
}

void ComponentMatrixTest::coversEveryVisualClass() {
#ifdef STYLE_DEBUGGER_COMMONQT_HEADER_DIR
  const QMap<QString, QString> bases =
      classBases(QString::fromUtf8(STYLE_DEBUGGER_COMMONQT_HEADER_DIR));
  QVERIFY2(!bases.isEmpty(), "could not read a single class declaration from the headers");
  const QSet<QString> visual = visualClasses(bases);

  QSet<QString> covered;
  for (const StyleDebugger::ComponentGroup &group : StyleDebugger::componentCatalog()) {
    for (const StyleDebugger::ComponentSpec &entry : group.entries) {
      covered.insert(entry.componentClass);
    }
  }
  QSet<QString> allowlisted;
  for (const auto &entry : StyleDebugger::catalogAllowlist()) {
    allowlisted.insert(entry.first);
  }

  QStringList missing;
  for (const QString &name : visual) {
    if (!covered.contains(name) && !allowlisted.contains(name)) {
      missing.append(name);
    }
  }
  missing.sort();
  QVERIFY2(missing.isEmpty(),
           qPrintable(QStringLiteral("visual classes with no catalog row or allowlist entry: %1")
                          .arg(missing.join(QStringLiteral(", ")))));

  // A catalog row naming a class the library does not have is a typo, not
  // coverage.
  QStringList unknown;
  for (const QString &name : covered) {
    if (!bases.contains(name)) {
      unknown.append(name);
    }
  }
  unknown.sort();
  QVERIFY2(unknown.isEmpty(),
           qPrintable(QStringLiteral("catalog rows for unknown classes: %1")
                          .arg(unknown.join(QStringLiteral(", ")))));
#else
  QSKIP("Build against the in-tree headers to check catalog completeness");
#endif
}

void ComponentMatrixTest::allowlistEntriesPointAtRealClasses() {
#ifdef STYLE_DEBUGGER_COMMONQT_HEADER_DIR
  const QMap<QString, QString> bases =
      classBases(QString::fromUtf8(STYLE_DEBUGGER_COMMONQT_HEADER_DIR));

  QStringList stale;
  for (const auto &entry : StyleDebugger::catalogAllowlist()) {
    if (!bases.contains(entry.first)) {
      stale.append(entry.first);
    }
    QVERIFY2(entry.second.size() > 20,
             qPrintable(QStringLiteral("allowlist entry '%1' has no real reason").arg(entry.first)));
  }
  QVERIFY2(stale.isEmpty(), qPrintable(QStringLiteral("allowlist names missing classes: %1")
                                           .arg(stale.join(QStringLiteral(", ")))));
#else
  QSKIP("Build against the in-tree headers to check the allowlist");
#endif
}

QTEST_MAIN(ComponentMatrixTest)
#include "component_matrix_test.moc"
