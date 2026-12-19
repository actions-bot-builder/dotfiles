#pragma once

#include <QFrame>
#include <QPixmap>
#include <QString>

#include <functional>

class QLabel;
class QPlainTextEdit;
class QPushButton;
class QScrollArea;
class QStackedWidget;

namespace CommonUi {

class AsyncVideoFrameExtractor;
class FeedbackButton;
class LazyFileTreeWidget;
class SyntaxHighlighter;

/// Optional audio preview implementation supplied by a media-enabled app.
struct FilePreviewAudioBinding {
  QWidget *widget = nullptr;
  std::function<void(const QString &, qint64)> showAudio;
  std::function<void()> stop;
};

/// File preview pane for PDFs, images, and text.
class FilePreviewPane : public QFrame {
  Q_OBJECT
public:
  using AudioPreviewFactory =
      std::function<FilePreviewAudioBinding(QWidget *parent)>;

  explicit FilePreviewPane(QWidget *parent = nullptr);
  ~FilePreviewPane() override;

  /// Shows `filePath`: PDF, image (via Qt plugins), audio, or text.
  void showFile(const QString &filePath);

  /// Plays `filePath` in place: album art beside the waveform, or a plain seek
  /// slider for recordings longer than 20 minutes. A negative `durationMs`
  /// reads the duration from the container.
  void showAudio(const QString &filePath, qint64 durationMs = -1);

  /// Shows a browsable tree of `path`; folders expand and collapse with a
  /// single click and files open on activation.
  void showDirectory(const QString &path);

  /// Empty `syntaxDefinition` auto-detects.
  void showText(const QString &text,
                const QString &syntaxDefinition = QString());

  void showImage(const QPixmap &pixmap);

  /// Shows a short message ("Binary file", error).
  void showMessage(const QString &message);

  void clear();

  QString currentFilePath() const { return m_currentPath; }
  QPushButton *copyButton() const;
  void setPlaceholderText(const QString &text);
  /// Installs optional audio playback UI. Without a provider, audio files show
  /// an explanatory message and the pane remains independent of media
  /// libraries.
  void setAudioPreviewFactory(AudioPreviewFactory factory);

  /// Hides built-in header (name label + copy button) for custom toolbars.
  void setHeaderVisible(bool visible);
  bool headerVisible() const;

  /// Read-only text view for hosts needing document access.
  QPlainTextEdit *textView() const { return m_textView; }

  /// Tree used to preview directories.
  LazyFileTreeWidget *directoryTree() const { return m_directoryTree; }

  /// Shows or hides the line-number gutter of the text preview and of the
  /// fullscreen viewer. Visible by default.
  void setLineNumbersVisible(bool visible);
  bool lineNumbersVisible() const { return m_lineNumbersVisible; }

  /// Text sample size for preview; larger files truncated.
  void setTextSampleLimit(int bytes);
  int textSampleLimit() const { return m_textSampleLimit; }

  /// Opens fullscreen viewer: text on centered A4 page, images fit screen, PDFs
  /// paged. `overrideText` replaces pane's text; empty `syntaxDefinition`
  /// auto-detects. Space closes.
  void openFullscreen(const QString &overrideText = QString(),
                      const QString &syntaxDefinition = QString());

signals:
  /// User requested fullscreen image view; built-in viewer opens first.
  void openFullscreenRequested();

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;

private:
  void showPdfPreview(const QString &path);
  void showImagePreview(const QString &path);
  void showVideoPreview(const QString &path);
  void showTextPreview(const QString &path);
  void applyText(const QString &text,
                 const QString &syntaxDefinition = QString(),
                 const QString &filePath = QString());
  void copyContents();
  void reportCopyFailure(const QString &reason);
  void updateImageDisplay();
  void resetCopyButton();
  void stopAudioPreview();

  QWidget *m_header = nullptr;
  QLabel *m_pathLabel = nullptr;
  FeedbackButton *m_copyButton = nullptr;
  QStackedWidget *m_stack = nullptr;
  QLabel *m_messageLabel = nullptr;
  QPlainTextEdit *m_textView = nullptr;
  LazyFileTreeWidget *m_directoryTree = nullptr;
  QWidget *m_audioWidget = nullptr;
  AudioPreviewFactory m_audioPreviewFactory;
  std::function<void(const QString &, qint64)> m_showAudio;
  std::function<void()> m_stopAudio;
  SyntaxHighlighter *m_highlighter = nullptr;
  AsyncVideoFrameExtractor *m_videoExtractor = nullptr;
  QScrollArea *m_imageScroll = nullptr;
  QLabel *m_imageLabel = nullptr;

  QString m_currentPath;
  QString m_placeholderText;
  QString m_textSyntaxDefinition;
  QPixmap m_currentPixmap;
  bool m_isImageOrPdf = false;
  bool m_lineNumbersVisible = true;
  int m_textSampleLimit = 256 * 1024;
};

} // namespace CommonUi
