#include "config.h"
#include "configdialog.h"
#include "monitormanager.h"
#include "timerdialog.h"

#include <common-qt/json_store.h>
#include <common-qt/prelude.h>
#include <common-qt/proxy_style.h>
#include <common-qt/theme.h>

#include <QJsonDocument>
#include <QPushButton>
#include <QLineEdit>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QWheelEvent>
#include <QtTest>

class PieMenuConfigTest : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void configDialogBuildsWithTheSharedStyle();
  void expandVarsSubstitutesBracedAndBareNames();
  void expandVarsFallsBackToTheEnvironment();
  void expandVarsExpandsHome();
  void menuConfigSurvivesJsonRoundTrip();
  void saveConfigKeepsKeysFromNewerBuilds();
  void saveConfigRefusesANewerDataRevision();
  void complexCommandsAndEscapingSurviveJsonRoundTrip();
  void commandVariableHighlightingAndDetection();
  void yekCommandsGetAPeekPreviewVariant();
  void treeMenuHierarchyExtractionRoundTrip();
  void clickingStopTimerClosesDialog();
  void wlDimStateParsingAndAlphaConversion();
  void timerSpinBoxesScrollAndUseThemeFontSize();
};

void PieMenuConfigTest::initTestCase() {
  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
  CommonUi::setUiScaleFactor(1.0);
  QVERIFY(CommonUi::installProxyStyle(qApp));
}

void PieMenuConfigTest::configDialogBuildsWithTheSharedStyle() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QByteArray previousXdg = qgetenv("XDG_CONFIG_HOME");
  qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());

  // Building the dialog is the regression: the shared style applies its
  // text-pane margin while polishing the command editor, the editor emitted
  // textChanged, and the handler read the Variables table that setupUi() had
  // not created yet. The crash came before the dialog could be shown, which is
  // why the pie menu's config button appeared dead.
  ConfigDialog dialog;
  QVERIFY(!dialog.windowTitle().isEmpty());
  QVERIFY(dialog.findChild<QTreeWidget *>());

  previousXdg.isEmpty() ? qunsetenv("XDG_CONFIG_HOME")
                        : qputenv("XDG_CONFIG_HOME", previousXdg);
}

void PieMenuConfigTest::expandVarsSubstitutesBracedAndBareNames() {
  const QHash<QString, QString> vars{{QStringLiteral("editor"), QStringLiteral("kitty")},
                                     {QStringLiteral("file"), QStringLiteral("notes.md")}};

  QCOMPARE(Config::expandVars(QStringLiteral("${editor} ${file}"), vars),
           QStringLiteral("kitty notes.md"));
  QCOMPARE(Config::expandVars(QStringLiteral("$editor $file"), vars),
           QStringLiteral("kitty notes.md"));
  // A substituted value is not re-scanned for further variables.
  QCOMPARE(Config::expandVars(QStringLiteral("${editor}"),
                              {{QStringLiteral("editor"), QStringLiteral("$file")}}),
           QStringLiteral("$file"));
}

void PieMenuConfigTest::expandVarsFallsBackToTheEnvironment() {
  qputenv("PIE_MENU_TEST_VAR", "from-environment");
  QCOMPARE(Config::expandVars(QStringLiteral("${PIE_MENU_TEST_VAR}"), {}),
           QStringLiteral("from-environment"));
  QCOMPARE(Config::expandVars(QStringLiteral("$PIE_MENU_TEST_VAR"), {}),
           QStringLiteral("from-environment"));
  qunsetenv("PIE_MENU_TEST_VAR");
}

void PieMenuConfigTest::expandVarsExpandsHome() {
  const QString home = QDir::homePath();
  QCOMPARE(Config::expandVars(QStringLiteral("~/Music"), {}), home + QStringLiteral("/Music"));
  // Only a leading tilde is a home directory; one inside a command is literal.
  QCOMPARE(Config::expandVars(QStringLiteral("printf ~"), {}), QStringLiteral("printf ~"));
}

