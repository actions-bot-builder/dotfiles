#include <common-qt/color_picker.h>
#include <common-qt/file_lock.h>

#include "test_environment.h"

#include <QApplication>
#include <QColorDialog>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

#include <atomic>
#include <thread>

namespace {

/// Points XDG_CACHE_HOME at a throwaway directory for the test body.
class ScopedCacheDir {
public:
  explicit ScopedCacheDir(const QString &path) {
    m_hadPrevious = qEnvironmentVariableIsSet("XDG_CACHE_HOME");
    m_previous = qgetenv("XDG_CACHE_HOME");
    qputenv("XDG_CACHE_HOME", path.toUtf8());
  }

  ~ScopedCacheDir() {
    if (m_hadPrevious) {
      qputenv("XDG_CACHE_HOME", m_previous);
    } else {
      qunsetenv("XDG_CACHE_HOME");
    }
  }

private:
  QByteArray m_previous;
  bool m_hadPrevious = false;
};

QTemporaryDir makeCacheDir() {
  return QTemporaryDir(CommonQtTest::Temp::templatePath(QStringLiteral("color-picker-cache")));
}

QWidget *activeModalWidget() {
  if (QWidget *modal = QApplication::activeModalWidget()) {
    return modal;
  }
  for (QWidget *widget : QApplication::topLevelWidgets()) {
    if (widget->isVisible() && widget->isModal()) {
      return widget;
    }
  }
  return nullptr;
}

void dismissModalWidget(QWidget *modal) {
  if (auto *dialog = qobject_cast<QDialog *>(modal)) {
    dialog->reject();
  } else if (modal) {
    modal->close();
  }
}

class ColorDialogDriver {
public:
  enum class Action { Accept, Reject };

  ColorDialogDriver(Action action, QColor selection = {}, bool expectAlpha = false,
                    QColor expectedSeed = {}, bool expectSeed = false)
      : m_action(action), m_selection(selection), m_expectAlpha(expectAlpha),
        m_expectedSeed(expectedSeed), m_expectSeed(expectSeed) {
    m_timer.setInterval(20);
    QObject::connect(&m_timer, &QTimer::timeout, &m_timer, [this]() { pollModal(); });
    m_timer.start();
  }

  bool dialogSeen() const { return m_dialogSeen; }
  bool actionPerformed() const { return m_actionPerformed; }
  bool showedAlphaChannel() const { return m_showedAlphaChannel; }
  bool showedExpectedSeed() const { return m_showedExpectedSeed; }
  QString failureMessage() const { return m_failureMessage; }

private:
  void pollModal() {
    QWidget *modal = activeModalWidget();
    if (modal) {
      auto *dialog = qobject_cast<QColorDialog *>(modal);
      if (!dialog) {
        m_failureMessage = QStringLiteral("Expected a QColorDialog modal");
        m_timer.stop();
        dismissModalWidget(modal);
        return;
      }

      m_dialogSeen = true;
      if (m_expectAlpha) {
        m_showedAlphaChannel = dialog->testOption(QColorDialog::ShowAlphaChannel);
        if (!m_showedAlphaChannel) {
          m_failureMessage = QStringLiteral("Color dialog did not show its alpha channel");
        }
      }
      if (m_expectSeed) {
        m_showedExpectedSeed = QColorDialog::customColor(0) == m_expectedSeed;
        if (!m_showedExpectedSeed) {
          m_failureMessage = QStringLiteral("Color dialog did not load the expected custom color");
        }
      }

      m_timer.stop();
      if (m_action == Action::Accept) {
        dialog->setCurrentColor(m_selection);
        dialog->accept();
      } else {
        dialog->reject();
      }
      m_actionPerformed = true;
      return;
    }

    if (++m_attempts >= 250) {
      m_failureMessage = QStringLiteral("Color dialog did not appear");
      m_timer.stop();
    }
  }

  Action m_action;
  QColor m_selection;
  bool m_expectAlpha = false;
  QColor m_expectedSeed;
  bool m_expectSeed = false;
  QTimer m_timer;
  int m_attempts = 0;
  bool m_dialogSeen = false;
  bool m_actionPerformed = false;
  bool m_showedAlphaChannel = false;
  bool m_showedExpectedSeed = false;
  QString m_failureMessage;
};

} // namespace

class ColorPickerTest : public QObject {
  Q_OBJECT

private slots:
  void remembersNewestFirstWithoutDuplicates();
  void respectsTheSharedCrossProcessHistoryLock();
  void doesNotOverwriteMalformedSharedHistory();
  void keepsTransparencyInTheCache();
  void capsTheCustomColorList();
  void pickSeedsCustomColorsAndRemembersSelection();
  void pickReturnsInvalidWhenCancelled();
};

void ColorPickerTest::remembersNewestFirstWithoutDuplicates() {
  QTemporaryDir cache = makeCacheDir();
  QVERIFY(cache.isValid());
  ScopedCacheDir scoped(cache.path());

  CommonUi::ColorPicker::rememberCustomColor(QColor(QStringLiteral("#112233")));
  CommonUi::ColorPicker::rememberCustomColor(QColor(QStringLiteral("#445566")));
  CommonUi::ColorPicker::rememberCustomColor(QColor(QStringLiteral("#112233")));

  const QList<QColor> colors = CommonUi::ColorPicker::customColors();
  QCOMPARE(colors.size(), 2);
  QCOMPARE(colors.at(0).name(), QStringLiteral("#112233"));
  QCOMPARE(colors.at(1).name(), QStringLiteral("#445566"));
  QCOMPARE(CommonUi::ColorPicker::storePath(),
           cache.filePath(QStringLiteral("common-qt/custom-colors.json")));
}

