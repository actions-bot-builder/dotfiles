#include "layoutdef.h"
#include "models.h"
#include "parser.h"

#include <common-qt/theme.h>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

class KanataViewerTest : public QObject {
  Q_OBJECT

private slots:
  void parsesSExpressionsWithComments();
  void classifiesActionsAccurately();
  void buildsV8MaxLayoutGeometry();
  void resolvesAliasesAndSubstitutesVars();
  void reportsUnreadableConfig();
  void reportsConfigWithoutLayers();
};

void KanataViewerTest::parsesSExpressionsWithComments() {
  const QString sample = R"(
        ;; Header comment
        (defvar
          tap-time 50
          hold-time 300
        )

        (defsrc
          esc  ;; [0] Escape key
          1 2 3
          ;    ;; [4] Semicolon key (single semicolon is a valid token)
        )

        #| Multi-line comment block
           (ignored sexpr inside comment)
        |#
        (deflayer base
          caps 1 2 3 @grv
        )
    )";

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString kbdPath = tempDir.filePath("kanata.kbd");

  QFile file(kbdPath);
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
  file.write(sample.toUtf8());
  file.close();

  KanataParser parser(kbdPath);
  const KanataConfig cfg = parser.parse();

  QVERIFY2(parser.error().isEmpty(), qPrintable(parser.error()));
  QCOMPARE(cfg.vars.value("tap-time"), QStringLiteral("50"));
  QCOMPARE(cfg.vars.value("hold-time"), QStringLiteral("300"));
  QCOMPARE(cfg.defsrc.size(), 5);
  QCOMPARE(cfg.defsrc[0], QStringLiteral("esc"));
  QCOMPARE(cfg.defsrc[4], QStringLiteral(";"));
  QCOMPARE(cfg.defsrcComments.value(0), QStringLiteral("[0] Escape key"));
  QCOMPARE(cfg.defsrcComments.value(4),
           QStringLiteral("[4] Semicolon key (single semicolon is a valid token)"));

  QVERIFY(cfg.layers.contains("base"));
  const Layer base = cfg.layers.value("base");
  QCOMPARE(base.keys.size(), 5);
  QCOMPARE(base.keys[0].actionRaw, QStringLiteral("caps"));
  QCOMPARE(base.keys[4].actionRaw, QStringLiteral("@grv"));
}

void KanataViewerTest::classifiesActionsAccurately() {
  QCOMPARE(classifyAction("_", "_"), KeyCategory::Trans);
  QCOMPARE(classifyAction("XX", "XX"), KeyCategory::Noop);
  QCOMPARE(classifyAction("lctl", "lctl"), KeyCategory::Modifier);
  QCOMPARE(classifyAction("@nav", "(layer-while-held nav)"), KeyCategory::LayerNav);
  QCOMPARE(classifyAction("@th", "(tap-hold 50 300 f (layer-while-held arrows))"),
           KeyCategory::TapHold);
  QCOMPARE(classifyAction("@vol", "(cmd sh -c \"brightness.sh up\")"), KeyCategory::Cmd);
  QCOMPARE(classifyAction("volu", "volu"), KeyCategory::MediaHw);
  QCOMPARE(classifyAction("@mic", "(cmd sh -c \"mic-toggle.sh\")"), KeyCategory::Cmd);
}

void KanataViewerTest::buildsV8MaxLayoutGeometry() {
  const auto layout = buildV8MaxLayoutMap();
  QVERIFY(layout.contains(0));  // Esc
  QVERIFY(layout.contains(14)); // Backspace (w = 2.0)
  QVERIFY(layout.contains(28)); // Caps (w = 1.75)
  QVERIFY(layout.contains(41)); // Enter (w = 2.25)
  QVERIFY(layout.contains(57)); // Space (w = 2.5)
  QVERIFY(layout.contains(86)); // Programmable M1
  QVERIFY(layout.contains(62)); // Extras 1

  QCOMPARE(layout.value(14).width, 2.0);
  QCOMPARE(layout.value(28).width, 1.75);
  QCOMPARE(layout.value(41).width, 2.25);
  QCOMPARE(layout.value(57).width, 2.5);
  QCOMPARE(layout.value(86).section, QStringLiteral("programmable"));
}

void KanataViewerTest::resolvesAliasesAndSubstitutesVars() {
  const QString sample = R"(
        (defvar
          tt 50
          ht 200
        )
        (defalias
          flayer (tap-hold $tt $ht f (layer-while-held arrows)) ;; Fast arrow layer
        )
        (defsrc f)
        (deflayer base @flayer)
    )";

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString kbdPath = tempDir.filePath("kanata.kbd");

  QFile file(kbdPath);
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
  file.write(sample.toUtf8());
  file.close();

  KanataParser parser(kbdPath);
  const KanataConfig cfg = parser.parse();

  QVERIFY(cfg.aliases.contains("flayer"));
  QVERIFY(cfg.aliases.value("flayer").contains("50"));
  QVERIFY(cfg.aliases.value("flayer").contains("200"));
  QCOMPARE(cfg.aliasComments.value("flayer"), QStringLiteral("Fast arrow layer"));

  const Layer base = cfg.layers.value("base");
  QCOMPARE(base.keys.size(), 1);
  QCOMPARE(base.keys[0].actionRaw, QStringLiteral("@flayer"));
  QVERIFY(base.keys[0].resolvedAction.contains("tap-hold 50 200 f"));
  QCOMPARE(base.keys[0].category, KeyCategory::TapHold);

  const ActionPresentation pres = getActionPresentation(base.keys[0], "base", &cfg);
  QCOMPARE(pres.friendlyLabel, QStringLiteral("F / Arrows"));
  // The badge colour comes from the shared theme, not a local table.
  QCOMPARE(pres.badgeColor, CommonUi::themeColor(CommonUi::ColorRole::Success).name());
}

void KanataViewerTest::reportsUnreadableConfig() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());

  // The viewer keeps the config it already shows when a reload fails, so the
  // parser has to say why instead of returning an empty config silently.
  KanataParser parser(tempDir.filePath("missing.kbd"));
  const KanataConfig cfg = parser.parse();

  QVERIFY(cfg.layers.isEmpty());
  QVERIFY(!parser.error().isEmpty());
  QVERIFY(parser.error().contains("missing.kbd"));
}

void KanataViewerTest::reportsConfigWithoutLayers() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString kbdPath = tempDir.filePath("truncated.kbd");

  QFile file(kbdPath);
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
  file.write("(defsrc\n  esc 1 2\n"); // truncated: no deflayer at all
  file.close();

  KanataParser parser(kbdPath);
  const KanataConfig cfg = parser.parse();

  QVERIFY(cfg.layers.isEmpty());
  QVERIFY(!parser.error().isEmpty());
}

QTEST_GUILESS_MAIN(KanataViewerTest)
#include "kanata_viewer_test.moc"
