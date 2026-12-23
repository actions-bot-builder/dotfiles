#include "../src/audio/audio_decoder.h"
#include "../src/audio/audio_exporter.h"
#include "../src/project/project_file.h"
#include "../src/project/session_store.h"
#include "../src/ui/clip_inspector_bar.h"
#include "../src/ui/clip_timeline_widget.h"
#include "../src/ui/config.h"
#include "../src/ui/mainwindow.h"
#include "../src/ui/session_recovery_dialog.h"
#include "../src/ui/settings_dialog.h"

#include <common-qt/equalizer_button.h>
#include <common-qt/equalizer_panel.h>
#include <common-qt/ini_document.h>
#include <common-qt/inset_panel.h>
#include <common-qt/proxy_style.h>
#include <common-qt/theme.h>

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QDropEvent>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QIcon>
#include <QLabel>
#include <QLayout>
#include <QListWidget>
#include <QMargins>
#include <QMenu>
#include <QMimeData>
#include <QPaintEvent>
#include <QPushButton>
#include <QScrollBar>
#include <QSet>
#include <QSignalSpy>
#include <QShortcut>
#include <QSlider>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>
#include <QWheelEvent>
#include <QtTest>

#include <algorithm>
#include <cmath>
#include <vector>

                            namespace {

class ScopedEmptyIconTheme final {
public:
  explicit ScopedEmptyIconTheme(const QString &emptyPath)
      : m_themeSearchPaths(QIcon::themeSearchPaths()),
        m_fallbackSearchPaths(QIcon::fallbackSearchPaths()),
        m_themeName(QIcon::themeName()),
        m_fallbackThemeName(QIcon::fallbackThemeName()) {
    QIcon::setThemeSearchPaths({emptyPath});
    QIcon::setFallbackSearchPaths({emptyPath});
    QIcon::setThemeName(QStringLiteral("audio-editor-test-no-icon-theme"));
    QIcon::setFallbackThemeName({});
  }

  ~ScopedEmptyIconTheme() {
    QIcon::setThemeSearchPaths(m_themeSearchPaths);
    QIcon::setFallbackSearchPaths(m_fallbackSearchPaths);
    QIcon::setThemeName(m_themeName);
    QIcon::setFallbackThemeName(m_fallbackThemeName);
  }

private:
  QStringList m_themeSearchPaths;
  QStringList m_fallbackSearchPaths;
  QString m_themeName;
  QString m_fallbackThemeName;
};

  /// Clicks a button on the next dialog that shows up. Polling top-level
  /// widgets is the reliable form under `QT_QPA_PLATFORM=offscreen`, where a
  /// modal dialog is not always reported as the active modal widget.
  void settleNextDialog(QObject * context, const QString &buttonObjectName,
                        bool *seen) {
    auto *timer = new QTimer(context);
    timer->setInterval(10);
    QObject::connect(
        timer, &QTimer::timeout, context, [timer, buttonObjectName, seen]() {
          for (QWidget *w : QApplication::topLevelWidgets()) {
            auto *dialog = qobject_cast<QDialog *>(w);
            if (!dialog || !dialog->isVisible()) {
              continue;
            }
            QAbstractButton *button = nullptr;
            if (buttonObjectName.isEmpty()) {
              if (auto *buttons = dialog->findChild<QDialogButtonBox *>()) {
                button = buttons->button(QDialogButtonBox::Ok);
              }
            } else {
              button = dialog->findChild<QAbstractButton *>(buttonObjectName);
            }
            if (!button) {
              continue;
            }
            *seen = true;
            timer->stop();
            button->click();
            return;
          }
        });
    timer->start();
    QTimer::singleShot(8000, context, [context]() {
      for (QWidget *w : QApplication::topLevelWidgets()) {
        if (auto *dialog = qobject_cast<QDialog *>(w);
            dialog && dialog->isVisible()) {
          dialog->reject();
        }
      }
    });
  }

  std::shared_ptr<AudioSource> makeClipSource(const QString &name, int rate,
                                              qint64 frames) {
    std::vector<float> pcm(static_cast<size_t>(frames) * 2);
    for (qint64 i = 0; i < frames; ++i) {
      const float v =
          0.5f * static_cast<float>(std::sin(2.0 * M_PI * 220.0 * i / rate));
      pcm[static_cast<size_t>(i * 2)] = v;
      pcm[static_cast<size_t>(i * 2 + 1)] = v;
    }
    return AudioSource::fromInterleaved(name, name, rate, std::move(pcm));
  }

  std::shared_ptr<AudioSource> makeSegmentedSource(
      const QString &name, int rate,
      const QList<QPair<qint64, float>> &segments) {
    qint64 total = 0;
    for (const auto &seg : segments) {
      total += seg.first;
    }
    std::vector<float> pcm(static_cast<size_t>(total) * 2);
    qint64 cursor = 0;
    for (const auto &seg : segments) {
      for (qint64 i = 0; i < seg.first; ++i) {
        pcm[static_cast<size_t>((cursor + i) * 2)] = seg.second;
        pcm[static_cast<size_t>((cursor + i) * 2 + 1)] = seg.second;
      }
      cursor += seg.first;
    }
    return AudioSource::fromInterleaved(name, name, rate, std::move(pcm));
  }

  bool writeAudioFixture(const QString &path, const QString &name) {
    constexpr int kSampleRate = 48000;
    TimelineDocument sourceTimeline;
    sourceTimeline.setSampleRate(kSampleRate);
    sourceTimeline.appendSource(
        makeClipSource(name, kSampleRate, kSampleRate / 10));
    ExportOptions options;
    options.outputPath = path;
    const ExportResult result = AudioExporter::exportSnapshotSync(
        sourceTimeline.tracks(), sourceTimeline.clips(), kSampleRate, options);
    return result.ok;
  }

  class DropTestMainWindow final : public MainWindow {
  public:
    using MainWindow::dropEvent;
  };

  class PaintRegionRecorder final : public QObject {
  public:
    QList<QRect> regions;

  protected:
    bool eventFilter(QObject *watched, QEvent *event) override {
      if (event->type() == QEvent::Paint) {
        regions.append(
            static_cast<QPaintEvent *>(event)->region().boundingRect());
      }
      return QObject::eventFilter(watched, event);
    }
  };

  QList<int> trackRowBoundaries(ClipTimelineWidget * timeline, int x) {
    QList<int> rows;
    quint64 previous = 0;
    for (int y = 0; y < timeline->height(); ++y) {
      const quint64 trackId = timeline->trackIdAt(QPoint(x, y));
      if (trackId != previous) {
        rows.append(y);
        previous = trackId;
      }
    }
    return rows;
  }

} // namespace

class EditorUiTest : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void inspectorEditsAmplifySplitAndCrossjoin();
  void amplifyDialogRepeatsLastEffectOnCtrlR();
  void splitWithSelectionSplitsTwiceAndCopyPasteStacksTracks();
  void trackSectionControlsMuteAndEqualizerPopup();
  void overlappingClipsCanBeSelectedTrimmedAndRestacked();
  void multipleMainWindowsKeepIndependentSongsOpen();
  void timelineSelectionAndZoomUpdateState();
  void timelineWheelScrollsTracksTimeAndZoomByModifier();
  void rangeSelectionMovesIntersectedFragmentsAndKeepsClipSelection();
  void transportButtonsAreIconOnlyAndUpdateVariant();
  void singleClicksRedrawLastStartLineAndOutsideClicksIgnorePlayhead();
  void playheadUpdatesRepaintOnlyThePlayheadStrip();
  void trackHeaderWidthUpdatesWhenATrackIsRenamed();
  void trackBoundaryResizeOnlyChangesSectionAbove();
  void fadeTriangleDragResizesWidthAndIntensity();
  void selectionTempoSplitsFragmentAndAllowsBezierCurveDrag();
  void saveRefusesToOverwriteOriginalSourceFile();
  void playWhileReconvertingAlreadyConvertedClipDoesNotCrash();
  void singleClickOverTrackMovesPlayheadWhilePlaying();
  void clipCurveLettersToggleWithPAndTKeys();
  void undoRedoActionsOwnCtrlZAndShiftCtrlZ();
  void saveProjectWritesMueAndOpenProjectRestoresIt();
  void embeddedProjectSaveDropsDeletedTrackAudio();
  void externalFileDropCreatesNewTrackSections();
  void cleanCloseDropsTheSessionJournal();
  void recoverableSessionsAreListedWithTheirTimestamp();
  void hoveringClipsUpdatesCursorWithoutCrashing();
  void rangeSelectionShowsGrabCursors();
  void recoveredSessionCannotCloseWithoutOfferingToSave();
  void peakMeterActionTogglesTheClippingWarning();
  void draggingAClipSnapsToTheNeighbouringClipEdge();
  void crossjoinOverlapFollowsTheSelection();
  void clipFadesAreSetFromTheTimelineContextMenu();
  void volumeSliderSitsInItsOwnPanel();
  void transportToolbarDropsTheFileActionsAndTimesThePanel();
  void trackSectionsHaveNoCardBorder();
  void clipSettingsLostTheCrossjoinDefault();
  void removeSilenceDialogPreviewsAndRemovesSilenceAcrossTracks();
  void amplifySilenceDialogRequiresSelectionAndBoostsQuietSpanOnly();
  void volumeSliderPersistsAcrossWindowRestart();
  void spacebarAndPlayButtonPreserveGrayBarAndResumeCorrectly();
  void removeClippingDialogPreviewsAndRepairsAudio();

private:
  QTemporaryDir m_configDir;
  QTemporaryDir m_sessionRoot;
};

void EditorUiTest::initTestCase() {
  QVERIFY(m_configDir.isValid());
  QVERIFY(m_sessionRoot.isValid());
  qputenv("XDG_CONFIG_HOME", m_configDir.path().toUtf8());
  qputenv("AUDIOEDITOR_SESSION_ROOT", m_sessionRoot.path().toUtf8());
  qputenv("AUDIOEDITOR_SESSION_RECOVERY", "0");

  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
  CommonUi::setUiScaleFactor(1.0);
  QVERIFY(CommonUi::installProxyStyle(qApp));
}

void EditorUiTest::inspectorEditsAmplifySplitAndCrossjoin() {
  MainWindow window;
  window.resize(1000, 520);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  TimelineDocument *doc = window.timeline();
  ClipTimelineWidget *timeline = window.timelineWidget();
  const int rate = doc->sampleRate();
  const quint64 clipId = doc->appendSource(
      makeClipSource(QStringLiteral("demo.wav"), rate, rate * 2));
  QVERIFY(clipId != 0);
  timeline->selectClip(clipId);
  QApplication::processEvents();

  auto *gainSpin =
      window.findChild<QDoubleSpinBox *>(QStringLiteral("inspectorGainSpin"));
  auto *splitBtn =
      window.findChild<QPushButton *>(QStringLiteral("toolbarSplitButton"));
  auto *crossjoinBtn = window.findChild<QPushButton *>(
      QStringLiteral("inspectorCrossjoinButton"));
  auto *tempoSpin =
      window.findChild<QSpinBox *>(QStringLiteral("inspectorTempoSpin"));
  auto *pitchSpin =
      window.findChild<QDoubleSpinBox *>(QStringLiteral("inspectorPitchSpin"));
  auto *resetBtn =
      window.findChild<QPushButton *>(QStringLiteral("inspectorResetButton"));
  QVERIFY(gainSpin);
  QVERIFY(splitBtn);
  QVERIFY(crossjoinBtn);
  QVERIFY(tempoSpin);
  QVERIFY(pitchSpin);
  QVERIFY(resetBtn);

  QCOMPARE(gainSpin->height(), crossjoinBtn->height());
  QCOMPARE(tempoSpin->height(), crossjoinBtn->height());
  QCOMPARE(pitchSpin->height(), resetBtn->height());
  QVERIFY(gainSpin->height() > 0);

  QVERIFY(!window.findChild<QWidget *>(QStringLiteral("inspectorMuteButton")));
  QVERIFY(!window.findChild<QWidget *>(
      QStringLiteral("inspectorPitchCurveButton")));
  QVERIFY(!window.findChild<QWidget *>(
      QStringLiteral("inspectorTempoCurveButton")));

  QVERIFY(
      !window.findChild<QWidget *>(QStringLiteral("inspectorNormalizeButton")));
  QVERIFY(!window.findChild<QWidget *>(QStringLiteral("inspectorFadeInSpin")));
  QVERIFY(!window.findChild<QWidget *>(QStringLiteral("inspectorFadeOutSpin")));
  QVERIFY(
      !window.findChild<QWidget *>(QStringLiteral("inspectorFadeCurveCombo")));
  QVERIFY(
      !window.findChild<QWidget *>(QStringLiteral("inspectorCrossjoinSpin")));

  bool clipMenuHasNormalize = false;
  for (QMenu *menu : window.findChildren<QMenu *>()) {
    for (QAction *action : menu->actions()) {
      if (action->text() == QStringLiteral("&Normalize Clip (-1 dBFS)")) {
        clipMenuHasNormalize = true;
      }
    }
  }
  QVERIFY2(clipMenuHasNormalize,
           "Normalize stays reachable from the Clip & Effects menu");

  QVERIFY(!crossjoinBtn->isEnabled());

  gainSpin->setValue(4.5);
  QCOMPARE(doc->clipById(clipId)->gainDb, 4.5);

  timeline->setLastPlayStartFrame(rate);
  window.playbackEngine()->seekFrame(rate + rate / 4);
  splitBtn->click();
  QCOMPARE(doc->clips().size(), 2);
  QVERIFY(crossjoinBtn->isEnabled());

  const quint64 secondId = doc->clips().at(1).id;
  timeline->selectClip(secondId);
  crossjoinBtn->click();
  QVERIFY(doc->clipById(secondId)->timelineStartFrame < rate);
  QCOMPARE(doc->clipById(secondId)->fadeInCurve, FadeCurve::EqualPower);
}

