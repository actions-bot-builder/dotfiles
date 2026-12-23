#include <common-qt/file_preview_pane.h>

#include "file_preview_fullscreen_dialog.h"
#include "file_preview_media.h"

#include <common-qt/async_task.h>
#include <common-qt/async_video_frame_extractor.h>
#include <common-qt/clipboard.h>
#include <common-qt/code_text_edit.h>
#include <common-qt/feedback_button.h>
#include <common-qt/lazy_file_tree_widget.h>
#include <common-qt/shell_actions.h>
#include <common-qt/text_file_codec.h>
#include <common-qt/theme.h>

#ifdef HAVE_KF6_SYNTAX_HIGHLIGHTING
#include <common-qt/syntax_highlighter.h>
#endif

#include <common-qt/widgets.h>

namespace CommonUi {

using namespace FilePreviewMedia;

FilePreviewPane::FilePreviewPane(QWidget *parent) : QFrame(parent) {
  setObjectName(QStringLiteral("filePreviewPane"));
  setMinimumWidth(280);
  // The pane is a panel; its children paint nothing of their own, so the header
  // and the stack need no transparency rules to sit on it.
  setStyleVariant(this, StyleVariant::Panel);
  m_placeholderText = tr("Select a file to preview");

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(8, 8, 8, 8);
  layout->setSpacing(6);

  m_header = new QWidget(this);
  m_header->setObjectName(QStringLiteral("previewHeader"));
  auto *headerLayout = new QHBoxLayout(m_header);
  headerLayout->setContentsMargins(0, 0, 0, 0);

  m_pathLabel = new QLabel(m_header);
  m_pathLabel->setObjectName(QStringLiteral("previewPathLabel"));
  m_pathLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
  setTextStyle(m_pathLabel, TextStyles::Section);
  m_pathLabel->setContentsMargins(scalePx(2), scalePx(2), scalePx(2),
                                  scalePx(2));
  m_pathLabel->installEventFilter(this);
  headerLayout->addWidget(m_pathLabel, 1);

  m_copyButton =
      new FeedbackButton(tr("Copy text"), tr("Copied!"), 1500, m_header);
  m_copyButton->setObjectName(QStringLiteral("previewCopyButton"));
  m_copyButton->setCursor(Qt::PointingHandCursor);
  // A dense control beside the path, not a full-size button.
  setStyleVariant(m_copyButton, StyleVariant::Compact);
  m_copyButton->hide();
  connect(m_copyButton, &QPushButton::clicked, this,
          &FilePreviewPane::copyContents);
  headerLayout->addWidget(m_copyButton);

  layout->addWidget(m_header);

  m_stack = new QStackedWidget(this);
  m_stack->setObjectName(QStringLiteral("previewStack"));

  m_messageLabel = new QLabel(m_placeholderText, m_stack);
  m_messageLabel->setObjectName(QStringLiteral("previewMessage"));
  m_messageLabel->setAlignment(Qt::AlignCenter);
  m_messageLabel->setWordWrap(true);
  setTextStyle(m_messageLabel, {ColorRole::SecondaryText, FontScale::Sm});
  m_stack->addWidget(m_messageLabel);

  m_textView = new CodeTextEdit(m_stack);
  m_textView->setObjectName(QStringLiteral("previewText"));
  m_textView->setReadOnly(true);
  m_textView->setLineWrapMode(QPlainTextEdit::WidgetWidth);
  // No border of its own: the pane's frame is the one rounded rectangle, and a
  // second one inside it would show four more corners.
  CommonUi::makeFlat(m_textView);
  applyCodeFont(m_textView, kCodeFontPixelSize);
  QTextCharFormat defaultFormat;
  defaultFormat.setForeground(themeColor(ColorRole::PrimaryText));
  m_textView->setCurrentCharFormat(defaultFormat);
#ifdef HAVE_KF6_SYNTAX_HIGHLIGHTING
  m_highlighter = new SyntaxHighlighter(m_textView->document());
#else
  m_highlighter = nullptr;
#endif
  m_stack->addWidget(m_textView);

  m_imageScroll = new QScrollArea(m_stack);
  m_imageScroll->setObjectName(QStringLiteral("previewImageScroll"));
  m_imageScroll->setWidgetResizable(true);
  CommonUi::makeFlat(m_imageScroll);
  m_imageLabel = new QLabel(m_imageScroll);
  m_imageLabel->setObjectName(QStringLiteral("previewImage"));
  m_imageLabel->setAlignment(Qt::AlignCenter);
  m_imageLabel->setCursor(Qt::PointingHandCursor);
  m_imageLabel->setToolTip(tr("Click to expand fullscreen"));
  m_imageLabel->installEventFilter(this);
  m_imageScroll->setWidget(m_imageLabel);
  m_imageScroll->viewport()->installEventFilter(this);
  m_stack->addWidget(m_imageScroll);

  m_directoryTree = new LazyFileTreeWidget(m_stack);
  m_directoryTree->setObjectName(QStringLiteral("previewDirectoryTree"));
  m_directoryTree->setSingleClickExpands(true);
  m_directoryTree->setFileDeletionEnabled(false);
  m_directoryTree->setSizesVisible(true);
  // Borderless like the text view, so the pane frame stays the only rounded
  // rectangle around the tree.
  CommonUi::makeFlat(m_directoryTree);
  setTextStyle(m_directoryTree, {ColorRole::PrimaryText, FontScale::Sm});
  connect(m_directoryTree, &LazyFileTreeWidget::fileActivated, this,
          [](const QString &path) { ShellActions::openFile(path); });
  m_stack->addWidget(m_directoryTree);

  layout->addWidget(m_stack, 1);

  clear();
}

FilePreviewPane::~FilePreviewPane() {
  if (m_videoExtractor) {
    m_videoExtractor->cancel();
  }
}

QPushButton *FilePreviewPane::copyButton() const { return m_copyButton; }

void FilePreviewPane::setPlaceholderText(const QString &text) {
  m_placeholderText = text;
  if (m_stack->currentWidget() == m_messageLabel && m_currentPath.isEmpty()) {
    m_messageLabel->setText(text);
  }
}

void FilePreviewPane::setAudioPreviewFactory(AudioPreviewFactory factory) {
  if (m_audioWidget) {
    stopAudioPreview();
    m_stack->removeWidget(m_audioWidget);
    m_audioWidget->deleteLater();
    m_audioWidget = nullptr;
    m_showAudio = {};
    m_stopAudio = {};
  }
  m_audioPreviewFactory = std::move(factory);
}

void FilePreviewPane::setLineNumbersVisible(bool visible) {
  m_lineNumbersVisible = visible;
  if (auto *editor = qobject_cast<CodeTextEdit *>(m_textView)) {
    editor->setLineNumbersVisible(visible);
  }
}

void FilePreviewPane::setHeaderVisible(bool visible) {
  m_header->setVisible(visible);
}

bool FilePreviewPane::headerVisible() const { return !m_header->isHidden(); }

void FilePreviewPane::setTextSampleLimit(int bytes) {
  m_textSampleLimit = qMax(0, bytes);
}

void FilePreviewPane::clear() {
  if (m_videoExtractor) {
    m_videoExtractor->cancel();
  }
  stopAudioPreview();
  m_currentPath.clear();
  m_currentPixmap = QPixmap();
  m_textSyntaxDefinition.clear();
  m_isImageOrPdf = false;
  m_pathLabel->clear();
  m_imageLabel->clear();
  applyImageCanvas(m_imageLabel, QColor());
  resetCopyButton();
  m_copyButton->hide();
  m_messageLabel->setText(m_placeholderText);
  m_stack->setCurrentWidget(m_messageLabel);
}

void FilePreviewPane::resetCopyButton() {
  if (m_copyButton) {
    m_copyButton->reset();
    m_copyButton->setToolTip(QString());
  }
}

void FilePreviewPane::stopAudioPreview() {
  if (m_stopAudio) {
    m_stopAudio();
  }
}

void FilePreviewPane::showFile(const QString &filePath) {
  if (m_videoExtractor) {
    m_videoExtractor->cancel();
  }
  m_currentPath = filePath;
  m_currentPixmap = QPixmap();
  m_imageLabel->clear();
  applyImageCanvas(m_imageLabel, QColor());
  m_pathLabel->setText(QFileInfo(filePath).fileName());
  m_pathLabel->setToolTip(filePath);
  resetCopyButton();

  const QString suffix = QFileInfo(filePath).suffix().toLower();
  if (suffix == QStringLiteral("pdf")) {
    showPdfPreview(filePath);
  } else if (canPreviewAsImage(filePath)) {
    showImagePreview(filePath);
  } else if (isVideoFile(filePath) &&
             (!sharesVideoAndTextName(filePath) || !isTextFile(filePath))) {
    // A video suffix alone is not enough: .ts and .mts also name TypeScript
    // sources, so only their bytes can choose between video and text.
    showVideoPreview(filePath);
  } else if (isAudioFile(filePath)) {
    showAudio(filePath);
  } else {
    showTextPreview(filePath);
  }
}

void FilePreviewPane::showAudio(const QString &filePath, qint64 durationMs) {
  if (m_videoExtractor) {
    m_videoExtractor->cancel();
  }
  m_currentPath = filePath;
  m_currentPixmap = QPixmap();
  m_isImageOrPdf = false;
  m_copyButton->hide();
  m_pathLabel->setText(QFileInfo(filePath).fileName());
  m_pathLabel->setToolTip(filePath);
  resetCopyButton();
  if (!m_audioWidget && m_audioPreviewFactory) {
    FilePreviewAudioBinding binding = m_audioPreviewFactory(m_stack);
    if (binding.widget && binding.showAudio && binding.stop) {
      m_audioWidget = binding.widget;
      m_showAudio = std::move(binding.showAudio);
      m_stopAudio = std::move(binding.stop);
      m_audioWidget->setObjectName(QStringLiteral("previewAudioPanel"));
      m_stack->addWidget(m_audioWidget);
    } else if (binding.widget) {
      binding.widget->deleteLater();
    }
  }
  if (!m_audioWidget || !m_showAudio) {
    m_messageLabel->setText(tr("Audio preview is not enabled in this build."));
    m_stack->setCurrentWidget(m_messageLabel);
    return;
  }
  m_showAudio(filePath, durationMs);
  m_stack->setCurrentWidget(m_audioWidget);
}

void FilePreviewPane::showDirectory(const QString &path) {
  if (m_videoExtractor) {
    m_videoExtractor->cancel();
  }
  stopAudioPreview();
  m_currentPath = path;
  m_currentPixmap = QPixmap();
  m_isImageOrPdf = false;
  m_imageLabel->clear();
  applyImageCanvas(m_imageLabel, QColor());
  m_pathLabel->setText(QFileInfo(path).fileName());
  m_pathLabel->setToolTip(path);
  resetCopyButton();
  m_copyButton->hide();

  if (QFileInfo(path).isDir()) {
    m_directoryTree->setRootPath(path);
    m_stack->setCurrentWidget(m_directoryTree);
    return;
  }

  m_messageLabel->setText(tr("Folder:\n%1").arg(path));
  m_stack->setCurrentWidget(m_messageLabel);
}

void FilePreviewPane::showMessage(const QString &message) {
  if (m_videoExtractor) {
    m_videoExtractor->cancel();
  }
  stopAudioPreview();
  m_isImageOrPdf = false;
  m_copyButton->hide();
  m_messageLabel->setText(message);
  m_stack->setCurrentWidget(m_messageLabel);
}

void FilePreviewPane::showText(const QString &text,
                               const QString &syntaxDefinition) {
  if (m_videoExtractor) {
    m_videoExtractor->cancel();
  }
  stopAudioPreview();
  m_currentPath.clear();
  m_pathLabel->clear();
  m_pathLabel->setToolTip(QString());
  resetCopyButton();
  applyText(text, syntaxDefinition);
}

void FilePreviewPane::applyText(const QString &text,
                                const QString &syntaxDefinition,
                                const QString &filePath) {
  m_isImageOrPdf = false;
  m_currentPixmap = QPixmap();
  m_textView->setPlainText(text);
  m_textSyntaxDefinition.clear();
#ifdef HAVE_KF6_SYNTAX_HIGHLIGHTING
  if (m_highlighter) {
    if (!syntaxDefinition.isEmpty()) {
      m_highlighter->setDefinitionName(syntaxDefinition);
      m_highlighter->rehighlight();
    } else if (!filePath.isEmpty()) {
      // The repository knows every file-name language, not just the handful
      // the content heuristics can guess, so a .ts buffer highlights as
      // TypeScript even when its first lines do not look like a script.
      m_highlighter->setDefinitionForFile(filePath, text);
    } else {
      m_highlighter->setText(text);
    }
    m_textSyntaxDefinition = m_highlighter->definition().name();
  }
#else
  Q_UNUSED(syntaxDefinition);
  Q_UNUSED(filePath);
#endif
  m_copyButton->show();
  m_stack->setCurrentWidget(m_textView);
}

void FilePreviewPane::showImage(const QPixmap &pixmap) {
  if (m_videoExtractor) {
    m_videoExtractor->cancel();
  }
  stopAudioPreview();
  m_isImageOrPdf = true;
  m_currentPixmap = pixmap;
  m_copyButton->hide();
  applyImageCanvas(m_imageLabel, QColor());
  m_stack->setCurrentWidget(m_imageScroll);
  updateImageDisplay();
}

void FilePreviewPane::showPdfPreview(const QString &path) {
  m_isImageOrPdf = true;
  m_copyButton->hide();
  m_currentPixmap = QPixmap();
  m_imageLabel->clear();
  applyImageCanvas(m_imageLabel, QColor());
  m_messageLabel->setText(tr("Loading PDF preview…"));
  m_stack->setCurrentWidget(m_messageLabel);

  AsyncTask<QImage>::run(
      this, [path](const auto &) { return renderPdfPage(path, 1, 1024); },
      [this, path](const QImage &image) {
        if (m_currentPath != path) {
          return;
        }
        if (image.isNull()) {
          showMessage(tr("Could not render PDF preview"));
          return;
        }
        m_currentPixmap = QPixmap::fromImage(image);
        m_stack->setCurrentWidget(m_imageScroll);
        updateImageDisplay();
      });
}

void FilePreviewPane::showVideoPreview(const QString &path) {
  m_isImageOrPdf = true;
  m_copyButton->hide();
  m_currentPixmap = QPixmap();
  m_imageLabel->clear();
  applyImageCanvas(m_imageLabel, QColor());
  m_messageLabel->setText(tr("Loading video preview…"));
  m_stack->setCurrentWidget(m_messageLabel);

  if (!m_videoExtractor) {
    m_videoExtractor = new AsyncVideoFrameExtractor(this);
    connect(m_videoExtractor, &AsyncVideoFrameExtractor::frameReady, this,
            [this](const QString &filePath, double, const QImage &image) {
              if (m_currentPath != filePath) {
                return;
              }
              if (image.isNull()) {
                showMessage(tr("Could not load video preview"));
                return;
              }
              m_currentPixmap = QPixmap::fromImage(image);
              m_stack->setCurrentWidget(m_imageScroll);
              updateImageDisplay();
            });
  }

  m_videoExtractor->extractFrame(path, 5.0, 1024);
}

void FilePreviewPane::showImagePreview(const QString &path) {
  m_isImageOrPdf = true;
  m_copyButton->hide();
  m_currentPixmap = QPixmap();
  m_imageLabel->clear();
  applyImageCanvas(m_imageLabel, QColor());
  m_messageLabel->setText(tr("Loading image…"));
  m_stack->setCurrentWidget(m_messageLabel);

  AsyncTask<QImage>::run(
      this,
      [path](const auto &) {
        return readImageForDisplay(path, QSize(2048, 2048));
      },
      [this, path](const QImage &image) {
        if (m_currentPath != path) {
          return;
        }
        if (image.isNull()) {
          showMessage(tr("Could not load image"));
          return;
        }
        m_currentPixmap = QPixmap::fromImage(image);
        applyImageCanvas(m_imageLabel, imageCanvasColour(path, image));
        m_stack->setCurrentWidget(m_imageScroll);
        updateImageDisplay();
      });
}

void FilePreviewPane::showTextPreview(const QString &path) {
  m_isImageOrPdf = false;
  applyImageCanvas(m_imageLabel, QColor());
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    m_copyButton->hide();
    showMessage(tr("Cannot read file"));
    return;
  }