void PieMenuConfigTest::menuConfigSurvivesJsonRoundTrip() {
  MenuItem submenuItem;
  submenuItem.label = QStringLiteral("Screenshot");
  submenuItem.command = QStringLiteral("grim ${file}");

  MenuItem parent;
  parent.label = QStringLiteral("Tools");
  parent.icon = QStringLiteral("tools");
  parent.color = QStringLiteral("#ff8800");
  parent.submenu = QList<MenuItem>{submenuItem};

  MenuItem plain;
  plain.label = QStringLiteral("Terminal");
  plain.command = QStringLiteral("${editor}");

  Config config;
  config.variables.insert(QStringLiteral("file"), QStringLiteral("/tmp/shot.png"));
  config.menu = QList<MenuItem>{parent, plain};

  const QJsonObject json = CommonUi::JsonMapping::toObject(config, Config::jsonFields());
  const Config restored = CommonUi::JsonMapping::fromObject<Config>(json, Config::jsonFields());

  QCOMPARE(restored.variables, config.variables);
  QCOMPARE(restored.menu.size(), 2);
  QCOMPARE(restored.menu.at(0).label, QStringLiteral("Tools"));
  QCOMPARE(restored.menu.at(0).color, QStringLiteral("#ff8800"));
  QVERIFY(restored.menu.at(0).submenu.has_value());
  QCOMPARE(restored.menu.at(0).submenu->size(), 1);
  QCOMPARE(restored.menu.at(0).submenu->at(0).command, QStringLiteral("grim ${file}"));
  QCOMPARE(restored.menu.at(1).command, QStringLiteral("${editor}"));
  QVERIFY(!restored.menu.at(1).submenu.has_value());
}

void PieMenuConfigTest::saveConfigKeepsKeysFromNewerBuilds() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QByteArray previousXdg = qgetenv("XDG_CONFIG_HOME");
  qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());

  Config config;
  config.variables.insert(QStringLiteral("editor"), QStringLiteral("kitty"));
  QVERIFY(Config::saveConfig(config));

  // A newer build added this key; .config/pie_menu is synced between machines.
  QFile file(Config::getConfigPath());
  QVERIFY(file.open(QIODevice::ReadOnly));
  QJsonObject saved = QJsonDocument::fromJson(file.readAll()).object();
  file.close();
  saved.insert(QStringLiteral("a_setting_from_a_newer_build"), 7);
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
  file.write(QJsonDocument(saved).toJson());
  file.close();

  config.variables.insert(QStringLiteral("editor"), QStringLiteral("nvim"));
  QVERIFY(Config::saveConfig(config));

  QVERIFY(file.open(QIODevice::ReadOnly));
  saved = QJsonDocument::fromJson(file.readAll()).object();
  file.close();
  QCOMPARE(saved.value(QStringLiteral("variables"))
               .toObject()
               .value(QStringLiteral("editor"))
               .toString(),
           QStringLiteral("nvim"));
  QCOMPARE(saved.value(QStringLiteral("a_setting_from_a_newer_build")).toInt(), 7);
  QCOMPARE(saved.value(QStringLiteral("data_revision")).toInt(), 1);

  if (previousXdg.isEmpty()) {
    qunsetenv("XDG_CONFIG_HOME");
  } else {
    qputenv("XDG_CONFIG_HOME", previousXdg);
  }
}

void PieMenuConfigTest::saveConfigRefusesANewerDataRevision() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QByteArray previousXdg = qgetenv("XDG_CONFIG_HOME");
  qputenv("XDG_CONFIG_HOME", dir.path().toUtf8());
  const auto restoreXdg = qScopeGuard([previousXdg] {
    previousXdg.isEmpty() ? qunsetenv("XDG_CONFIG_HOME")
                          : qputenv("XDG_CONFIG_HOME", previousXdg);
  });

  Config config;
  config.variables.insert(QStringLiteral("editor"), QStringLiteral("kitty"));
  QVERIFY(Config::saveConfig(config));

  const QString path = Config::getConfigPath();
  QJsonObject saved = CommonUi::JsonStore::read(path);
  saved.insert(QStringLiteral("data_revision"), 2);
  QVERIFY(CommonUi::JsonStore::write(path, saved));

  QFile file(path);
  QVERIFY(file.open(QIODevice::ReadOnly));
  const QByteArray owned = file.readAll();
  file.close();

  config.variables.insert(QStringLiteral("editor"), QStringLiteral("nvim"));
  QVERIFY(!Config::saveConfig(config));
  QVERIFY(file.open(QIODevice::ReadOnly));
  QCOMPARE(file.readAll(), owned);
  file.close();
}