void EditorUiTest::amplifyDialogRepeatsLastEffectOnCtrlR() {
  MainWindow window;
  window.resize(1000, 520);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  TimelineDocument *doc = window.timeline();
  ClipTimelineWidget *timeline = window.timelineWidget();
  const int rate = doc->sampleRate();
  const quint64 clipId = doc->appendSource(
      makeClipSource(QStringLiteral("repeat.wav"), rate, rate * 4));
  const quint64 trackId = doc->clipById(clipId)->trackId;
  timeline->selectClip(clipId);
  timeline->setSelection(rate, rate * 2, {trackId});
  QApplication::processEvents();

  bool applied = false;
  QTimer dialogDriver(&window);
  dialogDriver.setInterval(10);
  connect(&dialogDriver, &QTimer::timeout, &window, [&]() {
    for (QWidget *widget : QApplication::topLevelWidgets()) {
      auto *dialog = qobject_cast<QDialog *>(widget);
      if (!dialog || !dialog->isVisible()) {
        continue;
      }
      auto *spin = dialog->findChild<QDoubleSpinBox *>(
          QStringLiteral("amplifyGainSpin"));
      auto *apply = dialog->findChild<QAbstractButton *>(
          QStringLiteral("amplifyApplyButton"));
      if (!spin || !apply) {
        continue;
      }
      spin->setValue(6.0);
      dialogDriver.stop();
      applied = true;
      apply->click();
      return;
    }
  });
  dialogDriver.start();

  bool amplifyTriggered = false;
  for (QMenu *menu : window.findChildren<QMenu *>()) {
    for (QAction *action : menu->actions()) {
      if (action->text() == QStringLiteral("&Amplify Selection / Clip…")) {
        amplifyTriggered = true;
        action->trigger();
        break;
      }
    }
    if (amplifyTriggered) {
      break;
    }
  }
  QVERIFY(amplifyTriggered);
  QVERIFY(applied);
  QCOMPARE(doc->clips().size(), 1);
  QCOMPARE(doc->clipById(clipId)->gainRegions.size(), 1);

  auto *repeat =
      window.findChild<QAction *>(QStringLiteral("repeatLastEffectAction"));
  QVERIFY(repeat);
  QCOMPARE(repeat->shortcut(), QKeySequence(QStringLiteral("Ctrl+R")));
  QVERIFY(repeat->isEnabled());

  timeline->setSelection(rate * 2, rate * 3, {trackId});
  QApplication::processEvents();
  repeat->trigger();
  QCOMPARE(doc->clips().size(), 1);
  QCOMPARE(doc->clipById(clipId)->gainRegions.size(), 2);

  doc->undoStack()->undo();
  QCOMPARE(doc->clipById(clipId)->gainRegions.size(), 1);
}

void EditorUiTest::splitWithSelectionSplitsTwiceAndCopyPasteStacksTracks() {
  MainWindow window;
  window.resize(1000, 520);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  TimelineDocument *doc = window.timeline();
  ClipTimelineWidget *timeline = window.timelineWidget();
  const int rate = doc->sampleRate();
  const quint64 clipId = doc->appendSource(
      makeClipSource(QStringLiteral("track1.wav"), rate, rate * 4));
  timeline->selectClip(clipId);

  auto *splitBtn =
      window.findChild<QPushButton *>(QStringLiteral("toolbarSplitButton"));
  QVERIFY(splitBtn);

  timeline->setSelection(rate, rate * 3);
  splitBtn->click();
  QCOMPARE(doc->clips().size(), 3);
  QCOMPARE(doc->clips().at(0).timelineEndFrame(), static_cast<qint64>(rate));
  QCOMPARE(doc->clips().at(1).timelineStartFrame, static_cast<qint64>(rate));
  QCOMPARE(doc->clips().at(1).timelineEndFrame(),
           static_cast<qint64>(rate * 3));
  QCOMPARE(doc->clips().at(2).timelineStartFrame,
           static_cast<qint64>(rate * 3));

  QVERIFY(QMetaObject::invokeMethod(&window, "onCopySelection"));
  const quint64 newTrackId = doc->addTrack();
  timeline->setActiveTrackId(newTrackId);
  window.playbackEngine()->seekFrame(0);
  QVERIFY(QMetaObject::invokeMethod(&window, "onPasteSelection"));
  QCOMPARE(doc->clipsOnTrack(newTrackId).size(), 1);
  QCOMPARE(doc->clipsOnTrack(newTrackId).first().timelineFrameCount(),
           static_cast<qint64>(rate * 2));
}

void EditorUiTest::trackSectionControlsMuteAndEqualizerPopup() {
  QTemporaryDir iconThemeDir;
  QVERIFY(iconThemeDir.isValid());
  ScopedEmptyIconTheme noIconTheme(iconThemeDir.path());

  MainWindow window;
  window.resize(1000, 520);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  TimelineDocument *doc = window.timeline();
  const int rate = doc->sampleRate();
  doc->appendSource(makeClipSource(QStringLiteral("song.wav"), rate, rate * 2));
  const quint64 secondTrackId = doc->addTrack();
  QCOMPARE(doc->tracks().size(), 2);
  QApplication::processEvents();

  const auto muteButtons = window.timelineWidget()->findChildren<QPushButton *>(
      QStringLiteral("trackMuteButton"));
  const auto eqButtons =
      window.timelineWidget()->findChildren<CommonUi::EqualizerButton *>(
          QStringLiteral("trackEqualizerButton"));
  QCOMPARE(muteButtons.size(), 2);
  QCOMPARE(eqButtons.size(), 2);

  QPushButton *secondMute = nullptr;
  CommonUi::EqualizerButton *secondEq = nullptr;
  for (QPushButton *btn : muteButtons) {
    if (btn->property("trackId").toULongLong() == secondTrackId) {
      secondMute = btn;
    }
  }
  for (CommonUi::EqualizerButton *btn : eqButtons) {
    if (btn->property("trackId").toULongLong() == secondTrackId) {
      secondEq = btn;
    }
  }
  QVERIFY(secondMute);
  QVERIFY(secondEq);
  QVERIFY(!secondMute->icon().isNull());
  QVERIFY(!secondEq->icon().isNull());

  secondMute->click();
  QVERIFY(doc->trackById(secondTrackId)->muted);
  QVERIFY(!secondMute->icon().isNull());
  QVERIFY(CommonUi::styleVariant(secondMute) == CommonUi::StyleVariant::Danger);
  secondMute->click();
  QVERIFY(!doc->trackById(secondTrackId)->muted);
  QVERIFY(!secondMute->icon().isNull());

  auto *toggleTrackMute = window.findChild<QAction *>(
      QStringLiteral("toggleTrackSectionMuteAction"));
  QVERIFY(toggleTrackMute);
  QCOMPARE(toggleTrackMute->shortcut(),
           QKeySequence(QStringLiteral("Shift+M")));
  int secondTrackHeaderY = -1;
  for (int y = 0; y < window.timelineWidget()->height(); ++y) {
    if (window.timelineWidget()->trackIdAt(QPoint(20, y)) == secondTrackId) {
      secondTrackHeaderY = y;
      break;
    }
  }
  QVERIFY(secondTrackHeaderY >= 0);
  QTest::mouseClick(window.timelineWidget(), Qt::LeftButton, Qt::NoModifier,
                    QPoint(20, secondTrackHeaderY));
  QCOMPARE(window.timelineWidget()->activeTrackId(), secondTrackId);
  QTest::keyClick(window.timelineWidget(), Qt::Key_M, Qt::ShiftModifier);
  QVERIFY(doc->trackById(secondTrackId)->muted);
  QVERIFY(!doc->clips().first().muted);
  QTest::keyClick(window.timelineWidget(), Qt::Key_M, Qt::ShiftModifier);
  QVERIFY(!doc->trackById(secondTrackId)->muted);

  secondEq->click();
  QApplication::processEvents();
  auto *panel = window.timelineWidget()->findChild<CommonUi::EqualizerPanel *>(
      QStringLiteral("trackEqualizerPanel"));
  QVERIFY(panel);
  QVERIFY(panel->isVisible());

  auto *curve =
      panel->findChild<QWidget *>(QStringLiteral("equalizerCurveGraph"));
  QVERIFY(curve);
  QVERIFY(panel->findChildren<QSlider *>().size() == 1);
  const QPoint band0High(46, qMax(10, curve->height() / 4));
  QTest::mousePress(curve, Qt::LeftButton, Qt::NoModifier, band0High);
  QTest::mouseRelease(curve, Qt::LeftButton, Qt::NoModifier, band0High);
  QApplication::processEvents();

  QVERIFY(doc->trackById(secondTrackId)->effects.gains.first() > 0.0);
  QVERIFY(secondEq->changesPending());
}

void EditorUiTest::overlappingClipsCanBeSelectedTrimmedAndRestacked() {
  MainWindow window;
  window.resize(1000, 520);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  TimelineDocument *doc = window.timeline();
  ClipTimelineWidget *timeline = window.timelineWidget();
  doc->setSampleRate(48000);
  const int rate = doc->sampleRate();
  const quint64 trackId = doc->defaultTrackId();
  const auto source =
      makeClipSource(QStringLiteral("stack.wav"), rate, rate * 4);
  const quint64 lowerId = doc->insertSourceAt(source, 0, trackId);
  const quint64 upperId = doc->insertSourceAt(source, 0, trackId);
  QVERIFY(lowerId != 0);
  QVERIFY(upperId != 0);
  QCOMPARE(doc->clipAtFrame(rate, trackId)->id, upperId);

  auto *bringForward = window.findChild<QAction *>(
      QStringLiteral("bringSelectedClipsForwardAction"));
  auto *sendBackward = window.findChild<QAction *>(
      QStringLiteral("sendSelectedClipsBackwardAction"));
  QVERIFY(bringForward);
  QVERIFY(sendBackward);
  timeline->selectClip(0);
  QVERIFY(!bringForward->isEnabled());
  QVERIFY(!sendBackward->isEnabled());
  timeline->selectClip(upperId);
  QVERIFY(bringForward->isEnabled());
  QVERIFY(sendBackward->isEnabled());
  QVERIFY(bringForward->text().contains(QStringLiteral("Ctrl+Shift+Up")));
  QVERIFY(sendBackward->text().contains(QStringLiteral("Ctrl+Shift+Down")));

  int trackTop = -1;
  int trackBottom = -1;
  for (int y = 0; y < timeline->height(); ++y) {
    if (timeline->trackIdAt(QPoint(timeline->width() - 20, y)) == trackId) {
      if (trackTop < 0) {
        trackTop = y;
      }
      trackBottom = y;
    }
  }
  QVERIFY(trackTop >= 0);
  const int laneY = (trackTop + trackBottom) / 2;
  auto xForFrame = [timeline, laneY](qint64 frame) {
    int lo = 0;
    int hi = timeline->width() - 1;
    while (lo < hi) {
      const int mid = (lo + hi) / 2;
      if (timeline->frameAt(QPoint(mid, laneY)) < frame) {
        lo = mid + 1;
      } else {
        hi = mid;
      }
    }
    return lo;
  };

  bool selectedLowerFromOverlapMenu = false;
  bool contextHasForward = false;
  bool contextHasBackward = false;
  QTimer::singleShot(0, &window, [&]() {
    QMenu *rootMenu =
        qobject_cast<QMenu *>(QApplication::activePopupWidget());
    if (!rootMenu) {
      return;
    }
    auto *overlapMenu = rootMenu->findChild<QMenu *>(
        QStringLiteral("selectOverlappingClipMenu"));
    if (!overlapMenu) {
      return;
    }
    for (QAction *action : rootMenu->actions()) {
      contextHasForward |= action->objectName() ==
                           QStringLiteral("bringClipForwardAction");
      contextHasBackward |= action->objectName() ==
                            QStringLiteral("sendClipBackwardAction");
    }
    for (QAction *action : overlapMenu->actions()) {
      if (action->data().toULongLong() != lowerId) {
        continue;
      }
      rootMenu->close();
      action->trigger();
      selectedLowerFromOverlapMenu = true;
      return;
    }
    rootMenu->close();
  });
  QVERIFY(QMetaObject::invokeMethod(
      &window, "onTimelineContextMenu", Qt::DirectConnection,
      Q_ARG(QPoint, timeline->mapToGlobal(QPoint(xForFrame(rate), laneY))),
      Q_ARG(qint64, rate), Q_ARG(quint64, upperId), Q_ARG(quint64, trackId)));
  QVERIFY(contextHasForward);
  QVERIFY(contextHasBackward);
  QVERIFY(selectedLowerFromOverlapMenu);
  QCOMPARE(timeline->selectedClipId(), lowerId);

  const qint64 lowerCount = doc->clipById(lowerId)->timelineFrameCount();
  const qint64 upperCount = doc->clipById(upperId)->timelineFrameCount();
  const int rightEdgeX = xForFrame(rate * 4);
  const QPoint trimPress(rightEdgeX - 2, laneY);
  const QPoint trimRelease(xForFrame(rate * 3), laneY);
  QTest::mousePress(timeline, Qt::LeftButton, Qt::NoModifier, trimPress);
  QTest::mouseMove(timeline, trimRelease);
  QTest::mouseRelease(timeline, Qt::LeftButton, Qt::NoModifier, trimRelease);
  QVERIFY(doc->clipById(lowerId)->timelineFrameCount() < lowerCount);
  QCOMPARE(doc->clipById(upperId)->timelineFrameCount(), upperCount);

  bool contextForwardTriggered = false;
  QTimer::singleShot(0, &window, [&]() {
    QMenu *rootMenu =
        qobject_cast<QMenu *>(QApplication::activePopupWidget());
    if (!rootMenu) {
      return;
    }
    for (QAction *action : rootMenu->actions()) {
      if (action->objectName() != QStringLiteral("bringClipForwardAction")) {
        continue;
      }
      rootMenu->close();
      action->trigger();
      contextForwardTriggered = true;
      return;
    }
    rootMenu->close();
  });
  QVERIFY(QMetaObject::invokeMethod(
      &window, "onTimelineContextMenu", Qt::DirectConnection,
      Q_ARG(QPoint, timeline->mapToGlobal(QPoint(xForFrame(rate), laneY))),
      Q_ARG(qint64, rate), Q_ARG(quint64, upperId), Q_ARG(quint64, trackId)));
  QVERIFY(contextForwardTriggered);
  QCOMPARE(doc->clipAtFrame(rate, trackId)->id, lowerId);

  QVERIFY(timeline->selectedClipIds().contains(lowerId));
  QVERIFY(bringForward->isEnabled());
  QShortcut *bringForwardShortcut = nullptr;
  for (QShortcut *shortcut : window.findChildren<QShortcut *>()) {
    if (shortcut->key() == QKeySequence(QStringLiteral("Ctrl+Shift+Up"))) {
      bringForwardShortcut = shortcut;
      break;
    }
  }
  QVERIFY(bringForwardShortcut);
  QSignalSpy bringForwardActivated(bringForwardShortcut,
                                   &QShortcut::activated);
  window.activateWindow();
  QVERIFY(QTest::qWaitForWindowActive(&window));
  timeline->setFocus();
  QTest::keySequence(timeline,
                     QKeySequence(QStringLiteral("Ctrl+Shift+Down")));
  QCOMPARE(doc->clipAtFrame(rate, trackId)->id, upperId);
  QTest::keySequence(timeline,
                     QKeySequence(QStringLiteral("Ctrl+Shift+Up")));
  QCOMPARE(bringForwardActivated.count(), 1);
  QCOMPARE(doc->clipAtFrame(rate, trackId)->id, lowerId);
  QTest::keySequence(timeline,
                     QKeySequence(QStringLiteral("Ctrl+Shift+Down")));
  QCOMPARE(doc->clipAtFrame(rate, trackId)->id, upperId);
}

