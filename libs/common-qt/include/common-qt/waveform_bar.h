#pragma once

#include <QColor>
#include <QPair>
#include <QPointer>
#include <QPushButton>
#include <QThreadPool>
#include <QVector>
#include <QWidget>

#include <atomic>
#include <memory>

namespace CommonUi {

/// Interactive audio waveform seek bar. ffmpeg decodes mono PCM on a worker;
/// peak data is cached. Supports seeking, A/B markers, and optional range edits.

class WaveformBar : public QWidget {
  Q_OBJECT

public:
  explicit WaveformBar(QWidget *parent = nullptr);
  /// Cancels an in-flight decode and waits briefly for the owned pool, so a
  /// worker can never deliver into a destroyed bar.
  ~WaveformBar() override;

  /// Loads (or reuses) the cached peak data for `filePath`; an empty path
  /// clears the waveform.
  void setAudioFile(const QString &filePath);

  void setDuration(qint64 durationMs);
  qint64 duration() const { return m_durationMs; }
  void setPosition(qint64 positionMs);
  qint64 position() const { return m_positionMs; }

  /// A/B loop markers in milliseconds; -1 removes a marker.
  void setLoopPoints(qint64 aMs, qint64 bMs);

  /// Enables click-drag range selection and the selection edit menu. On by
  /// default; disabling it makes every left drag seek.
  void setRangeSelectionEnabled(bool enabled);
  bool rangeSelectionEnabled() const { return m_rangeSelectionEnabled; }

  QPair<qint64, qint64> selectionRangeMs() const { return {m_selectionStartMs, m_selectionEndMs}; }
  void clearSelectionRange();

  /// Shows the apply/discard buttons when the file has unsaved edits.
  void setHasUnsavedEdits(bool has);

  /// Shows the current (or hovered) mm:ss timestamp on the bottom right.
  void setTimestampVisible(bool visible);
  bool timestampVisible() const { return m_timestampVisible; }
  QString displayedTimestamp() const;

  /// Drops the cached peak file for `filePath` (e.g. after rewriting it).
  static void clearCache(const QString &filePath);

signals:
  void seekRequested(qint64 positionMs);
  /// Kept for source compatibility: the bar no longer emits it (middle click
  /// is the A/B loop point now).
  void playPauseRequested();
  /// Middle click at `positionMs`: the next A/B loop transition, without
  /// seeking.
  void loopPointRequested(qint64 positionMs);
  /// Right click outside a selection, at this global position: the host's own
  /// track/context menu, instead of the bar treating it as a loop point.
  void trackMenuRequested(const QPoint &globalPos);
  void editRequested(const QString &action, qint64 startMs, qint64 endMs);
  void applyEditsRequested();
  void discardEditsRequested();
  /// A drag selection settled on this range.
  void rangeSelected(qint64 startMs, qint64 endMs);

protected:
  void paintEvent(QPaintEvent *event) override;
  /// Both right-click menus (the selection edit menu and the host's track
  /// menu) are opened here, from Qt's context-menu event, never from the mouse
  /// press: a press that blocks in a menu lets the platform replay it when the
  /// menu closes, which used to open the track menu on top of the edit menu.
  void contextMenuEvent(QContextMenuEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void mouseMoveEvent(QMouseEvent *event) override;
  void mouseReleaseEvent(QMouseEvent *event) override;
  void leaveEvent(QEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;

private:
  using CancelToken = std::shared_ptr<std::atomic_bool>;
  static QVector<float> computePeaks(const QString &filePath,
                                     const CancelToken &cancelled);
  qint64 positionAt(int x) const;
  void handleSeekAt(int x);

  qint64 m_durationMs = 0;
  qint64 m_positionMs = 0;
  qint64 m_loopAMs = -1;
  qint64 m_loopBMs = -1;
  int m_hoverX = -1;
  bool m_dragging = false;
  bool m_rangeSelectionEnabled = true;
  bool m_timestampVisible = false;
  qint64 m_selectionStartMs = -1;
  qint64 m_selectionEndMs = -1;
  qint64 m_selectionAnchorMs = -1;
  bool m_isSelecting = false;
  int m_pressX = -1;
  qint64 m_pressTimeMs = 0;
  QPushButton *m_applyBtn = nullptr;
  QPushButton *m_discardBtn = nullptr;

  QString m_loadedPath;
  QVector<float> m_peaks;
  /// Owned rather than the global pool: ~WaveformBar can cancel and await it.
  QThreadPool *m_pool = nullptr;
  CancelToken m_cancelToken;
};

}