  const QByteArray sample = file.read(m_textSampleLimit);
  if (sample.contains('\0')) {
    m_copyButton->hide();
    showMessage(tr("Binary file preview is not supported"));
    return;
  }

  // Same decoding as the diff and content views, so a Latin-1 or UTF-16 file
  // previews as its text instead of replacement characters. The path lets the
  // highlighter use the file-name language instead of guessing from the first
  // sample.
  applyText(TextFileCodec::displayText(sample), QString(), path);
}

void FilePreviewPane::updateImageDisplay() {
  if (m_currentPixmap.isNull()) {
    m_imageLabel->clear();
    return;
  }

  QSize available = m_imageScroll->viewport()->size();
  available -= QSize(8, 8);
  if (available.width() <= 10 || available.height() <= 10) {
    return;
  }

  m_imageLabel->setPixmap(m_currentPixmap.scaled(available, Qt::KeepAspectRatio,
                                                 Qt::SmoothTransformation));
}

void FilePreviewPane::resizeEvent(QResizeEvent *event) {
  QFrame::resizeEvent(event);
  if (m_isImageOrPdf && !m_currentPixmap.isNull()) {
    updateImageDisplay();
  }
}

void FilePreviewPane::openFullscreen(const QString &overrideText,
                                     const QString &syntaxDefinition) {
  auto *dialog = new FilePreviewFullscreenDialog(this);
  dialog->setLineNumbersVisible(m_lineNumbersVisible);

  if (m_isImageOrPdf) {
    if (!m_currentPath.isEmpty() &&
        QFileInfo(m_currentPath).suffix().toLower() == QStringLiteral("pdf")) {
      dialog->showPdf(m_currentPath);
    } else if (!m_currentPath.isEmpty() && !isVideoFile(m_currentPath)) {
      dialog->showImage(m_currentPath);
    } else if (!m_currentPixmap.isNull()) {
      dialog->showImage(m_currentPixmap);
    } else {
      dialog->deleteLater();
      return;
    }
  } else {
    const QString text =
        overrideText.isEmpty() ? m_textView->toPlainText() : overrideText;
    if (text.isEmpty()) {
      dialog->deleteLater();
      return;
    }
    // Reuse the file-name language only when the dialog shows the pane's own
    // buffer. An override is a different text, so let it auto-detect unless
    // the caller named a definition.
    const QString definition =
        !syntaxDefinition.isEmpty()
            ? syntaxDefinition
            : (overrideText.isEmpty() ? m_textSyntaxDefinition : QString());
    dialog->showText(text, definition);
  }

  emit openFullscreenRequested();
}