void EditorUiTest::multipleMainWindowsKeepIndependentSongsOpen() {
  MainWindow first;
  MainWindow second;
  first.resize(900, 480);
  second.resize(900, 480);
  first.show();
  second.show();
  QVERIFY(QTest::qWaitForWindowExposed(&first));
  QVERIFY(QTest::qWaitForWindowExposed(&second));

  const int rate = first.timeline()->sampleRate();
  first.timeline()->appendSource(
      makeClipSource(QStringLiteral("first-song.wav"), rate, rate));
  second.timeline()->appendSource(
      makeClipSource(QStringLiteral("second-song.wav"), rate, rate * 2));

  QCOMPARE(first.timeline()->clips().size(), 1);
  QCOMPARE(first.timeline()->clips().first().name,
           QStringLiteral("first-song.wav"));
  QCOMPARE(second.timeline()->clips().size(), 1);
  QCOMPARE(second.timeline()->clips().first().name,
           QStringLiteral("second-song.wav"));
  QVERIFY(first.timeline() != second.timeline());
}

void EditorUiTest::timelineSelectionAndZoomUpdateState() {
  MainWindow window;
  window.resize(900, 480);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  TimelineDocument *doc = window.timeline();
  ClipTimelineWidget *timeline = window.timelineWidget();
  const int rate = doc->sampleRate();
  doc->appendSource(makeClipSource(QStringLiteral("zoom.wav"), rate, rate * 4));

  const double initialPps = timeline->pixelsPerSecond();
  timeline->zoomIn();
  QVERIFY(timeline->pixelsPerSecond() > initialPps);
  timeline->zoomOut();
  QVERIFY(timeline->pixelsPerSecond() < initialPps * 1.25);

  timeline->setSelection(rate, rate * 2);
  QVERIFY(timeline->hasSelection());
  QCOMPARE(timeline->selectionStartFrame(), static_cast<qint64>(rate));
  QCOMPARE(timeline->selectionEndFrame(), static_cast<qint64>(rate * 2));

  timeline->zoomToSelection();
  QVERIFY(timeline->pixelsPerSecond() > 100.0);

  timeline->clearSelection();
  QVERIFY(!timeline->hasSelection());
}

void EditorUiTest::timelineWheelScrollsTracksTimeAndZoomByModifier() {
  MainWindow window;
  window.resize(900, 420);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  TimelineDocument *doc = window.timeline();
  ClipTimelineWidget *timeline = window.timelineWidget();
  const int rate = doc->sampleRate();
  const auto source =
      makeClipSource(QStringLiteral("wheel.wav"), rate, rate * 5);
  const quint64 firstTrack = doc->defaultTrackId();
  for (int i = 0; i < 4; ++i) {
    doc->appendSource(source, firstTrack);
  }
  for (int i = 0; i < 5; ++i) {
    doc->appendSourceToNewTrack(source);
  }
  timeline->zoomToFit();
  timeline->setPixelsPerSecond(150.0);
  QApplication::processEvents();

  QScrollBar *horizontal = nullptr;
  QScrollBar *vertical = nullptr;
  for (QScrollBar *bar : timeline->findChildren<QScrollBar *>()) {
    if (bar->orientation() == Qt::Horizontal) {
      horizontal = bar;
    } else {
      vertical = bar;
    }
  }
  QVERIFY(horizontal);
  QVERIFY(vertical);
  QVERIFY(horizontal->maximum() > 0);
  QVERIFY(vertical->maximum() > 0);

  auto sendWheel = [timeline](int delta, Qt::KeyboardModifiers modifiers) {
    const QPointF pos(200.0, 100.0);
    QWheelEvent event(pos, timeline->mapToGlobal(pos.toPoint()), QPoint(),
                      QPoint(0, delta), Qt::NoButton, modifiers,
                      Qt::NoScrollPhase, false);
    QApplication::sendEvent(timeline, &event);
  };

  sendWheel(-120, Qt::NoModifier);
  QVERIFY(vertical->value() > 0);
  const int verticalAfterDown = vertical->value();
  const int horizontalBeforeShift = horizontal->value();
  sendWheel(-120, Qt::ShiftModifier);
  QVERIFY(horizontal->value() > horizontalBeforeShift);
  QCOMPARE(vertical->value(), verticalAfterDown);

  const double beforeZoom = timeline->pixelsPerSecond();
  sendWheel(120, Qt::ControlModifier);
  QVERIFY2(timeline->pixelsPerSecond() > beforeZoom, "Ctrl+wheel must zoom in");
  const double afterZoomIn = timeline->pixelsPerSecond();
  sendWheel(-120, Qt::ControlModifier | Qt::ShiftModifier);
  QVERIFY2(timeline->pixelsPerSecond() < afterZoomIn,
           "Ctrl+Shift+wheel must zoom out");
  QCOMPARE(vertical->value(), verticalAfterDown);
}

void EditorUiTest::
    rangeSelectionMovesIntersectedFragmentsAndKeepsClipSelection() {
  MainWindow window;
  window.resize(1000, 600);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  TimelineDocument *doc = window.timeline();
  ClipTimelineWidget *timeline = window.timelineWidget();
  const int rate = doc->sampleRate();
  const auto source =
      makeClipSource(QStringLiteral("range-drag.wav"), rate, rate);
  const quint64 firstClip = doc->appendSource(source);
  const quint64 firstTrack = doc->clipById(firstClip)->trackId;
  const quint64 secondClip = doc->appendSourceToNewTrack(source);
  const quint64 secondTrack = doc->clipById(secondClip)->trackId;
  timeline->selectClip(secondClip);
  timeline->zoomToFit();
  timeline->setPixelsPerSecond(200.0);
  QApplication::processEvents();

  auto trackCenterY = [timeline](quint64 trackId) {
    int top = timeline->height();
    int bottom = -1;
    for (int y = 0; y < timeline->height(); ++y) {
      if (timeline->trackIdAt(QPoint(timeline->width() / 2, y)) == trackId) {
        top = std::min(top, y);
        bottom = std::max(bottom, y);
      }
    }
    return bottom >= top ? (top + bottom) / 2 : -1;
  };
  const int firstLaneY = trackCenterY(firstTrack);
  const int secondLaneY = trackCenterY(secondTrack);
  QVERIFY(firstLaneY >= 0);
  QVERIFY(secondLaneY > firstLaneY);
  auto xForFrame = [timeline, firstLaneY](qint64 frame) {
    int lo = 0;
    int hi = timeline->width() - 1;
    while (lo < hi) {
      const int mid = (lo + hi) / 2;
      if (timeline->frameAt(QPoint(mid, firstLaneY)) < frame) {
        lo = mid + 1;
      } else {
        hi = mid;
      }
    }
    return lo;
  };

  const int selectStartX = xForFrame(rate / 10);
  const int selectEndX = xForFrame(rate * 3 / 10);
  const qint64 selectedStart =
      timeline->frameAt(QPoint(selectStartX, firstLaneY));
  const qint64 selectedEnd = timeline->frameAt(QPoint(selectEndX, secondLaneY));
  QVERIFY(timeline->trackIdAt(QPoint(selectStartX, firstLaneY)) == firstTrack);
  QVERIFY(timeline->trackIdAt(QPoint(selectEndX, secondLaneY)) == secondTrack);

  QTest::mousePress(timeline, Qt::LeftButton, Qt::NoModifier,
                    QPoint(selectStartX, firstLaneY));
  QTest::mouseMove(timeline, QPoint(selectEndX, secondLaneY));
  QTest::mouseRelease(timeline, Qt::LeftButton, Qt::NoModifier,
                      QPoint(selectEndX, secondLaneY));
  QApplication::processEvents();

  QVERIFY(timeline->hasSelection());
  QCOMPARE(timeline->selectionStartFrame(), selectedStart);
  QCOMPARE(timeline->selectionEndFrame(), selectedEnd);
  QCOMPARE(timeline->selectionTrackIds(),
           QList<quint64>({firstTrack, secondTrack}));
  QCOMPARE(timeline->selectedClipIds(), QList<quint64>({secondClip}));

  const int undoCount = doc->undoStack()->count();
  const qint64 pressFrame = (selectedStart + selectedEnd) / 2;
  const int pressX = xForFrame(pressFrame);
  const int moveX = xForFrame(pressFrame + rate / 10);
  const qint64 actualDelta = timeline->frameAt(QPoint(moveX, secondLaneY)) -
                             timeline->frameAt(QPoint(pressX, secondLaneY));
  QTest::mousePress(timeline, Qt::LeftButton, Qt::NoModifier,
                    QPoint(pressX, secondLaneY));
  QTest::mouseMove(timeline, QPoint(moveX, secondLaneY));
  QTest::mouseRelease(timeline, Qt::LeftButton, Qt::NoModifier,
                      QPoint(moveX, secondLaneY));
  QApplication::processEvents();

  QCOMPARE(doc->undoStack()->count(), undoCount + 1);
  QCOMPARE(timeline->selectionStartFrame(), selectedStart + actualDelta);
  QCOMPARE(timeline->selectionEndFrame(), selectedEnd + actualDelta);
  QCOMPARE(timeline->selectedClipIds(), QList<quint64>({secondClip}));
  QCOMPARE(doc->clips().size(), 6);

  doc->undoStack()->undo();
  QCOMPARE(doc->clips().size(), 2);
  doc->undoStack()->redo();
  QCOMPARE(doc->clips().size(), 6);
}

void EditorUiTest::transportButtonsAreIconOnlyAndUpdateVariant() {
  QTemporaryDir iconThemeDir;
  QVERIFY(iconThemeDir.isValid());
  ScopedEmptyIconTheme noIconTheme(iconThemeDir.path());

  MainWindow window;
  window.resize(900, 480);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  auto *playBtn =
      window.findChild<QPushButton *>(QStringLiteral("transportPlayButton"));
  auto *stopBtn =
      window.findChild<QPushButton *>(QStringLiteral("transportStopButton"));
  auto *loopBtn =
      window.findChild<QPushButton *>(QStringLiteral("transportLoopButton"));
  QVERIFY(playBtn);
  QVERIFY(stopBtn);
  QVERIFY(loopBtn);
  QVERIFY(playBtn->text().isEmpty());
  QVERIFY(stopBtn->text().isEmpty());
  QVERIFY(!playBtn->icon().isNull());
  QVERIFY(!stopBtn->icon().isNull());
  QVERIFY(CommonUi::styleVariant(playBtn) == CommonUi::StyleVariant::Success);

  QVERIFY(loopBtn->text().isEmpty());
  QVERIFY(!loopBtn->icon().isNull());
  QVERIFY(loopBtn->isCheckable());
  QVERIFY(!loopBtn->isChecked());
  loopBtn->click();
  QVERIFY(loopBtn->isChecked());
  QVERIFY(!loopBtn->icon().isNull());
  loopBtn->click();
  QVERIFY(!loopBtn->isChecked());
  QVERIFY(!loopBtn->icon().isNull());

  const int rate = window.timeline()->sampleRate();
  window.timeline()->appendSource(
      makeClipSource(QStringLiteral("play.wav"), rate, rate));
  playBtn->click();
  QApplication::processEvents();
  QCOMPARE(window.playbackEngine()->state(),
           ClipPlaybackEngine::State::Playing);
  QVERIFY(CommonUi::styleVariant(playBtn) == CommonUi::StyleVariant::Danger);

  stopBtn->click();
  QApplication::processEvents();
  QCOMPARE(window.playbackEngine()->state(),
           ClipPlaybackEngine::State::Stopped);
  QVERIFY(CommonUi::styleVariant(playBtn) == CommonUi::StyleVariant::Success);
}

void EditorUiTest::
    singleClicksRedrawLastStartLineAndOutsideClicksIgnorePlayhead() {
  MainWindow window;
  window.resize(1000, 520);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  TimelineDocument *doc = window.timeline();
  ClipTimelineWidget *timeline = window.timelineWidget();
  const int rate = doc->sampleRate();
  doc->appendSource(
      makeClipSource(QStringLiteral("clicks.wav"), rate, rate * 6));
  timeline->zoomToFit();
  QApplication::processEvents();

  const QPoint laneClick1(200, 80);
  QTest::mouseClick(timeline, Qt::LeftButton, Qt::NoModifier, laneClick1);
  QApplication::processEvents();
  const qint64 pos1 = timeline->playheadFrame();
  QVERIFY(pos1 > 0);
  QVERIFY(timeline->lastPlayStartFrame().has_value());
  QCOMPARE(*timeline->lastPlayStartFrame(), pos1);

  const QPoint laneClick2(360, 80);
  QTest::mouseClick(timeline, Qt::LeftButton, Qt::NoModifier, laneClick2);
  QApplication::processEvents();
  const qint64 pos2 = timeline->playheadFrame();
  QVERIFY(pos2 > pos1);
  QVERIFY(timeline->lastPlayStartFrame().has_value());
  QCOMPARE(*timeline->lastPlayStartFrame(), pos2);

  const QPoint outsideTrack(520, timeline->height() - 40);
  QTest::mouseClick(timeline, Qt::LeftButton, Qt::NoModifier, outsideTrack);
  QApplication::processEvents();
  QCOMPARE(timeline->playheadFrame(), pos2);
  QCOMPARE(*timeline->lastPlayStartFrame(), pos2);
}