void PieMenuConfigTest::complexCommandsAndEscapingSurviveJsonRoundTrip() {
  const QString complexCommand = QStringLiteral(
      "bash -c 'yek ~/.config/midi_soundboard.json $DOTFILES_DIR/{kanata,mouse,soundboard} "
      "~/.config/input-remapper-2/presets/ckb1_\\ CORSAIR\\ K60\\ RGB\\ PRO\\ Low\\ Profile\\ "
      "Mechanical\\ Gaming\\ Keyboard\\ vM/ | wl-copy'");

  MenuItem sub1;
  sub1.label = QStringLiteral("Soundboard");
  sub1.icon = QStringLiteral("edit-copy");
  sub1.command = complexCommand;

  MenuItem sub2;
  sub2.label = QStringLiteral("Quotes and Backslashes");
  sub2.icon = QStringLiteral("terminal");
  sub2.command = QStringLiteral("echo \"double \\\"quotes\\\" and 'single' and \\\\ backslash and $FOO\"");

  MenuItem parent;
  parent.label = QStringLiteral("Yek");
  parent.icon = QStringLiteral("clipboard");
  parent.color = QStringLiteral("#09F7D0");
  parent.submenu = QList<MenuItem>{sub1, sub2};

  MenuItem plain;
  plain.label = QStringLiteral("Terminal");
  plain.command = QStringLiteral("gtk-launch wezterm.desktop");

  Config config;
  config.variables.insert(QStringLiteral("DOTFILES_DIR"), QStringLiteral("~/src/dotfiles"));
  config.variables.insert(QStringLiteral("DOTFILES_SYNC_DIR"), QStringLiteral("~/src/shared-config"));
  config.menu = QList<MenuItem>{parent, plain};

  const QJsonObject json = CommonUi::JsonMapping::toObject(config, Config::jsonFields());
  const QJsonDocument doc(json);
  const QByteArray serialized = doc.toJson(QJsonDocument::Indented);

  QJsonParseError parseError;
  const QJsonDocument doc2 = QJsonDocument::fromJson(serialized, &parseError);
  QCOMPARE(parseError.error, QJsonParseError::NoError);

  const Config restored = CommonUi::JsonMapping::fromObject<Config>(doc2.object(), Config::jsonFields());

  QCOMPARE(restored.variables.size(), 2);
  QCOMPARE(restored.variables.value(QStringLiteral("DOTFILES_DIR")),
           QStringLiteral("~/src/dotfiles"));

  QCOMPARE(restored.menu.size(), 2);
  QCOMPARE(restored.menu.at(0).label, QStringLiteral("Yek"));
  QCOMPARE(restored.menu.at(0).color, QStringLiteral("#09F7D0"));
  QVERIFY(restored.menu.at(0).submenu.has_value());
  QCOMPARE(restored.menu.at(0).submenu->size(), 2);
  QCOMPARE(restored.menu.at(0).submenu->at(0).command, complexCommand);
  QCOMPARE(restored.menu.at(0).submenu->at(1).command,
           QStringLiteral("echo \"double \\\"quotes\\\" and 'single' and \\\\ backslash and $FOO\""));
  QCOMPARE(restored.menu.at(1).command, QStringLiteral("gtk-launch wezterm.desktop"));
}

