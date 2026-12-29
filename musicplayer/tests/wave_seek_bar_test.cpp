#include "ui/config.h"
#include "ui/mainwindow.h"
using CommonUi::StartMode;

#include <common-qt/waveform_bar.h>

#include <common-qt/theme.h>
#include <common-qt/widgets.h>
#include <QContextMenuEvent>
#include <QFontDatabase>
#include <QFontInfo>
#include <QFontMetrics>
#include <QMenu>
#include <QSet>
#include <QSignalSpy>
#include <QtTest>

class WaveSeekBarTest : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void middleClickReportsTheLoopPointWithoutSeeking();
  void rightClickAsksTheHostForItsTrackMenu();
  void rightClickOnWaveformOpensTheSongMenu();
  void rightClickOnSelectionOpensTheEditMenuOnlyOnce();
  void timestampOverlayFollowsPlayheadAndHover();
  void timestampBackdropIsTranslucentAndRounded();

private:
  QTemporaryDir m_temp;
  QString m_songPath;
};

void WaveSeekBarTest::initTestCase() {
  QVERIFY(m_temp.isValid());
  qputenv("XDG_CONFIG_HOME", QDir(m_temp.path()).filePath("config").toUtf8());
  qputenv("XDG_DATA_HOME", QDir(m_temp.path()).filePath("share").toUtf8());

  const QString musicDir = m_temp.filePath(QStringLiteral("music"));
  const QString playlistDir = m_temp.filePath(QStringLiteral("playlists"));
  QVERIFY(QDir().mkpath(musicDir));
  QVERIFY(QDir().mkpath(playlistDir));

  m_songPath = QDir(musicDir).filePath(QStringLiteral("song.mp3"));
  QFile song(m_songPath);
  QVERIFY(song.open(QIODevice::WriteOnly));
  for (int frame = 0; frame < 4; ++frame) {
    QVERIFY(song.write(QByteArray::fromHex("fffb90c0") + QByteArray(413, '\0')) > 0);
  }
  song.close();

  PlayerConfig cfg;
  cfg.musicFolders = {musicDir};
  cfg.playlistsDirectory = playlistDir;
  cfg.save();
}

void WaveSeekBarTest::middleClickReportsTheLoopPointWithoutSeeking() {
  CommonUi::WaveformBar bar;
  bar.resize(400, 76);
  bar.setDuration(10000);
  bar.show();
  QVERIFY(QTest::qWaitForWindowExposed(&bar));

  QSignalSpy seekSpy(&bar, &CommonUi::WaveformBar::seekRequested);
  QSignalSpy loopSpy(&bar, &CommonUi::WaveformBar::loopPointRequested);
  QSignalSpy menuSpy(&bar, &CommonUi::WaveformBar::trackMenuRequested);

  const QPoint click(100, bar.height() / 2);
  QMouseEvent press(QEvent::MouseButtonPress, click, bar.mapToGlobal(click), Qt::MiddleButton,
                    Qt::MiddleButton, Qt::NoModifier);
  QApplication::sendEvent(&bar, &press);

  // A middle click only feeds the A/B loop transition.
  QCOMPARE(seekSpy.count(), 0);
  QCOMPARE(menuSpy.count(), 0);
  QCOMPARE(loopSpy.count(), 1);
  QCOMPARE(loopSpy.first().first().toLongLong(), 2500);
}

void WaveSeekBarTest::rightClickAsksTheHostForItsTrackMenu() {
  CommonUi::WaveformBar bar;
  bar.resize(400, 76);
  bar.setDuration(10000);
  bar.show();
  QVERIFY(QTest::qWaitForWindowExposed(&bar));

  QSignalSpy seekSpy(&bar, &CommonUi::WaveformBar::seekRequested);
  QSignalSpy loopSpy(&bar, &CommonUi::WaveformBar::loopPointRequested);
  QSignalSpy menuSpy(&bar, &CommonUi::WaveformBar::trackMenuRequested);

  const QPoint click(100, bar.height() / 2);
  QContextMenuEvent contextMenu(QContextMenuEvent::Mouse, click, bar.mapToGlobal(click));
  QApplication::sendEvent(&bar, &contextMenu);

  // A right click is the host's track menu now, not an A/B loop point.
  QCOMPARE(seekSpy.count(), 0);
  QCOMPARE(loopSpy.count(), 0);
  QCOMPARE(menuSpy.count(), 1);
  QCOMPARE(menuSpy.first().first().toPoint(), bar.mapToGlobal(click));
}