void EditorUiTest::playheadUpdatesRepaintOnlyThePlayheadStrip() {
  TimelineDocument doc;
  doc.setSampleRate(48000);
  doc.appendSource(
      makeClipSource(QStringLiteral("paint.wav"), 48000, 48000 * 4));

  ClipTimelineWidget timeline(&doc);
  timeline.resize(1000, 420);
  timeline.show();
  QVERIFY(QTest::qWaitForWindowExposed(&timeline));

  timeline.setPlayheadFrame(4800);
  QTest::qWait(50);

  PaintRegionRecorder recorder;
  timeline.installEventFilter(&recorder);
  timeline.setPlayheadFrame(5280);
  QTest::qWait(50);
  timeline.removeEventFilter(&recorder);

  QVERIFY2(!recorder.regions.isEmpty(), "moving the playhead did not repaint");
  for (const QRect &region : recorder.regions) {
    QVERIFY2(region.width() <= 40,
             qPrintable(QStringLiteral("playhead move repainted %1 px")
                            .arg(region.width())));
  }
}

void EditorUiTest::trackHeaderWidthUpdatesWhenATrackIsRenamed() {
  TimelineDocument doc;
  doc.setSampleRate(48000);
  const quint64 trackId = doc.addTrack(QStringLiteral("S"));

  ClipTimelineWidget timeline(&doc);
  timeline.resize(1000, 420);
  timeline.show();
  QVERIFY(QTest::qWaitForWindowExposed(&timeline));

  const qint64 shortNameFrame = timeline.frameAt(QPoint(600, 100));
  QVERIFY(shortNameFrame > 0);
  QVERIFY(doc.setTrackName(trackId, QString(20, QLatin1Char('W'))));
  QApplication::processEvents();

  const qint64 longNameFrame = timeline.frameAt(QPoint(600, 100));
  QVERIFY2(longNameFrame < shortNameFrame,
           qPrintable(QStringLiteral(
                          "header width cache was not invalidated: %1 vs %2")
                          .arg(shortNameFrame)
                          .arg(longNameFrame)));
}

void EditorUiTest::trackBoundaryResizeOnlyChangesSectionAbove() {
  MainWindow window;
  window.resize(1000, 760);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  TimelineDocument *doc = window.timeline();
  ClipTimelineWidget *timeline = window.timelineWidget();
  const int rate = doc->sampleRate();
  doc->appendSource(
      makeClipSource(QStringLiteral("resize.wav"), rate, rate * 2));
  const quint64 secondTrack = doc->addTrack(QStringLiteral("Second"));
  const quint64 thirdTrack = doc->addTrack(QStringLiteral("Third"));
  QApplication::processEvents();

  QList<int> rows = trackRowBoundaries(timeline, 320);
  QVERIFY(rows.size() == 4);
  const quint64 topTrack = doc->tracks().first().id;
  const int firstBoundary = rows.at(1);
  const int secondBoundary = rows.at(2);

  QCOMPARE(timeline->trackIdAt(QPoint(320, firstBoundary + 10)), secondTrack);
  QCOMPARE(timeline->trackIdAt(QPoint(320, secondBoundary + 10)), thirdTrack);

  QTest::mousePress(timeline, Qt::LeftButton, Qt::NoModifier,
                    QPoint(320, firstBoundary));
  QTest::mouseMove(timeline, QPoint(320, firstBoundary + 30));
  QTest::mouseRelease(timeline, Qt::LeftButton, Qt::NoModifier,
                      QPoint(320, firstBoundary + 30));
  QApplication::processEvents();

  rows = trackRowBoundaries(timeline, 320);
  QVERIFY(rows.size() == 4);
  QCOMPARE(rows.at(1), firstBoundary + 30);
  QCOMPARE(rows.at(2), secondBoundary + 30);
  QCOMPARE(timeline->trackIdAt(QPoint(320, firstBoundary + 20)), topTrack);
  QCOMPARE(timeline->trackIdAt(QPoint(320, secondBoundary + 20)), secondTrack);

  QTest::mousePress(timeline, Qt::LeftButton, Qt::NoModifier,
                    QPoint(320, firstBoundary + 30));
  QTest::mouseMove(timeline, QPoint(320, firstBoundary));
  QTest::mouseRelease(timeline, Qt::LeftButton, Qt::NoModifier,
                      QPoint(320, firstBoundary));
  QApplication::processEvents();

  rows = trackRowBoundaries(timeline, 320);
  QVERIFY(rows.size() == 4);
  QCOMPARE(rows.at(1), firstBoundary);
  QCOMPARE(rows.at(2), secondBoundary);
}

void EditorUiTest::fadeTriangleDragResizesWidthAndIntensity() {
  MainWindow window;
  window.resize(1000, 520);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  TimelineDocument *doc = window.timeline();
  ClipTimelineWidget *timeline = window.timelineWidget();
  const int rate = doc->sampleRate();
  const quint64 clipId = doc->appendSource(
      makeClipSource(QStringLiteral("fade.wav"), rate, rate * 4));
  QVERIFY(
      doc->setClipFades(clipId, rate, 0, FadeCurve::Linear, FadeCurve::Linear));
  timeline->selectClip(clipId);
  timeline->zoomToFit();
  QApplication::processEvents();

  const QPoint startPt(125, 72);
  const QPoint endPt(210, 56);
  QTest::mousePress(timeline, Qt::LeftButton, Qt::NoModifier, startPt);
  QTest::mouseMove(timeline, endPt);
  QTest::mouseRelease(timeline, Qt::LeftButton, Qt::NoModifier, endPt);
  QApplication::processEvents();

  const AudioClip *clip = doc->clipById(clipId);
  QVERIFY(clip != nullptr);
  QVERIFY(clip->fadeInFrames > rate);
  QVERIFY(clip->fadeInIntensity < 1.0);
}

void EditorUiTest::selectionTempoSplitsFragmentAndAllowsBezierCurveDrag() {
  MainWindow window;
  window.resize(1000, 520);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  TimelineDocument *doc = window.timeline();
  ClipTimelineWidget *timeline = window.timelineWidget();
  const int rate = doc->sampleRate();
  const quint64 clipId = doc->appendSource(
      makeClipSource(QStringLiteral("tempo.wav"), rate, rate * 4));
  timeline->selectClip(clipId);
  timeline->zoomToFit();
  timeline->setSelection(rate, rate * 3);
  QApplication::processEvents();

  auto *tempoSpin =
      window.findChild<QSpinBox *>(QStringLiteral("inspectorTempoSpin"));
  QVERIFY(tempoSpin);
  tempoSpin->setValue(150);
  QTest::keyClick(tempoSpin, Qt::Key_Return);
  QApplication::processEvents();

  QCOMPARE(doc->clips().size(), 3);
  const quint64 midId = doc->clips().at(1).id;
  QCOMPARE(timeline->selectedClipId(), midId);
  const AudioClip *mid = doc->clipById(midId);
  QVERIFY(mid != nullptr);
  QVERIFY(mid->hasStretchCurve());
  QCOMPARE(mid->stretchCurve.size(), 3);
  QCOMPARE(mid->stretchCurve.first().tempoRatio, 1.0);
  QCOMPARE(mid->stretchCurve.last().tempoRatio, 1.5);

  QTRY_VERIFY_WITH_TIMEOUT(!doc->clipById(midId)->stretchPending, 10000);

  doc->setClipCurveMode(midId, CurveMode::Tempo);
  const AudioClip *curved = doc->clipById(midId);
  QVERIFY(curved != nullptr);
  QCOMPARE(curved->activeCurve, CurveMode::Tempo);

  const double midSec =
      (curved->timelineStartFrame + curved->timelineFrameCount() * 0.5) / rate;
  const int midX =
      qRound(CommonUi::scalePx(88) + midSec * timeline->pixelsPerSecond());
  const int waveTop =
      CommonUi::scalePx(26) + CommonUi::scalePx(8) + CommonUi::scalePx(22);
  const int waveBottom =
      CommonUi::scalePx(26) + CommonUi::scalePx(112) - CommonUi::scalePx(8);
  const qreal waveCenterY = (waveTop + waveBottom) / 2.0;

  QTest::mousePress(timeline, Qt::LeftButton, Qt::NoModifier,
                    QPoint(midX, qRound(waveCenterY)));
  QTest::mouseMove(timeline, QPoint(midX, waveTop + 5));
  QTest::mouseRelease(timeline, Qt::LeftButton, Qt::NoModifier,
                      QPoint(midX, waveTop + 5));
  QApplication::processEvents();

  const AudioClip *bent = doc->clipById(midId);
  QVERIFY(bent != nullptr);
  QCOMPARE(bent->stretchCurve.size(), 3);
  QVERIFY(bent->stretchCurve.at(1).tempoRatio > 1.25);
  QTRY_VERIFY_WITH_TIMEOUT(!doc->clipById(midId)->stretchPending, 10000);
}

void EditorUiTest::draggingAClipSnapsToTheNeighbouringClipEdge() {
  MainWindow window;
  window.resize(1100, 520);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  TimelineDocument *doc = window.timeline();
  ClipTimelineWidget *timeline = window.timelineWidget();
  doc->setSampleRate(48000);
  const quint64 leftId = doc->appendSource(
      makeClipSource(QStringLiteral("snap-a.wav"), 48000, 96000));
  const quint64 rightId = doc->appendSource(
      makeClipSource(QStringLiteral("snap-b.wav"), 48000, 96000));
  const qint64 leftEnd = doc->clipById(leftId)->timelineEndFrame();
  QCOMPARE(leftEnd, doc->clipById(rightId)->timelineStartFrame);
  timeline->setPixelsPerSecond(60.0);
  QApplication::processEvents();

  const int headerY =
      CommonUi::scalePx(26) + CommonUi::scalePx(8) + CommonUi::scalePx(22) / 2;
  auto xForFrame = [timeline, headerY](qint64 frame) {
    int lo = 0;
    int hi = timeline->width() - 1;
    while (lo < hi) {
      const int mid = (lo + hi) / 2;
      if (timeline->frameAt(QPoint(mid, headerY)) < frame) {
        lo = mid + 1;
      } else {
        hi = mid;
      }
    }
    return lo;
  };
  auto frameAtX = [timeline, headerY](int x) {
    return timeline->frameAt(QPoint(x, headerY));
  };

  auto dragClipToRawStart = [&](quint64 clipId, qint64 rawStart) -> qint64 {
    const AudioClip *clip = doc->clipById(clipId);
    if (!clip) {
      return -1;
    }
    const qint64 startBefore = clip->timelineStartFrame;
    const qint64 endBefore = clip->timelineEndFrame();
    const qint64 grabFrame = startBefore + 24000;
    const int pressX = xForFrame(grabFrame);
    const qint64 pressFrame = frameAtX(pressX);
    if (pressFrame < startBefore || pressFrame >= endBefore) {
      return -1;
    }
    const int moveX = xForFrame(grabFrame + (rawStart - startBefore));
    QTest::mousePress(timeline, Qt::LeftButton, Qt::NoModifier,
                      QPoint(pressX, headerY));
    QTest::mouseMove(timeline, QPoint(moveX, headerY));
    QTest::mouseRelease(timeline, Qt::LeftButton, Qt::NoModifier,
                        QPoint(moveX, headerY));
    QApplication::processEvents();
    return startBefore + (frameAtX(moveX) - pressFrame);
  };

  const qint64 nearRaw = dragClipToRawStart(rightId, leftEnd - 1600);
  QVERIFY(nearRaw >= 0);
  QVERIFY(std::abs(nearRaw - leftEnd) <= 6400);
  QCOMPARE(doc->clipById(rightId)->timelineStartFrame, leftEnd);
  QVERIFY(!doc->clipById(rightId)->muted);

  const qint64 farRaw = dragClipToRawStart(rightId, 150000);
  QVERIFY(farRaw >= 0);
  QVERIFY(std::abs(farRaw - leftEnd) > 6400);
  QCOMPARE(doc->clipById(rightId)->timelineStartFrame, farRaw);

  const qint64 thirdStart = 400000;
  const quint64 thirdTrack = doc->addTrack(QStringLiteral("Third"));
  const quint64 thirdId = doc->insertSourceAt(
      makeClipSource(QStringLiteral("snap-c.wav"), 48000, 96000), thirdStart,
      thirdTrack);
  QVERIFY(thirdId != 0);
  const qint64 clipLen = doc->clipById(rightId)->timelineFrameCount();
  const qint64 endRaw =
      dragClipToRawStart(rightId, thirdStart - clipLen - 1600);
  QVERIFY(endRaw >= 0);
  QVERIFY(std::abs(endRaw + clipLen - thirdStart) <= 6400);
  QCOMPARE(doc->clipById(rightId)->timelineStartFrame, thirdStart - clipLen);
}

void EditorUiTest::crossjoinOverlapFollowsTheSelection() {
  MainWindow window;
  window.resize(1000, 520);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  TimelineDocument *doc = window.timeline();
  ClipTimelineWidget *timeline = window.timelineWidget();
  doc->setSampleRate(48000);
  const int rate = doc->sampleRate();
  const quint64 clipId = doc->appendSource(
      makeClipSource(QStringLiteral("join.wav"), rate, rate * 4));
  timeline->selectClip(clipId);

  auto *splitBtn =
      window.findChild<QPushButton *>(QStringLiteral("toolbarSplitButton"));
  auto *crossjoinBtn = window.findChild<QPushButton *>(
      QStringLiteral("inspectorCrossjoinButton"));
  QVERIFY(splitBtn);
  QVERIFY(crossjoinBtn);

  timeline->setLastPlayStartFrame(rate * 2);
  window.playbackEngine()->seekFrame(rate * 3);
  splitBtn->click();
  QCOMPARE(doc->clips().size(), 2);
  const quint64 leftId = doc->clips().at(0).id;
  const quint64 rightId = doc->clips().at(1).id;
  timeline->selectClip(rightId);
  QCOMPARE(timeline->selectedClipId(), rightId);
  QApplication::processEvents();

  timeline->setSelection(rate / 2, rate);
  crossjoinBtn->click();
  QApplication::processEvents();
  QCOMPARE(doc->clipById(leftId)->timelineEndFrame() -
               doc->clipById(rightId)->timelineStartFrame,
           static_cast<qint64>(rate / 2));
  QCOMPARE(doc->clipById(rightId)->fadeInFrames, static_cast<qint64>(rate / 2));
  QCOMPARE(doc->clipById(leftId)->fadeOutFrames, static_cast<qint64>(rate / 2));

  doc->undoStack()->undo();
  timeline->selectClip(rightId);
  timeline->setSelection(rate * 2, rate * 2 + rate / 4);
  crossjoinBtn->click();
  QApplication::processEvents();
  QCOMPARE(doc->clipById(rightId)->fadeInFrames, static_cast<qint64>(rate / 4));
  QCOMPARE(doc->clipById(leftId)->timelineEndFrame() -
               doc->clipById(rightId)->timelineStartFrame,
           static_cast<qint64>(rate / 4));
}