void ColorPickerTest::keepsTransparencyInTheCache() {
  QTemporaryDir cache = makeCacheDir();
  QVERIFY(cache.isValid());
  ScopedCacheDir scoped(cache.path());

  CommonUi::ColorPicker::rememberCustomColor(QColor(0x11, 0x22, 0x33, 0x80));

  const QList<QColor> colors = CommonUi::ColorPicker::customColors();
  QCOMPARE(colors.size(), 1);
  QCOMPARE(colors.first().alpha(), 0x80);
  QCOMPARE(colors.first(), QColor(0x11, 0x22, 0x33, 0x80));
}

void ColorPickerTest::respectsTheSharedCrossProcessHistoryLock() {
  QTemporaryDir cache = makeCacheDir();
  QVERIFY(cache.isValid());
  ScopedCacheDir scoped(cache.path());

  const QString path = CommonUi::ColorPicker::storePath();
  QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));
  CommonUi::FileLock lock(path + QStringLiteral(".lock"), false);
  QVERIFY(lock.held());

  std::atomic_bool finished = false;
  std::thread writer([&finished] {
    CommonUi::ColorPicker::rememberCustomColor(QColor(QStringLiteral("#112233")));
    finished.store(true);
  });
  QTest::qWait(50);
  const bool waitedForLock = !finished.load();
  const bool didNotWriteWhileLocked = !QFile::exists(path);
  lock.release();
  writer.join();
  QVERIFY(waitedForLock);
  QVERIFY(didNotWriteWhileLocked);
  QVERIFY(finished.load());
  QCOMPARE(CommonUi::ColorPicker::customColors(), QList<QColor>{QColor(QStringLiteral("#112233"))});
}

void ColorPickerTest::doesNotOverwriteMalformedSharedHistory() {
  QTemporaryDir cache = makeCacheDir();
  QVERIFY(cache.isValid());
  ScopedCacheDir scoped(cache.path());

  const QString path = CommonUi::ColorPicker::storePath();
  QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));
  const QList<QByteArray> malformedStores = {
      QByteArrayLiteral("{broken"),
      QByteArrayLiteral("{\"colors\":\"not-an-array\"}")};
  for (const QByteArray &malformed : malformedStores) {
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(file.write(malformed), malformed.size());
    file.close();

    CommonUi::ColorPicker::rememberCustomColor(QColor(QStringLiteral("#112233")));

    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), malformed);
  }
}

void ColorPickerTest::capsTheCustomColorList() {
  QTemporaryDir cache = makeCacheDir();
  QVERIFY(cache.isValid());
  ScopedCacheDir scoped(cache.path());

  for (int i = 0; i < QColorDialog::customCount() + 3; ++i) {
    CommonUi::ColorPicker::rememberCustomColor(QColor(i, i, i));
  }

  const QList<QColor> colors = CommonUi::ColorPicker::customColors();
  QCOMPARE(colors.size(), QColorDialog::customCount());
  QCOMPARE(colors.first(), QColor(QColorDialog::customCount() + 2,
                                  QColorDialog::customCount() + 2,
                                  QColorDialog::customCount() + 2));
}

void ColorPickerTest::pickSeedsCustomColorsAndRemembersSelection() {
  QTemporaryDir cache = makeCacheDir();
  QVERIFY(cache.isValid());
  ScopedCacheDir scoped(cache.path());

  CommonUi::ColorPicker::rememberCustomColor(QColor(QStringLiteral("#0a0b0c")));

  const QColor selection(0x11, 0x22, 0x33, 0x44);
  ColorDialogDriver driver(ColorDialogDriver::Action::Accept, selection, true,
                           QColor(QStringLiteral("#0a0b0c")), true);

  const QColor chosen = CommonUi::ColorPicker::pick(
      QColor(QStringLiteral("#ffffff")), nullptr,
      {.title = QStringLiteral("Pick a colour"), .showAlpha = true});

  QVERIFY2(driver.actionPerformed(), qPrintable(driver.failureMessage()));
  QVERIFY(driver.dialogSeen());
  QVERIFY2(driver.showedAlphaChannel(), qPrintable(driver.failureMessage()));
  QVERIFY2(driver.showedExpectedSeed(), qPrintable(driver.failureMessage()));
  QCOMPARE(chosen.rgba(), selection.rgba());
  const QList<QColor> colors = CommonUi::ColorPicker::customColors();
  QVERIFY(!colors.isEmpty());
  QCOMPARE(colors.first().rgba(), selection.rgba());
}

void ColorPickerTest::pickReturnsInvalidWhenCancelled() {
  QTemporaryDir cache = makeCacheDir();
  QVERIFY(cache.isValid());
  ScopedCacheDir scoped(cache.path());

  ColorDialogDriver driver(ColorDialogDriver::Action::Reject);

  const QColor chosen =
      CommonUi::ColorPicker::pick(QColor(QStringLiteral("#ffffff")), nullptr, {});
  QVERIFY2(driver.actionPerformed(), qPrintable(driver.failureMessage()));
  QVERIFY(driver.dialogSeen());
  QVERIFY(!chosen.isValid());
  QVERIFY(CommonUi::ColorPicker::customColors().isEmpty());
}

QTEST_MAIN(ColorPickerTest)
#include "color_picker_test.moc"