void WaveSeekBarTest::rightClickOnWaveformOpensTheSongMenu() {
  MainWindow window;
  QVERIFY(window.audioEngine()->loadFile(m_songPath, StartMode::Paused));
  QCOMPARE(window.audioEngine()->currentFilePath(), m_songPath);

  auto *bar = window.findChild<CommonUi::WaveformBar *>();
  QVERIFY(bar);
  QVERIFY(bar->timestampVisible());
  QVERIFY(!window.findChild<QLabel *>(QStringLiteral("timeLabel")));

  QStringList actions;
  QTimer watcher;
  watcher.setInterval(5);
  connect(&watcher, &QTimer::timeout, &watcher, [&]() {
    auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
    if (!menu) {
      return;
    }
    for (QAction *action : menu->actions()) {
      actions << action->text();
    }
    menu->close();
    watcher.stop();
  });
  // If the popup never registers, close whatever menu the window built so the
  // nested event loop cannot outlive the test.
  QTimer guard;
  guard.setSingleShot(true);
  connect(&guard, &QTimer::timeout, &window, [&window]() {
    const QList<QMenu *> menus = window.findChildren<QMenu *>();
    for (QMenu *menu : menus) {
      menu->close();
    }
  });
  guard.start(5000);

  watcher.start();
  const QPoint pos(bar->width() / 2, bar->height() / 2);
  QContextMenuEvent contextMenu(QContextMenuEvent::Mouse, pos, bar->mapToGlobal(pos));
  QApplication::sendEvent(bar, &contextMenu);
  watcher.stop();

  QVERIFY2(actions.contains(QStringLiteral("Set Modification Date...")),
           qPrintable(actions.join(QStringLiteral(", "))));
  QVERIFY(actions.contains(QStringLiteral("Play")));
}

void WaveSeekBarTest::rightClickOnSelectionOpensTheEditMenuOnlyOnce() {
  CommonUi::WaveformBar bar;
  bar.resize(400, 76);
  bar.setDuration(10000);
  bar.show();
  QVERIFY(QTest::qWaitForWindowExposed(&bar));

  // Select 2.0s..5.0s with a left drag.
  QTest::mousePress(&bar, Qt::LeftButton, Qt::NoModifier, QPoint(100, bar.height() / 2));
  QTest::mouseMove(&bar, QPoint(200, bar.height() / 2), 10);
  QTest::mouseRelease(&bar, Qt::LeftButton, Qt::NoModifier, QPoint(200, bar.height() / 2));
  QCOMPARE(bar.selectionRangeMs().first, qint64(2500));
  QCOMPARE(bar.selectionRangeMs().second, qint64(5000));

  QSignalSpy editSpy(&bar, &CommonUi::WaveformBar::editRequested);
  QSignalSpy menuSpy(&bar, &CommonUi::WaveformBar::trackMenuRequested);

  // Every distinct popup the bar opens is recorded, so a second menu that
  // appears only after the first one returns is caught too.
  QSet<QWidget *> popups;
  QTimer watcher;
  watcher.setInterval(5);
  connect(&watcher, &QTimer::timeout, &watcher, [&popups]() {
    auto *popup = QApplication::activePopupWidget();
    if (!popup) {
      return;
    }
    popups.insert(popup);
    auto *menu = qobject_cast<QMenu *>(popup);
    if (!menu) {
      return;
    }
    for (QAction *action : menu->actions()) {
      if (action->text() == QStringLiteral("Fade In")) {
        QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier,
                          menu->actionGeometry(action).center());
        break;
      }
    }
    menu->close();
  });
  watcher.start();

  const QPoint inside(150, bar.height() / 2);
  QContextMenuEvent contextMenu(QContextMenuEvent::Mouse, inside, bar.mapToGlobal(inside));
  QApplication::sendEvent(&bar, &contextMenu);
  // Leave the watcher running for any popup that follows the edit menu.
  QTest::qWait(150);

  // The platform replays the right-button press once the menu closes; that
  // replay used to open the track menu on top of the edit menu.
  QMouseEvent replay(QEvent::MouseButtonPress, inside, bar.mapToGlobal(inside), Qt::RightButton,
                     Qt::RightButton, Qt::NoModifier);
  QApplication::sendEvent(&bar, &replay);
  QTest::qWait(50);
  watcher.stop();

  QCOMPARE(editSpy.count(), 1);
  QCOMPARE(menuSpy.count(), 0);
  QCOMPARE(popups.size(), 1);
}