void EditorUiTest::clipFadesAreSetFromTheTimelineContextMenu() {
  MainWindow window;
  window.resize(1000, 520);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  TimelineDocument *doc = window.timeline();
  ClipTimelineWidget *timeline = window.timelineWidget();
  const int rate = doc->sampleRate();
  const quint64 clipId = doc->appendSource(
      makeClipSource(QStringLiteral("fades.wav"), rate, rate * 2));
  timeline->selectClip(clipId);
  QVERIFY(doc->setClipFades(clipId, rate / 4, 0, FadeCurve::Linear,
                            FadeCurve::Linear));
  QApplication::processEvents();

  QVERIFY(!window.findChild<QWidget *>(QStringLiteral("inspectorFadeInSpin")));
  QVERIFY(!window.findChild<QWidget *>(QStringLiteral("inspectorFadeOutSpin")));
  QVERIFY(
      !window.findChild<QWidget *>(QStringLiteral("inspectorFadeCurveCombo")));

  QStringList entries;
  bool openedOnClipFades = false;
  bool applied = false;
  QTimer dialogDriver(&window);
  dialogDriver.setInterval(10);
  connect(&dialogDriver, &QTimer::timeout, &window, [&]() {
    for (QWidget *widget : QApplication::topLevelWidgets()) {
      auto *dialog = qobject_cast<QDialog *>(widget);
      if (!dialog || !dialog->isVisible()) {
        continue;
      }
      auto *fadeIn =
          dialog->findChild<QSpinBox *>(QStringLiteral("clipFadesInSpin"));
      auto *fadeOut =
          dialog->findChild<QSpinBox *>(QStringLiteral("clipFadesOutSpin"));
      auto *curve =
          dialog->findChild<QComboBox *>(QStringLiteral("clipFadesCurveCombo"));
      auto *apply = dialog->findChild<QAbstractButton *>(
          QStringLiteral("clipFadesApplyButton"));
      if (!fadeIn || !fadeOut || !curve || !apply) {
        continue;
      }
      openedOnClipFades = (fadeIn->value() == 250 && fadeOut->value() == 0);
      fadeIn->setValue(500);
      fadeOut->setValue(125);
      curve->setCurrentIndex(
          curve->findData(static_cast<int>(FadeCurve::EqualPower)));
      dialogDriver.stop();
      applied = true;
      apply->click();
      return;
    }
  });
  dialogDriver.start();

  QTimer::singleShot(0, &window, [&]() {
    auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
    if (!menu) {
      return;
    }
    for (QAction *action : menu->actions()) {
      if (!action->isSeparator()) {
        entries.append(action->text());
      }
    }
    for (QAction *action : menu->actions()) {
      if (action->text() == QStringLiteral("Clip Fades…")) {
        menu->close();
        action->trigger();
        return;
      }
    }
    menu->close();
  });

  QVERIFY(QMetaObject::invokeMethod(
      &window, "onTimelineContextMenu", Qt::DirectConnection,
      Q_ARG(QPoint, timeline->mapToGlobal(QPoint(120, 80))), Q_ARG(qint64, 0),
      Q_ARG(quint64, clipId), Q_ARG(quint64, doc->clipById(clipId)->trackId)));

  QVERIFY(entries.contains(QStringLiteral("Clip Fades…")));
  QVERIFY(openedOnClipFades);
  QVERIFY(applied);

  const AudioClip *clip = doc->clipById(clipId);
  QVERIFY(clip);
  QCOMPARE(clip->fadeInFrames, static_cast<qint64>(rate / 2));
  QCOMPARE(clip->fadeOutFrames, static_cast<qint64>(rate / 8));
  QCOMPARE(clip->fadeInCurve, FadeCurve::EqualPower);
  QCOMPARE(clip->fadeOutCurve, FadeCurve::EqualPower);
}

void EditorUiTest::volumeSliderSitsInItsOwnPanel() {
  MainWindow window;
  window.resize(900, 480);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  auto *panel =
      window.findChild<CommonUi::InsetPanel *>(QStringLiteral("volumePanel"));
  auto *label = window.findChild<QLabel *>(QStringLiteral("volumeLabel"));
  auto *slider = window.findChild<QSlider *>(QStringLiteral("volumeSlider"));
  QVERIFY(panel);
  QVERIFY(label);
  QVERIFY(slider);
  QCOMPARE(label->text(), QStringLiteral("Vol"));
  QCOMPARE(label->parentWidget(), panel);
  QCOMPARE(slider->parentWidget(), panel);
  QVERIFY(CommonUi::styleVariant(panel) == CommonUi::StyleVariant::Panel);
  QCOMPARE(panel->layout()->contentsMargins(),
           QMargins(CommonUi::scalePx(8), CommonUi::scalePx(1),
                    CommonUi::scalePx(8), CommonUi::scalePx(1)));
  QCOMPARE(panel->layout()->spacing(), CommonUi::scalePx(6));
  QCOMPARE(panel->height(),
           std::max(CommonUi::smallControlHeight(),
                    CommonUi::themeFontPixelSize() + 2 * CommonUi::scalePx(1)));

  QCOMPARE(label->palette().color(QPalette::WindowText),
           CommonUi::themeColor(CommonUi::ColorRole::DimText));
  QLabel captionReference(QStringLiteral("Vol"));
  CommonUi::setTextStyle(&captionReference, CommonUi::TextStyles::Caption);
  QVERIFY(label->font().pixelSize() > 0 &&
          label->font().pixelSize() < captionReference.font().pixelSize());

  const QImage shot = panel->grab().toImage();
  const int gapX = (label->geometry().right() + slider->geometry().left()) / 2;
  QVERIFY(gapX > label->geometry().right());
  QCOMPARE(shot.pixelColor(gapX, panel->height() / 2),
           CommonUi::themeColor(CommonUi::ColorRole::Surface));

  slider->setValue(100);
  const QPoint press(slider->width() / 4, slider->height() / 2);
  QTest::mousePress(slider, Qt::LeftButton, Qt::NoModifier, press);
  QTest::mouseRelease(slider, Qt::LeftButton, Qt::NoModifier, press);
  QVERIFY(slider->value() < 40);
  QCOMPARE(window.playbackEngine()->volumePercent(), slider->value());
  slider->setValue(100);
}

void EditorUiTest::transportToolbarDropsTheFileActionsAndTimesThePanel() {
  MainWindow window;
  window.resize(1000, 520);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  QStringList buttonTexts;
  for (QPushButton *button : window.findChildren<QPushButton *>()) {
    if (!button->text().isEmpty()) {
      buttonTexts.append(button->text());
    }
  }
  for (const QString &dropped :
       {QStringLiteral("Open"), QStringLiteral("Open Project"),
        QStringLiteral("Save"), QStringLiteral("Save As…"),
        QStringLiteral("Export…")}) {
    QVERIFY2(!buttonTexts.contains(dropped), qPrintable(dropped));
  }

  auto *loop =
      window.findChild<QPushButton *>(QStringLiteral("transportLoopButton"));
  QVERIFY(loop);
  QVERIFY(loop->isVisible());
  QVERIFY(loop->width() >= loop->iconSize().width());

  const int rate = window.timeline()->sampleRate();
  window.timeline()->appendSource(
      makeClipSource(QStringLiteral("clock.wav"), rate, rate * 2));
  window.playbackEngine()->seekFrame(rate * 3 / 2);
  QApplication::processEvents();

  auto *metadataCombo = window.findChild<QComboBox *>(
      QStringLiteral("exportMetadataSourceCombo"));
  QVERIFY(metadataCombo);
  QCOMPARE(metadataCombo->count(), 1);
  QCOMPARE(metadataCombo->height(), loop->height());
  QCOMPARE(metadataCombo->height(), CommonUi::smallControlHeight());
  const QSize metadataIconSize(
      CommonUi::scalePx(CommonUi::DesignTokens::Button::IconSize),
      CommonUi::scalePx(CommonUi::DesignTokens::Button::IconSize));
  QCOMPARE(metadataCombo->iconSize(), metadataIconSize);
  QCOMPARE(metadataCombo->view()->iconSize(), metadataIconSize);

  auto *panel =
      window.findChild<CommonUi::InsetPanel *>(QStringLiteral("timePanel"));
  auto *position =
      window.findChild<QLabel *>(QStringLiteral("timePositionLabel"));
  auto *total = window.findChild<QLabel *>(QStringLiteral("timeTotalLabel"));
  auto *divider = window.findChild<QFrame *>(QStringLiteral("timeDivider"));
  QVERIFY(panel);
  QVERIFY(position);
  QVERIFY(total);
  QVERIFY(divider);
  QVERIFY(CommonUi::styleVariant(panel) == CommonUi::StyleVariant::Panel);
  QCOMPARE(panel->layout()->contentsMargins(),
           QMargins(CommonUi::scalePx(8), CommonUi::scalePx(1),
                    CommonUi::scalePx(8), CommonUi::scalePx(1)));
  QCOMPARE(panel->layout()->spacing(), CommonUi::scalePx(6));
  QCOMPARE(panel->height(),
           std::max(CommonUi::smallControlHeight(),
                    CommonUi::themeFontPixelSize() + 2 * CommonUi::scalePx(1)));
  QCOMPARE(position->parentWidget(), panel);
  QCOMPARE(total->parentWidget(), panel);
  QCOMPARE(divider->parentWidget(), panel);
  QVERIFY(CommonUi::styleVariant(divider) == CommonUi::StyleVariant::Divider);
  QCOMPARE(divider->width(), 1);

  QCOMPARE(position->text(), QStringLiteral("0:01"));
  QCOMPARE(total->text(), QStringLiteral("0:02"));
  QVERIFY(!position->text().contains(QLatin1Char('.')));
  QVERIFY(!total->text().contains(QLatin1Char('.')));

  const QImage shot = panel->grab().toImage();
  const QRect dividerRect = divider->geometry();
  QVERIFY(dividerRect.height() > 0);
  const QColor rule =
      shot.pixelColor(dividerRect.center().x(), dividerRect.center().y());
  QVERIFY(std::max({rule.red(), rule.green(), rule.blue()}) -
              std::min({rule.red(), rule.green(), rule.blue()}) <=
          14);
  QVERIFY(rule.blue() <= rule.red());
}

void EditorUiTest::trackSectionsHaveNoCardBorder() {
  MainWindow window;
  window.resize(1000, 520);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  TimelineDocument *doc = window.timeline();
  ClipTimelineWidget *timeline = window.timelineWidget();
  const int rate = doc->sampleRate();
  doc->appendSource(makeClipSource(QStringLiteral("card.wav"), rate, rate * 2));
  const quint64 emptyTrack = doc->addTrack();
  timeline->setActiveTrackId(emptyTrack);
  timeline->zoomToFit();
  QApplication::processEvents();

  const QImage shot = timeline->grab().toImage();
  const QColor border = CommonUi::themeColor(CommonUi::ColorRole::Border);
  const QColor accent = CommonUi::themeColor(CommonUi::ColorRole::Accent);
  const QColor elevated =
      CommonUi::themeColor(CommonUi::ColorRole::ElevatedSurface);
  const QColor surface = CommonUi::themeColor(CommonUi::ColorRole::Surface);

  const int top = CommonUi::scalePx(26);
  const int trackH = CommonUi::scalePx(112);
  const int secondTop = top + trackH;
  const int left = 2;
  const int right = timeline->width() - 3;
  const int headerMid = CommonUi::scalePx(6);
  QVERIFY(secondTop + trackH < shot.height());

  QCOMPARE(shot.pixelColor(headerMid, top + trackH / 2), elevated);
  QCOMPARE(shot.pixelColor(headerMid, secondTop + trackH / 2), elevated);
  QCOMPARE(shot.pixelColor(left + 1, secondTop + trackH / 2), accent);
  QVERIFY(shot.pixelColor(left + 1, top + trackH / 2) != accent);

  for (int x = left + 5; x <= right; ++x) {
    for (int edgeY : {top, secondTop}) {
      QVERIFY(shot.pixelColor(x, edgeY) != border &&
              shot.pixelColor(x, edgeY) != accent);
      QVERIFY(shot.pixelColor(x, edgeY + trackH - 1) != border);
    }
  }
  for (int y = top + 1; y < top + trackH - 1; ++y) {
    QVERIFY(shot.pixelColor(right, y) != border);
  }

  const int laneMidX = (CommonUi::scalePx(88) + timeline->width()) / 2;
  const qreal waveTop =
      secondTop + CommonUi::scalePx(8) + CommonUi::scalePx(22);
  const qreal waveBottom = secondTop + trackH - 1 - CommonUi::scalePx(8);
  const int midY = qRound(waveTop + (waveBottom - waveTop) / 2.0);
  bool centreLineSeen = false;
  for (int y = midY - 1; y <= midY + 1; ++y) {
    if (shot.pixelColor(laneMidX, y) != surface) {
      centreLineSeen = true;
    }
  }
  QVERIFY(centreLineSeen);
}