bool FilePreviewPane::eventFilter(QObject *watched, QEvent *event) {
  if (watched == m_pathLabel) {
    if (event->type() == QEvent::ShortcutOverride) {
      auto *keyEvent = static_cast<QKeyEvent *>(event);
      if (keyEvent->matches(QKeySequence::Copy) &&
          m_pathLabel->hasSelectedText()) {
        event->accept();
        return true;
      }
    } else if (event->type() == QEvent::KeyPress) {
      auto *keyEvent = static_cast<QKeyEvent *>(event);
      if (keyEvent->matches(QKeySequence::Copy) &&
          m_pathLabel->hasSelectedText()) {
        Clipboard::copyText(m_pathLabel->selectedText());
        event->accept();
        return true;
      }
    }
  }
  if (watched == m_imageScroll->viewport() && event->type() == QEvent::Resize) {
    if (m_isImageOrPdf && !m_currentPixmap.isNull()) {
      updateImageDisplay();
    }
  }
  if ((watched == m_imageLabel || watched == m_imageScroll->viewport()) &&
      event->type() == QEvent::MouseButtonRelease) {
    auto *mouseEvent = static_cast<QMouseEvent *>(event);
    if (mouseEvent->button() == Qt::LeftButton) {
      openFullscreen();
      return true;
    }
  }
  return QFrame::eventFilter(watched, event);
}