void PieMenuConfigTest::commandVariableHighlightingAndDetection() {
  const QSet<QString> knownVars{QStringLiteral("DOTFILES_DIR"), QStringLiteral("DOTFILES_SYNC_DIR")};
  const QString command = QStringLiteral(
      "yek $DOTFILES_DIR/foo ${DOTFILES_SYNC_DIR}/bar $INVALID_VAR ${TYPO_VAR} $PIE_TEST_ENV");

  qputenv("PIE_TEST_ENV", "val");

  QStringList valid;
  QStringList unknown;
  CommandSyntaxHighlighter::findVariables(command, knownVars, valid, unknown);

  QVERIFY(valid.contains(QStringLiteral("DOTFILES_DIR")));
  QVERIFY(valid.contains(QStringLiteral("DOTFILES_SYNC_DIR")));
  QVERIFY(valid.contains(QStringLiteral("PIE_TEST_ENV")));
  QVERIFY(unknown.contains(QStringLiteral("INVALID_VAR")));
  QVERIFY(unknown.contains(QStringLiteral("TYPO_VAR")));

  qunsetenv("PIE_TEST_ENV");
}

void PieMenuConfigTest::yekCommandsGetAPeekPreviewVariant() {
  QVERIFY(isYekCommand(QStringLiteral("yek ~/src --files")));
  QVERIFY(isYekCommand(QStringLiteral("  yek   $DOTFILES_DIR/foo")));
  QVERIFY(isYekCommand(QStringLiteral("yek")));
  QCOMPARE(peekCommand(QStringLiteral("yek ~/src --files")),
           QStringLiteral("yek ~/src --files --peek"));
  const QString expectedIgnorePatterns = QStringLiteral(
      " --ignore-patterns \"tests/**\" \"**/tests/**\" \"test/**\" \"**/test/**\" "
      "\"__tests__/**\" \"**/__tests__/**\" \"*_test.*\" \"**/*_test.*\" \"*.test.*\" "
      "\"**/*.test.*\" \"test_*\" \"**/test_*\"");

  QCOMPARE(noTestsCommand(QStringLiteral("yek ~/src --files")),
           QStringLiteral("yek ~/src --files") + expectedIgnorePatterns);

  // The real menu stores the clipboard copy wrapped in `bash -c '… | wl-copy'`.
  QVERIFY(isYekCommand(QStringLiteral("bash -c 'yek ~/src | wl-copy'")));
  QCOMPARE(peekCommand(QStringLiteral("bash -c 'yek ~/src | wl-copy'")),
           QStringLiteral("bash -c 'yek ~/src --peek | wl-copy'"));
  QCOMPARE(noTestsCommand(QStringLiteral("bash -c 'yek ~/src | wl-copy'")),
           QStringLiteral("bash -c 'yek ~/src") + expectedIgnorePatterns +
               QStringLiteral(" | wl-copy'"));
  QCOMPARE(peekCommand(
               QStringLiteral("bash -c 'yek a b --ignore-patterns \"**/*.cpp\"  | wl-copy'")),
           QStringLiteral(
               "bash -c 'yek a b --ignore-patterns \"**/*.cpp\" --peek | wl-copy'"));
  QCOMPARE(peekCommand(QStringLiteral("sh -c \"yek a b\"")),
           QStringLiteral("sh -c \"yek a b --peek\""));
  // The shipped entries escape spaces in the path arguments; the flag still
  // goes after the last argument and before the clipboard pipe.
  const QString escapedSpaces =
      QStringLiteral("bash -c 'yek ~/.config/input-remapper-2/presets/ckb1_\\ CORSAIR\\ K60\\ "
                     "RGB\\ PRO/ | wl-copy'");
  QVERIFY(isYekCommand(escapedSpaces));
  QCOMPARE(peekCommand(escapedSpaces),
           QStringLiteral("bash -c 'yek ~/.config/input-remapper-2/presets/ckb1_\\ CORSAIR\\ "
                          "K60\\ RGB\\ PRO/ --peek | wl-copy'"));

  // Only the program itself counts: a longer name or yek elsewhere in the
  // command is an ordinary shell command with no preview mode.
  QVERIFY(!isYekCommand(QStringLiteral("yekker ~/src")));
  QVERIFY(!isYekCommand(QStringLiteral("echo yek ~/src")));
  QVERIFY(!isYekCommand(QStringLiteral("bash -c 'echo yek ~/src'")));
  QCOMPARE(peekCommand(QStringLiteral("echo yek")), QStringLiteral("echo yek"));
  QCOMPARE(noTestsCommand(QStringLiteral("echo yek")), QStringLiteral("echo yek"));
}