void EditorUiTest::clipSettingsLostTheCrossjoinDefault() {
  EditorConfig config = EditorConfig::defaults();
  QVERIFY(config.save());
  QFile file(EditorConfig::path());
  QVERIFY(file.open(QIODevice::ReadOnly));
  const QByteArray document = file.readAll();
  QVERIFY(!document.contains("default_crossjoin_ms"));

  SettingsDialog dialog(&config);
  bool mentionsCrossjoin = false;
  bool mentionsNormalize = false;
  for (QLabel *label : dialog.findChildren<QLabel *>()) {
    if (label->text().contains(QStringLiteral("crossjoin"),
                               Qt::CaseInsensitive)) {
      mentionsCrossjoin = true;
    }
    if (label->text().contains(QStringLiteral("Normalize"),
                               Qt::CaseInsensitive)) {
      mentionsNormalize = true;
    }
  }
  QVERIFY(!mentionsCrossjoin);
  QVERIFY(mentionsNormalize);
}

void EditorUiTest::saveRefusesToOverwriteOriginalSourceFile() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString origPath = dir.filePath(QStringLiteral("original.wav"));
  const QByteArray sentinel("ORIGINAL_UNTOUCHED_SENTINEL");
  {
    QFile f(origPath);
    QVERIFY(f.open(QIODevice::WriteOnly));
    QCOMPARE(f.write(sentinel), sentinel.size());
  }

  MainWindow window;
  window.resize(900, 480);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  const int rate = window.timeline()->sampleRate();
  auto src = AudioSource::fromInterleaved(
      origPath, QStringLiteral("Original"), rate,
      std::vector<float>(static_cast<size_t>(rate) * 2, 0.25f));
  window.timeline()->appendSource(src);
  QVERIFY(window.isOriginalSourceFile(origPath));
  QVERIFY(!window.isOriginalSourceFile(
      dir.filePath(QStringLiteral("original (edited).wav"))));

  bool warningShown = false;
  settleNextDialog(&window, QStringLiteral("messageDialogOkButton"),
                   &warningShown);
  window.exportToPath(origPath, true);
  QVERIFY(warningShown);
  QApplication::processEvents();

  QFile verifyFile(origPath);
  QVERIFY(verifyFile.open(QIODevice::ReadOnly));
  QCOMPARE(verifyFile.readAll(), sentinel);
}

void EditorUiTest::playWhileReconvertingAlreadyConvertedClipDoesNotCrash() {
  MainWindow window;
  window.resize(1000, 520);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  TimelineDocument *doc = window.timeline();
  ClipTimelineWidget *timeline = window.timelineWidget();
  const int rate = doc->sampleRate();
  const quint64 clipId = doc->appendSource(
      makeClipSource(QStringLiteral("reconvert.wav"), rate, rate * 2));
  timeline->selectClip(clipId);
  QApplication::processEvents();

  QVERIFY(doc->setClipStretch(clipId, 1.5, 0.0));
  QTRY_VERIFY_WITH_TIMEOUT(doc->activeStretchJobs() == 0, 15000);
  QVERIFY(doc->clipById(clipId)->stretchedSamples != nullptr);

  auto *playBtn =
      window.findChild<QPushButton *>(QStringLiteral("transportPlayButton"));
  QVERIFY(playBtn);
  QVERIFY(doc->setClipStretch(clipId, 0.75, 4.0));
  playBtn->click();
  QApplication::processEvents();

  QVERIFY(doc->setClipStretch(clipId, 1.35, -2.0));
  QTest::qWait(50);
  QVERIFY(doc->setClipStretch(clipId, 1.8, 3.0));
  QTRY_VERIFY_WITH_TIMEOUT(doc->activeStretchJobs() == 0, 20000);

  window.playbackEngine()->stop();
  QVERIFY(doc->clipById(clipId) != nullptr);
  QVERIFY(!doc->clipById(clipId)->stretchPending);
  QVERIFY(doc->clipById(clipId)->stretchedSamples != nullptr);
}

void EditorUiTest::singleClickOverTrackMovesPlayheadWhilePlaying() {
  MainWindow window;
  window.resize(1000, 520);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  TimelineDocument *doc = window.timeline();
  ClipTimelineWidget *timeline = window.timelineWidget();
  const int rate = doc->sampleRate();
  doc->appendSource(makeClipSource(QStringLiteral("seek.wav"), rate, rate * 6));
  timeline->zoomToFit();
  QApplication::processEvents();

  auto *playBtn =
      window.findChild<QPushButton *>(QStringLiteral("transportPlayButton"));
  QVERIFY(playBtn);
  playBtn->click();
  QApplication::processEvents();
  QCOMPARE(window.playbackEngine()->state(),
           ClipPlaybackEngine::State::Playing);

  const qint64 beforeClick = timeline->playheadFrame();
  QTest::mouseClick(timeline, Qt::LeftButton, Qt::NoModifier, QPoint(420, 80));
  QApplication::processEvents();

  QCOMPARE(window.playbackEngine()->state(),
           ClipPlaybackEngine::State::Playing);
  QVERIFY(timeline->playheadFrame() > beforeClick + rate / 2);
  QCOMPARE(window.playbackEngine()->positionFrame(), timeline->playheadFrame());
  QVERIFY(timeline->lastPlayStartFrame().has_value());
  QCOMPARE(*timeline->lastPlayStartFrame(), timeline->playheadFrame());
  window.playbackEngine()->stop();
}

void EditorUiTest::clipCurveLettersToggleWithPAndTKeys() {
  MainWindow window;
  window.resize(1000, 520);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  TimelineDocument *doc = window.timeline();
  ClipTimelineWidget *timeline = window.timelineWidget();
  const int rate = doc->sampleRate();
  const quint64 clipId = doc->appendSource(
      makeClipSource(QStringLiteral("curve.wav"), rate, rate * 2));
  timeline->selectClip(clipId);
  timeline->setFocus();
  QApplication::processEvents();

  const int commandsBefore = doc->undoStack()->count();
  QTest::keyClick(timeline, Qt::Key_P);
  QCOMPARE(doc->clipById(clipId)->activeCurve, CurveMode::Pitch);
  QVERIFY(doc->clipById(clipId)->stretchCurve.size() >= 2);
  QCOMPARE(doc->undoStack()->count(), commandsBefore + 1);

  QTest::keyClick(timeline, Qt::Key_P);
  QCOMPARE(doc->clipById(clipId)->activeCurve, CurveMode::None);
  QCOMPARE(doc->undoStack()->count(), commandsBefore + 2);

  QTest::keyClick(timeline, Qt::Key_T);
  QCOMPARE(doc->clipById(clipId)->activeCurve, CurveMode::Tempo);

  doc->undoStack()->undo();
  QCOMPARE(doc->clipById(clipId)->activeCurve, CurveMode::None);
}

void EditorUiTest::undoRedoActionsOwnCtrlZAndShiftCtrlZ() {
  MainWindow window;
  window.resize(900, 480);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  auto *undoAct = window.findChild<QAction *>(QStringLiteral("editUndoAction"));
  auto *redoAct = window.findChild<QAction *>(QStringLiteral("editRedoAction"));
  QVERIFY(undoAct);
  QVERIFY(redoAct);
  QCOMPARE(undoAct->shortcut(), QKeySequence(QKeySequence::Undo));
  QCOMPARE(undoAct->shortcutContext(), Qt::WindowShortcut);
  QVERIFY(redoAct->shortcuts().contains(QKeySequence(QKeySequence::Redo)));
  QCOMPARE(int(redoAct->shortcuts().count(
               QKeySequence(QStringLiteral("Ctrl+Shift+Z")))),
           1);

  TimelineDocument *doc = window.timeline();
  const int rate = doc->sampleRate();
  const quint64 clipId =
      doc->appendSource(makeClipSource(QStringLiteral("undo.wav"), rate, 1000));
  QVERIFY(doc->setClipGainDb(clipId, 3.0));
  QCOMPARE(doc->clipById(clipId)->gainDb, 3.0);

  undoAct->trigger();
  QCOMPARE(doc->clipById(clipId)->gainDb, 0.0);
  redoAct->trigger();
  QCOMPARE(doc->clipById(clipId)->gainDb, 3.0);
  undoAct->trigger();
  undoAct->trigger();
  QVERIFY(doc->clips().isEmpty());
}

void EditorUiTest::saveProjectWritesMueAndOpenProjectRestoresIt() {
  if (QStandardPaths::findExecutable(QStringLiteral("ffmpeg")).isEmpty()) {
    QSKIP("ffmpeg is required for the project round-trip test");
  }
  QTemporaryDir dir;
  QVERIFY(dir.isValid());

  MainWindow window;
  window.resize(1000, 520);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  TimelineDocument *doc = window.timeline();
  const int rate = doc->sampleRate();

  TimelineDocument exportDoc;
  exportDoc.setSampleRate(rate);
  exportDoc.appendSource(
      makeClipSource(QStringLiteral("seed.wav"), rate, rate / 4));
  const QString wavPath = dir.filePath(QStringLiteral("seed.wav"));
  ExportOptions exportOptions;
  exportOptions.outputPath = wavPath;
  const ExportResult exported =
      AudioExporter::exportClipsSync(exportDoc.clips(), rate, exportOptions);
  QVERIFY2(exported.ok, qPrintable(exported.error));

  const DecodeResult decoded = AudioDecoder::decodeFileSync(wavPath, rate);
  QVERIFY2(decoded.ok, qPrintable(decoded.error));
  const quint64 clipId = doc->appendSource(decoded.source);
  QVERIFY(doc->setClipGainDb(clipId, -4.5));
  const quint64 addedTrack = doc->addTrack();
  QVERIFY(addedTrack != 0);

  QCOMPARE(window.defaultProjectFileName(), QStringLiteral("untitled.mue"));

  const QString projectPath = dir.filePath(QStringLiteral("take.mue"));
  QVERIFY(window.saveProjectTo(projectPath));
  QCOMPARE(window.projectPath(), projectPath);
  QCOMPARE(window.defaultProjectFileName(), QStringLiteral("take.mue"));
  QCOMPARE(QDir(window.projectDialogDirectory()),
           QDir(QFileInfo(projectPath).absolutePath()));
  QVERIFY(!doc->hasUnsavedChanges());

  QFile file(projectPath);
  QVERIFY(file.open(QIODevice::ReadOnly));
  const QByteArray bytes = file.readAll();
  QVERIFY(bytes.startsWith("PK"));
  const QString text = QString::fromUtf8(bytes);
  QVERIFY(text.contains(QStringLiteral("[project]")));
  QVERIFY(text.contains(QStringLiteral("[track.1]")));
  QVERIFY(text.contains(QStringLiteral("[clip.1]")));
  QVERIFY(text.contains(QStringLiteral("embed_audio=1")));
  QVERIFY(text.contains(QStringLiteral("source=audio/")));
  QVERIFY(!text.contains(wavPath));

  QSignalSpy sameWindowOpened(&window, &MainWindow::projectOpened);
  QVERIFY(window.openProject(projectPath));
  QTRY_COMPARE_WITH_TIMEOUT(sameWindowOpened.count(), 1, 15000);
  const QString extractedPath =
      window.timeline()->clips().first().source->filePath;
  QVERIFY(extractedPath != wavPath);
  QVERIFY(extractedPath.contains(QStringLiteral("audioeditor-mue-")));
  QVERIFY(QFileInfo::exists(extractedPath));

  MainWindow reopened;
  reopened.resize(1000, 520);
  reopened.show();
  QVERIFY(QTest::qWaitForWindowExposed(&reopened));
  QSignalSpy opened(&reopened, &MainWindow::projectOpened);
  QVERIFY(reopened.openProject(projectPath));
  QTRY_VERIFY_WITH_TIMEOUT(opened.count() == 1, 15000);

  QCOMPARE(reopened.projectPath(), projectPath);
  QCOMPARE(reopened.timeline()->sampleRate(), rate);
  QCOMPARE(reopened.timeline()->tracks().size(), 2);
  QCOMPARE(reopened.timeline()->clips().size(), 1);
  QCOMPARE(reopened.timeline()->clips().first().gainDb, -4.5);
  QVERIFY(reopened.timeline()->clips().first().source->filePath != wavPath);
  QVERIFY(
      QFileInfo::exists(reopened.timeline()->clips().first().source->filePath));
  QVERIFY(!reopened.timeline()->hasUnsavedChanges());
  QCOMPARE(reopened.timeline()->undoStack()->count(), 0);
  QVERIFY(reopened.timeline()->nextClipId() > doc->clips().first().id);
}

void EditorUiTest::embeddedProjectSaveDropsDeletedTrackAudio() {
  if (QStandardPaths::findExecutable(QStringLiteral("ffmpeg")).isEmpty()) {
    QSKIP("ffmpeg is required for the embedded-audio save test");
  }
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString firstPath = dir.filePath(QStringLiteral("keep.wav"));
  const QString secondPath = dir.filePath(QStringLiteral("drop.wav"));
  QVERIFY(writeAudioFixture(firstPath, QStringLiteral("Keep")));
  QVERIFY(writeAudioFixture(secondPath, QStringLiteral("Drop")));

  MainWindow window;
  window.resize(1000, 520);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  TimelineDocument *doc = window.timeline();
  const DecodeResult first =
      AudioDecoder::decodeFileSync(firstPath, doc->sampleRate());
  const DecodeResult second =
      AudioDecoder::decodeFileSync(secondPath, doc->sampleRate());
  QVERIFY2(first.ok, qPrintable(first.error));
  QVERIFY2(second.ok, qPrintable(second.error));
  doc->appendSource(first.source);
  const quint64 secondTrack = doc->addTrack(QStringLiteral("Second"));
  doc->appendSource(second.source, secondTrack);

  const QString archivePath = dir.filePath(QStringLiteral("prune.mue"));
  QVERIFY(window.saveProjectTo(archivePath));
  QFile archive(archivePath);
  QVERIFY(archive.open(QIODevice::ReadOnly));
  QByteArray bytes = archive.readAll();
  archive.close();
  QCOMPARE(int(bytes.count("\nsource=audio/")), 2);
  QVERIFY(bytes.contains("keep.wav"));
  QVERIFY(bytes.contains("drop.wav"));

  QVERIFY(doc->removeTrack(secondTrack));
  QCOMPARE(doc->clips().size(), 1);
  QVERIFY(window.saveProjectTo(archivePath));
  QVERIFY(archive.open(QIODevice::ReadOnly));
  bytes = archive.readAll();
  QCOMPARE(int(bytes.count("\nsource=audio/")), 1);
  QVERIFY(bytes.contains("keep.wav"));
  QVERIFY(!bytes.contains("drop.wav"));
}