void FilePreviewPane::copyContents() {
  QString text;
  if (m_currentPath.isEmpty()) {
    text = m_textView->toPlainText();
  } else {
    QFile file(m_currentPath);
    if (!file.open(QIODevice::ReadOnly)) {
      reportCopyFailure(tr("Cannot read %1").arg(m_currentPath));
      return;
    }
    const qint64 limit = qMax(0, m_textSampleLimit);
    if (file.size() > limit) {
      reportCopyFailure(tr("File exceeds the %1 byte copy limit").arg(limit));
      return;
    }
    const QByteArray bytes = file.read(limit + 1);
    if (file.error() != QFileDevice::NoError || bytes.size() > limit ||
        !file.atEnd()) {
      reportCopyFailure(tr("File exceeds the %1 byte copy limit").arg(limit));
      return;
    }
    text = TextFileCodec::displayText(bytes);
  }

  if (!Clipboard::copyText(text, QStringLiteral("text/plain;charset=utf-8"),
                           Clipboard::CopyMode::Synchronous)) {
    reportCopyFailure(tr("Clipboard copy failed"));
  }
}

void FilePreviewPane::reportCopyFailure(const QString &reason) {
  m_copyButton->showFeedback(tr("Copy failed"), 1500);
  m_copyButton->setToolTip(reason);
}

} // namespace CommonUi
