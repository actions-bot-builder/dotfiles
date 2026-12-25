#pragma once

#include "gitquery.h"

#include <QByteArray>
#include <QFrame>
#include <QImage>
#include <QString>

#include <atomic>

class QLabel;
class QSlider;
class QPushButton;
class QScrollArea;
class QWidget;

namespace CommonUi {
class ButtonGroup;
class SmallButton;
}

class ImageDiffCanvas;

/// Decoded, display-ready image diff state. Produced on a worker thread so
/// image reads, decoding, and pixel diffing never block the GUI thread.
struct ImageDiffData {
  QImage oldImage;
  QImage newImage;
  QImage diffImage;
  int diffPixelCount = 0;
  qint64 oldByteCount = 0;
  qint64 newByteCount = 0;
  QString error;
};

/// One image-diff preview request. `includeTextDiff` also computes the raw
/// text diff used by the copy action for image files.
struct ImageDiffRequest {
  QString identity;
  QString repositoryRoot;
  GitItem item;
  WorkingTreeDiffScope scope = WorkingTreeDiffScope::Combined;
  bool includeTextDiff = false;
};

/// Result of loading one image diff on a worker thread.
struct ImageDiffLoadResult {
  QString identity;
  bool isImage = false;
  QString filePath;
  QString oldLabel;
  QString newLabel;
  QString error;
  ImageDiffData data;
  QString textDiff;
};

/// Reads an image diff pair, decodes both sides, and computes the pixel diff.
/// Safe to call from a worker thread; `cancelled` is polled between reads.
ImageDiffLoadResult loadImageDiff(const ImageDiffRequest &request,
                                  const std::atomic_bool *cancelled = nullptr);
/// JobQueue overload: also cancels in-flight git processes via `cancelled`.
ImageDiffLoadResult loadImageDiff(const ImageDiffRequest &request,
                                  const CommonUi::ProcessRunner::CancelToken &cancelled);

/// Previews differences between before and after image revisions with Side by
/// Side, Overlay (onion-skin with opacity and flip toggle), and Difference
/// (pixel difference) view modes.
class ImageDiffView : public QFrame {
  Q_OBJECT
public:
  enum class Mode { SideBySide = 0, Overlay = 1, Difference = 2 };

  /// Safety limits for decoded images. Encoded byte limits live in GitQuery.
  static constexpr int kMaxImageDimension = 8192;
  static constexpr qint64 kMaxImagePixels = 9'000'000;

  explicit ImageDiffView(QWidget *parent = nullptr);
  ~ImageDiffView() override;

  /// Synchronous convenience API, used by tests and small direct previews.
  void setImageDiff(const QByteArray &oldData, const QByteArray &newData,
                    const QString &oldLabel, const QString &newLabel,
                    const QString &filePath);
  void setImageDiffData(const ImageDiffData &data, const QString &oldLabel,
                        const QString &newLabel, const QString &filePath);
  void setImageDiffError(const QString &filePath, const QString &error);
  void setStackedPresentation(bool stacked);
  void clear();

  /// Decodes both sides and computes the difference without touching widgets.
  static ImageDiffData prepareImageDiffData(const QByteArray &oldData,
                                            const QByteArray &newData,
                                            const QString &filePath);

  Mode currentMode() const { return m_mode; }
  void setMode(Mode mode);

  int opacityPercent() const { return m_opacity; }
  void setOpacityPercent(int percent);

  QImage oldImage() const { return m_oldImage; }
  QImage newImage() const { return m_newImage; }
  QImage diffImage() const { return m_diffImage; }
  int diffPixelCount() const { return m_diffPixelCount; }

signals:
  void modeChanged(Mode mode);
  void opacityChanged(int percent);

private slots:
  void onModeButtonClicked(int id);
  void onOpacitySliderChanged(int value);
  void onToggleClicked();

private:
  void updateUiForMode();
  void updateSummaryLabel();

  Mode m_mode = Mode::SideBySide;
  bool m_stacked = false;
  QString m_filePath;
  QString m_oldLabel;
  QString m_newLabel;
  QImage m_oldImage;
  QImage m_newImage;
  QImage m_diffImage;
  int m_diffPixelCount = 0;
  qint64 m_oldByteCount = 0;
  qint64 m_newByteCount = 0;
  QString m_error;
  int m_opacity = 50;

  QWidget *m_headerWidget = nullptr;
  QLabel *m_titleLabel = nullptr;
  QLabel *m_infoLabel = nullptr;
  CommonUi::ButtonGroup *m_modeButtons = nullptr;
  QWidget *m_overlayControls = nullptr;
  CommonUi::SmallButton *m_toggleButton = nullptr;
  QLabel *m_opacityLabel = nullptr;
  QSlider *m_opacitySlider = nullptr;
  QLabel *m_opacityValueLabel = nullptr;

  QScrollArea *m_scrollArea = nullptr;
  ImageDiffCanvas *m_canvas = nullptr;
};