void PieMenuConfigTest::treeMenuHierarchyExtractionRoundTrip() {
  QTreeWidget tree;
  MenuItem sub;
  sub.label = QStringLiteral("Sub Action");
  sub.command = QStringLiteral("echo sub");
  sub.icon = QStringLiteral("edit-copy");

  MenuItem parent;
  parent.label = QStringLiteral("Submenu");
  parent.color = QStringLiteral("#E27D6A");
  parent.submenu = QList<MenuItem>{sub};

  MenuItem plain;
  plain.label = QStringLiteral("Top Action");
  plain.command = QStringLiteral("pavucontrol");

  const QList<MenuItem> original{parent, plain};
  ConfigDialog::populateTreeFromMenu(&tree, original);

  QCOMPARE(tree.topLevelItemCount(), 2);
  QCOMPARE(tree.topLevelItem(0)->childCount(), 1);

  const QList<MenuItem> extracted = ConfigDialog::extractMenuFromTree(&tree);
  QCOMPARE(extracted.size(), 2);
  QCOMPARE(extracted[0].label, QStringLiteral("Submenu"));
  QCOMPARE(extracted[0].color, QStringLiteral("#E27D6A"));
  QVERIFY(extracted[0].submenu.has_value());
  QCOMPARE(extracted[0].submenu->size(), 1);
  QCOMPARE(extracted[0].submenu->at(0).label, QStringLiteral("Sub Action"));
  QCOMPARE(extracted[0].submenu->at(0).command, QStringLiteral("echo sub"));
  QCOMPARE(extracted[1].label, QStringLiteral("Top Action"));
  QCOMPARE(extracted[1].command, QStringLiteral("pavucontrol"));
}

void PieMenuConfigTest::clickingStopTimerClosesDialog() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());

  const QByteArray previousStatePath = qgetenv("PIE_MENU_TIMER_STATE_PATH");
  const auto restoreStatePath = qScopeGuard([previousStatePath] {
    previousStatePath.isNull()
        ? qunsetenv("PIE_MENU_TIMER_STATE_PATH")
        : qputenv("PIE_MENU_TIMER_STATE_PATH", previousStatePath);
  });
  qputenv("PIE_MENU_TIMER_STATE_PATH", dir.filePath(QStringLiteral("timer_state")).toUtf8());

  TimerDialog dialog;
  dialog.show();
  QCoreApplication::processEvents();

  const QList<QSpinBox *> spins = dialog.findChildren<QSpinBox *>();
  QCOMPARE(spins.size(), 3);
  spins.last()->setValue(5);

  QPushButton *startStopBtn = nullptr;
  for (QPushButton *btn : dialog.findChildren<QPushButton *>()) {
    if (btn->text() == QStringLiteral("Start")) {
      startStopBtn = btn;
      break;
    }
  }
  QVERIFY(startStopBtn != nullptr);
  if (startStopBtn == nullptr)
    return;

  startStopBtn->click();
  QCOMPARE(startStopBtn->text(), QStringLiteral("Stop"));
  QVERIFY(dialog.isVisible());
  QVERIFY(dialog.isMinimized());

  dialog.showNormal();
  QVERIFY(!dialog.isMinimized());

  startStopBtn->click();
  QVERIFY(!dialog.isVisible());
  QVERIFY(!QFile::exists(dir.filePath(QStringLiteral("timer_state"))));
}