void WaveSeekBarTest::timestampOverlayFollowsPlayheadAndHover() {
  CommonUi::WaveformBar bar;
  QVERIFY(!bar.timestampVisible());
  bar.setTimestampVisible(true);
  bar.resize(400, 76);
  bar.setDuration(100000);
  bar.setPosition(25000);
  bar.show();
  QVERIFY(QTest::qWaitForWindowExposed(&bar));

  QCOMPARE(bar.displayedTimestamp(), QStringLiteral("0:25"));

  const QPoint hoverPos(300, bar.height() / 2);
  QMouseEvent move(QEvent::MouseMove, hoverPos, bar.mapToGlobal(hoverPos), Qt::NoButton,
                   Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(&bar, &move);
  QCOMPARE(bar.displayedTimestamp(), QStringLiteral("1:15"));

  QEvent leave(QEvent::Leave);
  QApplication::sendEvent(&bar, &leave);
  QCOMPARE(bar.displayedTimestamp(), QStringLiteral("0:25"));
}

void WaveSeekBarTest::timestampBackdropIsTranslucentAndRounded() {
  CommonUi::WaveformBar bar;
  bar.resize(400, 76);
  bar.setTimestampVisible(true);
  bar.show();
  QVERIFY(QTest::qWaitForWindowExposed(&bar));

  QImage withTimestamp(bar.size(), QImage::Format_ARGB32_Premultiplied);
  withTimestamp.fill(Qt::transparent);
  bar.render(&withTimestamp);

  bar.setTimestampVisible(false);
  QImage withoutTimestamp(bar.size(), QImage::Format_ARGB32_Premultiplied);
  withoutTimestamp.fill(Qt::transparent);
  bar.render(&withoutTimestamp);

  QFont timeFont(CommonUi::codeFontFamily());
  timeFont.setStyleHint(QFont::Monospace);
  if (!QFontInfo(timeFont).fixedPitch()) {
    timeFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
  }
  timeFont.setPixelSize(qMax(9, CommonUi::scalePx(11)));
  timeFont.setBold(true);
  const QFontMetrics metrics(timeFont);
  const int rightPad = CommonUi::scalePx(6);
  const int bottomPad = CommonUi::scalePx(4);
  const int horizontalPadding = CommonUi::scalePx(4);
  const int verticalPadding = CommonUi::scalePx(2);
  const int textHeight = metrics.height();
  const int textWidth = metrics.horizontalAdvance(bar.displayedTimestamp());
  const int visibleTextWidth = qMin(textWidth, qMax(0, bar.width() - rightPad));
  const QRect textRect(qMax(0, bar.width() - rightPad - visibleTextWidth),
                       qMax(0, bar.height() - bottomPad - textHeight), visibleTextWidth,
                       textHeight);

  const QPoint backdropInterior(textRect.left() - horizontalPadding / 2, textRect.center().y());
  const QColor before = withoutTimestamp.pixelColor(backdropInterior);
  const QColor after = withTimestamp.pixelColor(backdropInterior);
  const QColor selection = CommonUi::themeColor(CommonUi::ColorRole::Selection);
  QVERIFY2(after != before, "timestamp backdrop should alter pixels beside the text");
  QVERIFY2(after.blue() > after.red(), "timestamp backdrop should retain its dark-blue tint");
  QVERIFY2(after.blue() - before.blue() < selection.blue() - before.blue(),
           "timestamp backdrop should remain translucent");

  const QPoint roundedCorner(textRect.left() - horizontalPadding,
                             textRect.top() - verticalPadding);
  QCOMPARE(withTimestamp.pixelColor(roundedCorner), withoutTimestamp.pixelColor(roundedCorner));
}

QTEST_MAIN(WaveSeekBarTest)
#include "wave_seek_bar_test.moc"
