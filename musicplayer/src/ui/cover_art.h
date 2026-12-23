#pragma once

#include <QColor>
#include <QImage>
#include <QPixmap>
#include <QWidget>

// Album cover popover and art preview helpers.

namespace CommonUi {
class HoverActionController;
}

namespace CoverArt {

/// Corner radius of the album art frame, in logical pixels.
constexpr int kCornerRadius = 6;

/// Renders `art` as a square, rounded album art pixmap of `size` logical pixels.
/// An empty `art` renders the "No Art" placeholder on the same surface.
QPixmap render(const QImage &art, int size, qreal dpr);

/// The `nocover.svg` placeholder at `side` logical pixels, tinted with `color`
/// and cached per size, device-pixel ratio and tint. Shared with the thumbnail
/// table so both draw the same placeholder.
QPixmap nocoverPixmap(int side, qreal dpr, const QColor &color);

} // namespace CoverArt

class CoverPopover : public QWidget {
  Q_OBJECT

public:
  explicit CoverPopover(QWidget *parent = nullptr);

  void setArt(const QImage &art);
  void clearArt();
  bool hasArt() const { return !m_pixmap.isNull(); }

protected:
  void paintEvent(QPaintEvent *event) override;

private:
  QPixmap m_pixmap;
};

/// Shared hover preview controller for the track table and now-playing cover.
class CoverPreviewHelper : public QObject {
  Q_OBJECT

public:
  explicit CoverPreviewHelper(QWidget *parentWindow);
  ~CoverPreviewHelper() override;

  void startHover(const QString &filePath);
  void cancelHover();
  bool isVisible() const;

private slots:
  void onTimeout();

private:
  QWidget *m_parentWindow = nullptr;
  CommonUi::HoverActionController *m_hover = nullptr;
  QString m_pendingPath;
  CoverPopover *m_popover = nullptr;
};