void PieMenuConfigTest::wlDimStateParsingAndAlphaConversion() {
  // When wl-dimmer is not running, effective brightness is 100% regardless of saved state.
  const QString state = QStringLiteral(
      "declare -- ALPHA=\"0.25\"\n"
      "declare -- ALPHA_ALT=\"0.45\"\n"
      "declare -- RADIUS=\"6\"\n"
      "declare -- STEP=\"0.05\"\n");
  QCOMPARE(MonitorManager::parseWlDimAlphaFromState(state, false), 100u);

  // When running, remaining brightness is (1 - alpha) * 100.
  QCOMPARE(MonitorManager::parseWlDimAlphaFromState(state, true), 75u);
  QCOMPARE(MonitorManager::parseWlDimAlphaFromState(QStringLiteral("ALPHA_ALT=0.45\nALPHA=0.30"), true), 70u);
  QCOMPARE(MonitorManager::parseWlDimAlphaFromState(QStringLiteral("ALPHA=\"0.90\""), true), 10u);
  // Strictly clamped at 0.90 threshold (10% min brightness).
  QCOMPARE(MonitorManager::parseWlDimAlphaFromState(QStringLiteral("ALPHA=\"0.98\""), true), 10u);
  QCOMPARE(MonitorManager::parseWlDimAlphaFromState(QString(), true), 75u);

  // Converting percentage back to wl-dim args: 100% stops wl-dimmer, <100% passes -a <alpha>.
  QCOMPARE(MonitorManager::wlDimAlphaArg(100), QString());
  QCOMPARE(MonitorManager::wlDimAlphaArg(75), QStringLiteral("0.25"));
  QCOMPARE(MonitorManager::wlDimAlphaArg(10), QStringLiteral("0.90"));
  QCOMPARE(MonitorManager::wlDimAlphaArg(0), QStringLiteral("0.90"));
}

void PieMenuConfigTest::timerSpinBoxesScrollAndUseThemeFontSize() {
  auto sendWheel = [](QWidget *target, int deltaY) {
    QWheelEvent event(QPointF(target->rect().center()),
                      target->mapToGlobal(target->rect().center()), QPoint(0, 0),
                      QPoint(0, deltaY), Qt::NoButton, Qt::NoModifier,
                      Qt::NoScrollPhase, false);
    QApplication::sendEvent(target, &event);
  };

  TimerDialog dialog;
  dialog.show();
  QCoreApplication::processEvents();

  const QList<QSpinBox *> spins = dialog.findChildren<QSpinBox *>();
  QCOMPARE(spins.size(), 3);

  for (QSpinBox *spin : spins) {
    QCOMPARE(spin->font().pixelSize(), CommonUi::themeFontPixelSize());
    QCOMPARE(spin->font().pointSize(), -1);
    QVERIFY(spin->font().bold());
    QCOMPARE(spin->focusPolicy(), Qt::WheelFocus);

    spin->setValue(0);
    sendWheel(spin, 120);
    QCOMPARE(spin->value(), 1);
    sendWheel(spin, 120);
    QCOMPARE(spin->value(), 2);
    sendWheel(spin, -120);
    QCOMPARE(spin->value(), 1);
    sendWheel(spin, -120);
    QCOMPARE(spin->value(), 0);
    sendWheel(spin, -120);
    QCOMPARE(spin->value(), spin->maximum());

    auto *edit = spin->findChild<QLineEdit *>();
    QVERIFY(edit != nullptr);
    spin->setValue(5);
    sendWheel(edit, 120);
    QCOMPARE(spin->value(), 6);
    sendWheel(edit, -120);
    QCOMPARE(spin->value(), 5);
  }

  // Ordinary spinboxes stay guarded by the shared theme.
  QSpinBox ordinary;
  ordinary.setRange(0, 59);
  ordinary.setValue(10);
  ordinary.show();
  QCoreApplication::processEvents();
  sendWheel(&ordinary, 120);
  QCOMPARE(ordinary.value(), 10);
  sendWheel(&ordinary, -120);
  QCOMPARE(ordinary.value(), 10);

  ordinary.hide();
  dialog.hide();
}

QTEST_MAIN(PieMenuConfigTest)

#include "config_test.moc"
