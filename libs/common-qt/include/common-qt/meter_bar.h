#pragma once

#include <common-qt/theme.h>

#include <QRectF>
#include <QString>
#include <QWidget>

class QHideEvent;
class QPropertyAnimation;
class QShowEvent;

namespace CommonUi {

/// A thin meter for a bounded quantity: a recessed track, a rounded chunk, and
/// an optional caption above it.
///
/// QProgressBar cannot be brought in line with the suite by a stylesheet: its
/// track, text placement and indeterminate animation all come from
/// QCommonStyle, and the caption drawn inside the chunk has to change ink as
/// the chunk passes under it. This widget paints those three parts itself, so
/// the track is the same recessed dark step as an input, the chunk takes its
/// colour from a ColorRole, and the caption sits above the track where muted
/// text can stay readable at any value.
class MeterBar : public QWidget {
  Q_OBJECT
  Q_PROPERTY(qreal slidePosition READ slidePosition WRITE setSlidePosition)

public:
  explicit MeterBar(QWidget *parent = nullptr);

  void setRange(int minimum, int maximum);
  int minimum() const { return m_minimum; }
  int maximum() const { return m_maximum; }

  void setValue(int value);
  int value() const { return m_value; }

  /// How full the track is, 0..1, already clamped to the range.
  qreal fraction() const;

  /// Drawn above the track: hint size, muted, right-aligned, because the
  /// caption is a number and numbers compare better on a shared edge. An empty
  /// caption leaves a bare bar, which is what a busy strip wants.
  void setCaption(const QString &caption);
  QString caption() const { return m_caption; }

  /// Colour of the filled chunk. A caller that warns as a disk fills picks
  /// Warning or Error instead of inventing a colour.
  void setFillRole(ColorRole role);
  ColorRole fillRole() const { return m_fillRole; }

  /// Slides a partial chunk back and forth instead of showing a value; the
  /// animation only runs while the bar is visible.
  void setIndeterminate(bool indeterminate);
  bool isIndeterminate() const { return m_indeterminate; }

  QSize sizeHint() const override;
  QSize minimumSizeHint() const override;

protected:
  void paintEvent(QPaintEvent *event) override;
  void showEvent(QShowEvent *event) override;
  void hideEvent(QHideEvent *event) override;

private:
  qreal slidePosition() const { return m_slidePosition; }
  void setSlidePosition(qreal position);
  void startSlide();
  void stopSlide();
  int barThickness() const;
  QRectF trackRect() const;
  QRectF captionRect() const;
  qreal chunkWidth(const QRectF &track) const;

  int m_minimum = 0;
  int m_maximum = 100;
  int m_value = 0;
  QString m_caption;
  ColorRole m_fillRole = ColorRole::Accent;
  bool m_indeterminate = false;
  qreal m_slidePosition = 0.0;
  QPropertyAnimation *m_slide = nullptr;
};

}