void EditorUiTest::externalFileDropCreatesNewTrackSections() {
  if (QStandardPaths::findExecutable(QStringLiteral("ffmpeg")).isEmpty()) {
    QSKIP("ffmpeg is required for the external-drop test");
  }
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString firstPath = dir.filePath(QStringLiteral("first.wav"));
  const QString secondPath = dir.filePath(QStringLiteral("second.wav"));
  QVERIFY(writeAudioFixture(firstPath, QStringLiteral("First")));
  QVERIFY(writeAudioFixture(secondPath, QStringLiteral("Second")));

  DropTestMainWindow window;
  TimelineDocument *doc = window.timeline();
  const quint64 existingClip = doc->appendSource(
      makeClipSource(QStringLiteral("Existing"), doc->sampleRate(), 1000));
  QVERIFY(existingClip != 0);
  const quint64 existingTrack = doc->clipById(existingClip)->trackId;

  QMimeData mime;
  mime.setUrls(
      {QUrl::fromLocalFile(firstPath), QUrl::fromLocalFile(secondPath)});
  QDropEvent event(QPointF(20.0, 20.0), Qt::CopyAction, &mime, Qt::LeftButton,
                   Qt::NoModifier);
  window.dropEvent(&event);
  QVERIFY(event.isAccepted());

  QTRY_COMPARE_WITH_TIMEOUT(doc->clips().size(), 3, 15000);
  QCOMPARE(doc->tracks().size(), 3);
  QSet<quint64> trackIds;
  QSet<quint64> droppedTrackIds;
  for (const AudioClip &clip : doc->clips()) {
    trackIds.insert(clip.trackId);
    if (clip.source->filePath == firstPath ||
        clip.source->filePath == secondPath) {
      droppedTrackIds.insert(clip.trackId);
    }
  }
  QCOMPARE(trackIds.size(), 3);
  QVERIFY(trackIds.contains(existingTrack));
  QCOMPARE(droppedTrackIds.size(), 2);
  QVERIFY(!droppedTrackIds.contains(existingTrack));
}

void EditorUiTest::cleanCloseDropsTheSessionJournal() {
  auto *window = new MainWindow();
  window->resize(900, 480);
  window->show();
  QVERIFY(QTest::qWaitForWindowExposed(window));

  SessionStore *session = window->sessionStore();
  QVERIFY(session);
  const QString directory = session->directoryPath();
  QVERIFY(!directory.isEmpty());
  QVERIFY(QFileInfo::exists(directory));
  QCOMPARE(QFileInfo(directory).fileName(),
           QString::number(QFileInfo(directory).fileName().toLongLong()));

  window->timeline()->appendSource(makeClipSource(
      QStringLiteral("journal.wav"), window->timeline()->sampleRate(), 1000));
  QVERIFY(QFileInfo::exists(session->projectFilePath()));
  QFile log(QDir(directory).filePath(QStringLiteral("history.log")));
  QVERIFY(log.open(QIODevice::ReadOnly | QIODevice::Text));
  const QString logText = QString::fromUtf8(log.readAll());
  QVERIFY(logText.contains(QStringLiteral("\tapply\tAdd clip")));

  window->timeline()->markClean();
  QVERIFY(window->close());
  QVERIFY(!QFileInfo::exists(directory));
  delete window;
}

void EditorUiTest::recoverableSessionsAreListedWithTheirTimestamp() {
  QTemporaryDir root;
  QVERIFY(root.isValid());
  constexpr qint64 kStartedAtNs = 1700000015000000000LL;
  const QString directory =
      QDir(root.path()).filePath(QString::number(kStartedAtNs));
  QVERIFY(QDir().mkpath(directory));

  ProjectData data;
  data.sampleRate = 48000;
  AudioTrack track;
  track.id = 1;
  data.state.tracks.append(track);
  AudioClip clip;
  clip.id = 1;
  clip.trackId = 1;
  clip.source = makeClipSource(QStringLiteral("crash.wav"), 48000, 480);
  clip.sourceFrameCount = 480;
  data.state.clips.append(clip);
  QVERIFY(ProjectFile::write(SessionStore::projectFilePathIn(directory), data));

  CommonUi::IniDocument meta;
  meta.setValue(QStringLiteral("session"), QStringLiteral("started_ns"),
                QString::number(kStartedAtNs));
  meta.setValue(QStringLiteral("session"), QStringLiteral("pid"),
                QStringLiteral("0"));
  meta.setValue(QStringLiteral("session"), QStringLiteral("app"),
                QStringLiteral("audioeditor"));
  QVERIFY(meta.writeFile(directory + QStringLiteral("/session.meta")));

  const QList<SessionStore::RecoverableSession> sessions =
      SessionStore::listRecoverable(root.path());
  QCOMPARE(sessions.size(), 1);

  SessionRecoveryDialog dialog(sessions);
  auto *list =
      dialog.findChild<QListWidget *>(QStringLiteral("sessionRecoveryList"));
  QVERIFY(list);
  QCOMPARE(list->count(), 1);
  const QString expected =
      QDateTime::fromMSecsSinceEpoch(kStartedAtNs / 1000000)
          .toString(QStringLiteral("HH:mm:ss"));
  QVERIFY(list->item(0)->text().contains(expected));
  QCOMPARE(dialog.selectedDirectory(), directory);
}

void EditorUiTest::hoveringClipsUpdatesCursorWithoutCrashing() {
  MainWindow window;
  window.resize(1000, 520);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  TimelineDocument *doc = window.timeline();
  ClipTimelineWidget *timeline = window.timelineWidget();
  const int rate = doc->sampleRate();
  doc->appendSource(
      makeClipSource(QStringLiteral("hover.wav"), rate, rate * 4));
  timeline->zoomToFit();
  QApplication::processEvents();

  QTest::mouseMove(timeline, QPoint(200, 45));
  QApplication::processEvents();
  QCOMPARE(timeline->cursor().shape(), Qt::IBeamCursor);

  QTest::mouseMove(timeline, QPoint(200, 90));
  QApplication::processEvents();
  QCOMPARE(timeline->cursor().shape(), Qt::IBeamCursor);

  QTest::mouseMove(timeline, QPoint(200, timeline->height() - 20));
  QApplication::processEvents();
  QCOMPARE(timeline->cursor().shape(), Qt::ArrowCursor);
}

void EditorUiTest::rangeSelectionShowsGrabCursors() {
  MainWindow window;
  window.resize(1000, 720);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  TimelineDocument *doc = window.timeline();
  ClipTimelineWidget *timeline = window.timelineWidget();
  const int rate = doc->sampleRate();
  const auto source =
      makeClipSource(QStringLiteral("cursor.wav"), rate, rate * 4);
  const quint64 firstTrack = doc->defaultTrackId();
  const quint64 secondTrack = doc->addTrack(QStringLiteral("Second"));
  const quint64 emptyTrack = doc->addTrack(QStringLiteral("Empty"));
  doc->appendSource(source, firstTrack);
  doc->appendSource(source, secondTrack);
  timeline->zoomToFit();
  QApplication::processEvents();

  const QList<int> rows = trackRowBoundaries(timeline, 500);
  QVERIFY(rows.size() == 4);
  const int firstY = rows.at(0) + 80;
  const int secondY = rows.at(1) + 80;
  const int emptyY = rows.at(2) + 40;

  const QPoint insideSelection(500, firstY);
  const qint64 frame = timeline->frameAt(insideSelection);
  const qint64 halfWidth = rate / 4;
  timeline->setSelection(std::max<qint64>(0, frame - halfWidth),
                         frame + halfWidth,
                         {firstTrack, secondTrack, emptyTrack});
  QApplication::processEvents();
  QVERIFY(timeline->hasSelection());

  const auto hoverShape = [timeline](const QPoint &pos) {
    QTest::mouseMove(timeline, pos);
    QApplication::processEvents();
    return timeline->cursor().shape();
  };

  QCOMPARE(hoverShape(insideSelection), Qt::OpenHandCursor);
  QCOMPARE(hoverShape(QPoint(500, secondY)), Qt::OpenHandCursor);
  QCOMPARE(hoverShape(QPoint(500, emptyY)), Qt::OpenHandCursor);
  QCOMPARE(hoverShape(QPoint(760, firstY)), Qt::IBeamCursor);

  QTest::mousePress(timeline, Qt::LeftButton, Qt::NoModifier, insideSelection);
  QCOMPARE(timeline->cursor().shape(), Qt::ClosedHandCursor);
  const QPoint dragged = insideSelection + QPoint(16, 0);
  QTest::mouseMove(timeline, dragged);
  QCOMPARE(timeline->cursor().shape(), Qt::ClosedHandCursor);
  QTest::mouseRelease(timeline, Qt::LeftButton, Qt::NoModifier, dragged);
  QApplication::processEvents();
  QCOMPARE(timeline->cursor().shape(), Qt::OpenHandCursor);
}

void EditorUiTest::recoveredSessionCannotCloseWithoutOfferingToSave() {
  if (QStandardPaths::findExecutable(QStringLiteral("ffmpeg")).isEmpty()) {
    QSKIP("ffmpeg is required to rebuild a crashed session's audio");
  }
  QTemporaryDir sessionRoot;
  QVERIFY(sessionRoot.isValid());
  constexpr qint64 kStartedAtNs = 1700000030000000000LL;
  const QString crashDirectory =
      QDir(sessionRoot.path()).filePath(QString::number(kStartedAtNs));
  QVERIFY(QDir().mkpath(crashDirectory));

  TimelineDocument seed;
  const int rate = seed.sampleRate();
  seed.appendSource(
      makeClipSource(QStringLiteral("crash.wav"), rate, rate / 4));
  const QString wavPath =
      QDir(sessionRoot.path()).filePath(QStringLiteral("crash.wav"));
  ExportOptions exportOptions;
  exportOptions.outputPath = wavPath;
  const ExportResult exported =
      AudioExporter::exportClipsSync(seed.clips(), rate, exportOptions);
  QVERIFY2(exported.ok, qPrintable(exported.error));

  const DecodeResult decoded = AudioDecoder::decodeFileSync(wavPath, rate);
  QVERIFY2(decoded.ok, qPrintable(decoded.error));
  ProjectData data;
  data.sampleRate = rate;
  AudioTrack track;
  track.id = 1;
  data.state.tracks.append(track);
  AudioClip clip;
  clip.id = 1;
  clip.trackId = 1;
  clip.source = decoded.source;
  clip.sourceFrameCount = decoded.source->totalFrames();
  data.state.clips.append(clip);
  QVERIFY(ProjectFile::write(SessionStore::projectFilePathIn(crashDirectory),
                             data));

  CommonUi::IniDocument meta;
  meta.setValue(QStringLiteral("session"), QStringLiteral("started_ns"),
                QString::number(kStartedAtNs));
  meta.setValue(QStringLiteral("session"), QStringLiteral("pid"),
                QStringLiteral("0"));
  meta.setValue(QStringLiteral("session"), QStringLiteral("app"),
                QStringLiteral("audioeditor"));
  QVERIFY(meta.writeFile(crashDirectory + QStringLiteral("/session.meta")));

  const QByteArray previousRoot = qgetenv("AUDIOEDITOR_SESSION_ROOT");
  const QByteArray previousRecovery = qgetenv("AUDIOEDITOR_SESSION_RECOVERY");
  qputenv("AUDIOEDITOR_SESSION_ROOT", sessionRoot.path().toUtf8());
  qunsetenv("AUDIOEDITOR_SESSION_RECOVERY");

  QObject watcher;
  bool restoreDialogSeen = false;
  settleNextDialog(&watcher, QString(), &restoreDialogSeen);

  MainWindow window;
  window.resize(1000, 520);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));
  QTRY_VERIFY_WITH_TIMEOUT(!window.timeline()->isEmpty(), 12000);
  QVERIFY(restoreDialogSeen);
  QVERIFY(window.projectPath().isEmpty());
  QVERIFY(window.hasUnsavedWork());

  bool closePromptSeen = false;
  settleNextDialog(&window, QStringLiteral("unsavedCancelButton"),
                   &closePromptSeen);
  QVERIFY(!window.close());
  QVERIFY(closePromptSeen);
  QVERIFY(QFileInfo::exists(window.sessionStore()->directoryPath()));

  const QString savePath =
      QDir(sessionRoot.path()).filePath(QStringLiteral("recovered.mue"));
  QVERIFY(window.saveProjectTo(savePath));
  QCOMPARE(window.projectPath(), savePath);
  QVERIFY(!window.hasUnsavedWork());

  qputenv("AUDIOEDITOR_SESSION_ROOT", previousRoot);
  if (!previousRecovery.isNull()) {
    qputenv("AUDIOEDITOR_SESSION_RECOVERY", previousRecovery);
  }
}

void EditorUiTest::peakMeterActionTogglesTheClippingWarning() {
  MainWindow window;
  window.resize(1000, 520);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  auto *action =
      window.findChild<QAction *>(QStringLiteral("viewPeakMeterAction"));
  QVERIFY(action);
  QVERIFY(action->isCheckable());
  QVERIFY(action->isChecked());
  auto *label =
      window.findChild<QLabel *>(QStringLiteral("clippingWarningLabel"));
  QVERIFY(label);
  QVERIFY(!label->isVisibleTo(&window));

  emit window.playbackEngine()->clippingDetected(true, 1.8);
  QVERIFY(label->isVisibleTo(&window));
  QVERIFY(label->text().contains(QStringLiteral("+1.8 dBFS")));

  action->setChecked(false);
  QVERIFY(!label->isVisibleTo(&window));
  emit window.playbackEngine()->clippingDetected(true, 2.4);
  QVERIFY(!label->isVisibleTo(&window));
  QVERIFY(!EditorConfig::load().clippingWarning);

  action->setChecked(true);
  emit window.playbackEngine()->clippingDetected(true, 2.4);
  QVERIFY(label->isVisibleTo(&window));
  QVERIFY(EditorConfig::load().clippingWarning);
}

void EditorUiTest::removeSilenceDialogPreviewsAndRemovesSilenceAcrossTracks() {
  MainWindow window;
  window.resize(1000, 520);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  TimelineDocument *doc = window.timeline();
  ClipTimelineWidget *timeline = window.timelineWidget();
  const int rate = doc->sampleRate();
  const quint64 t1 = doc->defaultTrackId();
  doc->appendSource(makeSegmentedSource(
                        QStringLiteral("bass.wav"), rate,
                        {{rate / 2, 0.5f}, {rate / 4, 0.0f}, {rate / 2, 0.5f}}),
                    t1);
  const quint64 c2 = doc->appendSourceToNewTrack(makeSegmentedSource(
      QStringLiteral("drums.wav"), rate,
      {{rate / 4, 0.8f}, {rate / 4, 0.0f}, {3 * rate / 4, 0.8f}}));
  const quint64 t2 = doc->clipById(c2)->trackId;
  timeline->setActiveTrackId(t1);
  QApplication::processEvents();

  bool applied = false;
  bool previewMatched = false;
  QTimer driver(&window);
  driver.setInterval(10);
  connect(&driver, &QTimer::timeout, &window, [&]() {
    for (QWidget *w : QApplication::topLevelWidgets()) {
      auto *dialog = qobject_cast<QDialog *>(w);
      if (!dialog || !dialog->isVisible()) {
        continue;
      }
      auto *list = dialog->findChild<QListWidget *>(
          QStringLiteral("removeSilenceTrackList"));
      auto *threshold = dialog->findChild<QDoubleSpinBox *>(
          QStringLiteral("removeSilenceThresholdSpin"));
      auto *offset = dialog->findChild<QDoubleSpinBox *>(
          QStringLiteral("removeSilenceOffsetSpin"));
      auto *preview = dialog->findChild<QLabel *>(
          QStringLiteral("removeSilencePreviewLabel"));
      auto *apply = dialog->findChild<QAbstractButton *>(
          QStringLiteral("removeSilenceApplyButton"));
      if (!list || !threshold || !offset || !preview || !apply) {
        continue;
      }
      QCOMPARE(list->count(), 2);
      QCOMPARE(list->item(0)->checkState(), Qt::Checked);
      QCOMPARE(list->item(1)->checkState(), Qt::Unchecked);
      threshold->setValue(-40.0);
      offset->setValue(0.0);
      QApplication::processEvents();
      previewMatched =
          preview->text().contains(QStringLiteral("1 silent fragment(s)"));
      driver.stop();
      applied = true;
      apply->click();
      return;
    }
  });
  driver.start();

  bool triggered = false;
  for (QMenu *menu : window.findChildren<QMenu *>()) {
    for (QAction *action : menu->actions()) {
      if (action->text() == QStringLiteral("Remove &Silence…")) {
        triggered = true;
        action->trigger();
        break;
      }
    }
    if (triggered) {
      break;
    }
  }
  QVERIFY(triggered);
  QVERIFY(applied);
  QVERIFY(previewMatched);
  QCOMPARE(doc->trackEndFrame(t1), qint64(rate));
  QCOMPARE(doc->trackEndFrame(t2), qint64(rate));

  doc->undoStack()->undo();
  QCOMPARE(doc->trackEndFrame(t1), qint64(5 * rate / 4));
  QCOMPARE(doc->trackEndFrame(t2), qint64(5 * rate / 4));
}

void EditorUiTest::
    amplifySilenceDialogRequiresSelectionAndBoostsQuietSpanOnly() {
  MainWindow window;
  window.resize(1000, 520);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  TimelineDocument *doc = window.timeline();
  ClipTimelineWidget *timeline = window.timelineWidget();
  const int rate = doc->sampleRate();
  const quint64 t1 = doc->defaultTrackId();
  doc->appendSource(makeSegmentedSource(QStringLiteral("quiet.wav"), rate,
                                        {{rate / 2, 0.5f},
                                         {rate / 2, 0.02f},
                                         {rate / 2, 0.5f},
                                         {rate / 2, 0.02f}}),
                    t1);
  QApplication::processEvents();

  auto *act =
      window.findChild<QAction *>(QStringLiteral("amplifySilenceAction"));
  QVERIFY(act);
  QVERIFY(!act->isEnabled());

  timeline->setSelection(0, rate, {t1});
  QApplication::processEvents();
  QVERIFY(act->isEnabled());

  bool configured = false;
  bool applied = false;
  QTimer driver(&window);
  driver.setInterval(10);
  connect(&driver, &QTimer::timeout, &window, [&]() {
    for (QWidget *w : QApplication::topLevelWidgets()) {
      auto *dialog = qobject_cast<QDialog *>(w);
      if (!dialog || !dialog->isVisible()) {
        continue;
      }
      auto *target = dialog->findChild<QDoubleSpinBox *>(
          QStringLiteral("amplifySilenceTargetSpin"));
      auto *threshold = dialog->findChild<QDoubleSpinBox *>(
          QStringLiteral("amplifySilenceThresholdSpin"));
      auto *preview = dialog->findChild<QLabel *>(
          QStringLiteral("amplifySilencePreviewLabel"));
      auto *apply = dialog->findChild<QAbstractButton *>(
          QStringLiteral("amplifySilenceApplyButton"));
      if (!target || !threshold || !preview || !apply) {
        continue;
      }
      if (!configured) {
        configured = true;
        target->setValue(-12.0);
        threshold->setValue(-20.0);
        return;
      }
      if (!apply->isEnabled() ||
          !preview->text().contains(QStringLiteral("quiet region(s)"))) {
        return;
      }
      driver.stop();
      applied = true;
      apply->click();
      return;
    }
  });
  driver.start();

  act->trigger();
  QVERIFY(applied);

  std::vector<float> sample(2);
  doc->mixBlock(rate * 3 / 4, 1, sample.data());
  QVERIFY2(std::abs(sample[0] - 0.2512f) < 0.01f,
           qPrintable(QStringLiteral("boosted level was %1").arg(sample[0])));

  // Outside [0, rate) selection must remain untouched.
  doc->mixBlock(rate * 7 / 4, 1, sample.data());
  QVERIFY(std::abs(sample[0] - 0.02f) < 1e-4f);

  doc->undoStack()->undo();
  doc->mixBlock(rate * 3 / 4, 1, sample.data());
  QVERIFY(std::abs(sample[0] - 0.02f) < 1e-4f);
}

void EditorUiTest::volumeSliderPersistsAcrossWindowRestart() {
  {
    MainWindow window;
    window.resize(900, 480);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto *slider = window.findChild<QSlider *>(QStringLiteral("volumeSlider"));
    QVERIFY(slider);
    slider->setValue(63);
    QApplication::processEvents();
    QCOMPARE(EditorConfig::load().volumePercent, 63);
    QCOMPARE(window.playbackEngine()->volumePercent(), 63);
  }

  MainWindow reopened;
  reopened.resize(900, 480);
  reopened.show();
  QVERIFY(QTest::qWaitForWindowExposed(&reopened));

  auto *slider = reopened.findChild<QSlider *>(QStringLiteral("volumeSlider"));
  QVERIFY(slider);
  QCOMPARE(slider->value(), 63);
  QCOMPARE(reopened.playbackEngine()->volumePercent(), 63);
  slider->setValue(100);
}

void EditorUiTest::spacebarAndPlayButtonPreserveGrayBarAndResumeCorrectly() {
  MainWindow window;
  window.resize(1000, 520);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  TimelineDocument *doc = window.timeline();
  ClipTimelineWidget *timeline = window.timelineWidget();
  auto *playBtn =
      window.findChild<QPushButton *>(QStringLiteral("transportPlayButton"));
  QVERIFY(playBtn);

  const int rate = doc->sampleRate();
  doc->appendSource(
      makeClipSource(QStringLiteral("transport.wav"), rate, rate * 4));
  timeline->zoomToFit();
  timeline->setFocus();
  QApplication::processEvents();

  // Click on timeline sets both the gray bar and the red playhead bar.
  QTest::mouseClick(timeline, Qt::LeftButton, Qt::NoModifier, QPoint(220, 80));
  QApplication::processEvents();
  QVERIFY(timeline->lastPlayStartFrame().has_value());
  const qint64 grayBar = *timeline->lastPlayStartFrame();
  QVERIFY(grayBar > 0);
  QCOMPARE(timeline->playheadFrame(), grayBar);

  // Space starts playing from the gray bar.
  QTest::keyClick(timeline, Qt::Key_Space);
  QApplication::processEvents();
  QCOMPARE(window.playbackEngine()->state(),
           ClipPlaybackEngine::State::Playing);
  QCOMPARE(timeline->lastPlayStartFrame(), std::optional<qint64>(grayBar));

  // Simulate playback advancing the red bar without moving the gray bar.
  const qint64 midPos = grayBar + rate;
  window.playbackEngine()->seekFrame(midPos);
  QApplication::processEvents();
  QCOMPARE(timeline->playheadFrame(), midPos);
  QCOMPARE(timeline->lastPlayStartFrame(), std::optional<qint64>(grayBar));

  // Pressing Space while playing pauses at the red bar WITHOUT moving the gray
  // bar.
  QTest::keyClick(timeline, Qt::Key_Space);
  QApplication::processEvents();
  QCOMPARE(window.playbackEngine()->state(), ClipPlaybackEngine::State::Paused);
  QCOMPARE(timeline->playheadFrame(), midPos);
  QCOMPARE(timeline->lastPlayStartFrame(), std::optional<qint64>(grayBar));

  // A subsequent second Space press starts playing FROM the gray bar.
  QTest::keyClick(timeline, Qt::Key_Space);
  QApplication::processEvents();
  QCOMPARE(window.playbackEngine()->state(),
           ClipPlaybackEngine::State::Playing);
  QCOMPARE(timeline->playheadFrame(), grayBar);
  QCOMPARE(window.playbackEngine()->positionFrame(), grayBar);
  QCOMPARE(timeline->lastPlayStartFrame(), std::optional<qint64>(grayBar));

  // Play/Pause button pauses at the red bar without moving the gray bar, then
  // resumes from that red bar position without moving the gray bar.
  window.playbackEngine()->seekFrame(midPos);
  QApplication::processEvents();
  playBtn->click();
  QApplication::processEvents();
  QCOMPARE(window.playbackEngine()->state(), ClipPlaybackEngine::State::Paused);
  QCOMPARE(timeline->playheadFrame(), midPos);
  QCOMPARE(timeline->lastPlayStartFrame(), std::optional<qint64>(grayBar));

  playBtn->click();
  QApplication::processEvents();
  QCOMPARE(window.playbackEngine()->state(),
           ClipPlaybackEngine::State::Playing);
  QCOMPARE(timeline->playheadFrame(), midPos);
  QCOMPARE(window.playbackEngine()->positionFrame(), midPos);
  QCOMPARE(timeline->lastPlayStartFrame(), std::optional<qint64>(grayBar));

  // Clicking elsewhere moves the gray bar to the new click position.
  QTest::mouseClick(timeline, Qt::LeftButton, Qt::NoModifier, QPoint(460, 80));
  QApplication::processEvents();
  const qint64 newGrayBar = timeline->playheadFrame();
  QVERIFY(newGrayBar > midPos);
  QCOMPARE(timeline->lastPlayStartFrame(), std::optional<qint64>(newGrayBar));

  window.playbackEngine()->stop();
}

void EditorUiTest::removeClippingDialogPreviewsAndRepairsAudio() {
  MainWindow window;
  window.resize(1000, 520);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  TimelineDocument *doc = window.timeline();
  const int rate = doc->sampleRate();
  const quint64 clipId = doc->appendSource(
      makeClipSource(QStringLiteral("clipped.wav"), rate, rate / 2));
  QVERIFY(doc->setClipGainDb(clipId, 12.0));
  QApplication::processEvents();

  bool configured = false;
  bool applied = false;
  bool previewMatched = false;
  QTimer driver(&window);
  driver.setInterval(10);
  connect(&driver, &QTimer::timeout, &window, [&]() {
    for (QWidget *w : QApplication::topLevelWidgets()) {
      auto *dialog = qobject_cast<QDialog *>(w);
      if (!dialog || !dialog->isVisible()) {
        continue;
      }
      auto *ceiling = dialog->findChild<QDoubleSpinBox *>(
          QStringLiteral("removeClippingCeilingSpin"));
      auto *preview = dialog->findChild<QLabel *>(
          QStringLiteral("removeClippingPreviewLabel"));
      auto *apply = dialog->findChild<QAbstractButton *>(
          QStringLiteral("removeClippingApplyButton"));
      if (!ceiling || !preview || !apply) {
        continue;
      }
      if (!configured) {
        configured = true;
        ceiling->setValue(-2.0);
        return;
      }
      if (!apply->isEnabled() ||
          !preview->text().contains(QStringLiteral("clipped sample(s)"))) {
        return;
      }
      previewMatched = true;
      driver.stop();
      applied = true;
      apply->click();
      return;
    }
  });
  driver.start();

  bool triggered = false;
  for (QMenu *menu : window.findChildren<QMenu *>()) {
    for (QAction *action : menu->actions()) {
      if (action->text() == QStringLiteral("Remove &Clipping / Distortion…")) {
        triggered = true;
        action->trigger();
        break;
      }
    }
    if (triggered) {
      break;
    }
  }
  QVERIFY(triggered);
  QVERIFY(applied);
  QVERIFY(previewMatched);
  QTRY_VERIFY_WITH_TIMEOUT(doc->activeRepairJobs() == 0, 10000);

  std::vector<float> buf(static_cast<size_t>(rate / 2) * 2);
  doc->mixBlock(0, rate / 2, buf.data());
  float peak = 0.0f;
  for (float s : buf) {
    peak = std::max(peak, std::abs(s));
  }
  QVERIFY2(peak <= 0.795f, qPrintable(QStringLiteral("peak was %1").arg(peak)));

  doc->undoStack()->undo();
  doc->mixBlock(0, rate / 2, buf.data());
  float undonePeak = 0.0f;
  for (float s : buf) {
    undonePeak = std::max(undonePeak, std::abs(s));
  }
  QVERIFY(undonePeak > 1.8f);
}

QTEST_MAIN(EditorUiTest)
#include "editor_ui_test.moc"


