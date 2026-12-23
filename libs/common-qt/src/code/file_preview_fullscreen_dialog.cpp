#include "file_preview_fullscreen_dialog.h"

#include "file_preview_media.h"

#include <common-qt/async_task.h>
#include <common-qt/code_text_edit.h>
#include <common-qt/theme.h>

#ifdef HAVE_KF6_SYNTAX_HIGHLIGHTING
#include <common-qt/syntax_highlighter.h>
#endif

#include <QCursor>
#include <QDialog>
#include <QFrame>
#include <QGuiApplication>
#include <QImage>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QScreen>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace CommonUi {

using namespace FilePreviewMedia;

FilePreviewFullscreenDialog::FilePreviewFullscreenDialog(QWidget *parent)
    : QDialog(parent, Qt::Window | Qt::FramelessWindowHint) {
  setAttribute(Qt::WA_DeleteOnClose);
  // A fullscreen preview is a surface, not a window: the fill is the dialog's
  // own palette, so the artwork or the page sits on @surface.
  QPalette surface = palette();
  surface.setColor(QPalette::Window, themeColor(ColorRole::Surface));
  setPalette(surface);
  setAutoFillBackground(true);

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);

  m_imageLabel = new QLabel(this);
  m_imageLabel->setAlignment(Qt::AlignCenter);
  layout->addWidget(m_imageLabel, 1);

  m_textPage = new QWidget(this);
  m_textPage->setObjectName(QStringLiteral("fullscreenTextPage"));
  // The page of text is a panel: @surface, a hairline and the small radius.
  setStyleVariant(m_textPage, StyleVariant::Panel);
  auto *pageLayout = new QVBoxLayout(m_textPage);
  pageLayout->setContentsMargins(0, 0, 0, 0);

  m_textView = new CodeTextEdit(m_textPage);
  m_textView->setObjectName(QStringLiteral("fullscreenText"));
  m_textView->setReadOnly(true);
  m_textView->setLineWrapMode(QPlainTextEdit::WidgetWidth);
  m_textView->setFrameShape(QFrame::NoFrame);
  CommonUi::makeFlat(m_textView);
  applyCodeFont(m_textView, kCodeFontPixelSize);
  // The sheet's `padding: @space-24`: air between the page's edge and the text.
  m_textView->document()->setDocumentMargin(scalePx(24));
  m_textView->installEventFilter(this);
  pageLayout->addWidget(m_textView);
  layout->addWidget(m_textPage, 1, Qt::AlignCenter);
  m_textPage->hide();

  m_pageIndicator = new QLabel(this);
  m_pageIndicator->setAlignment(Qt::AlignCenter);
  // A black pill over the artwork, always in the same ink whatever the theme:
  // it is a scrim over an image, not a surface of the page.
  setInstanceColors(m_pageIndicator, QColor(0, 0, 0, 191), QColor(), themeColor(ColorRole::TextOnAccent));
  setInstanceRadius(m_pageIndicator, -1);
  setTextStyle(m_pageIndicator, {ColorRole::PrimaryText, FontScale::Base, true});
  m_pageIndicator->setContentsMargins(scalePx(16), scalePx(4), scalePx(16), scalePx(4));
  m_pageIndicator->hide();
  layout->addWidget(m_pageIndicator, 0, Qt::AlignHCenter | Qt::AlignBottom);
}

void FilePreviewFullscreenDialog::showImage(const QString &imagePath) {
  m_currentPath = imagePath;
  m_isPdf = false;
  m_isText = false;
  m_pageIndicator->hide();
  m_imageLabel->clear();
  applyImageCanvas(m_imageLabel, QColor());
  m_textPage->hide();
  m_imageLabel->show();

  const QSize avail = availableScreenSize();
  AsyncTask<QImage>::run(
      this, [imagePath, avail](const auto &) { return readImageForDisplay(imagePath, avail); },
      [this, imagePath, avail](const QImage &image) {
        if (m_currentPath != imagePath || image.isNull()) {
          return;
        }
        applyImageCanvas(m_imageLabel, imageCanvasColour(imagePath, image));
        const QPixmap pixmap = QPixmap::fromImage(image);
        const QSize target = pixmap.size().boundedTo(avail);
        m_imageLabel->setPixmap(
            pixmap.scaled(target, Qt::KeepAspectRatio, Qt::SmoothTransformation));
      });
  showFullScreen();
}

void FilePreviewFullscreenDialog::showImage(const QPixmap &pixmap) {
  m_currentPath.clear();
  m_isPdf = false;
  m_isText = false;
  m_pageIndicator->hide();
  m_textPage->hide();
  applyImageCanvas(m_imageLabel, QColor());
  m_imageLabel->show();
  if (pixmap.isNull()) {
    m_imageLabel->clear();
    return;
  }

  const QSize target = pixmap.size().boundedTo(availableScreenSize());
  m_imageLabel->setPixmap(pixmap.scaled(target, Qt::KeepAspectRatio, Qt::SmoothTransformation));
  showFullScreen();
}

void FilePreviewFullscreenDialog::setLineNumbersVisible(bool visible) {
  if (auto *editor = qobject_cast<CodeTextEdit *>(m_textView)) {
    editor->setLineNumbersVisible(visible);
  }
}

void FilePreviewFullscreenDialog::showText(const QString &text, const QString &syntaxDefinition) {
  m_currentPath.clear();
  m_isPdf = false;
  m_isText = true;
  m_pageIndicator->hide();
  m_imageLabel->clear();
  m_imageLabel->hide();
  m_textPage->show();

  m_textView->setPlainText(text);
#ifdef HAVE_KF6_SYNTAX_HIGHLIGHTING
  if (!m_highlighter) {
    m_highlighter = new SyntaxHighlighter(m_textView->document());
  }
  if (!syntaxDefinition.isEmpty()) {
    m_highlighter->setDefinitionName(syntaxDefinition);
    m_highlighter->rehighlight();
  } else {
    m_highlighter->setText(text);
  }
#else
  Q_UNUSED(syntaxDefinition);
#endif

  const QScreen *screen = QGuiApplication::screenAt(QCursor::pos());
  if (!screen) {
    screen = QGuiApplication::primaryScreen();
  }
  const QSize screenSize = screen ? screen->availableGeometry().size() : QSize(1920, 1080);
  constexpr double kA4Ratio = 1.4142135623730951; // height / width
  int pageHeight = std::max(240, screenSize.height() - 100);
  int pageWidth = std::max(180, static_cast<int>(std::lround(pageHeight / kA4Ratio)));
  if (pageWidth > screenSize.width() - 100) {
    pageWidth = std::max(180, screenSize.width() - 100);
    pageHeight = static_cast<int>(std::lround(pageWidth * kA4Ratio));
  }
  m_textPage->setFixedSize(pageWidth, pageHeight);

  showFullScreen();
  m_textView->setFocus();
}

void FilePreviewFullscreenDialog::showPdf(const QString &pdfPath) {
  m_currentPath = pdfPath;
  m_isPdf = true;
  m_isText = false;
  m_currentPage = 1;
  m_totalPages = 1;
  m_imageLabel->show();
  applyImageCanvas(m_imageLabel, QColor());
  m_textPage->hide();
  m_imageLabel->clear();
  m_pageIndicator->setText(QStringLiteral("Loading PDF…"));
  m_pageIndicator->show();
  showFullScreen();

  AsyncTask<int>::run(
      this, [pdfPath](const auto &) { return pdfPageCount(pdfPath); },
      [this, pdfPath](int pages) {
        if (m_currentPath != pdfPath) {
          return;
        }
        m_totalPages = std::max(1, pages);
        loadPdfPage(1);
      });
}

void FilePreviewFullscreenDialog::loadPdfPage(int page) {
  m_currentPage = std::clamp(page, 1, m_totalPages);
  m_pageIndicator->setText(QStringLiteral("Page %1 of %2").arg(m_currentPage).arg(m_totalPages));

  const QSize avail = availableScreenSize();
  const int targetDim = std::max(1200, std::max(avail.width(), avail.height()));
  const int requestedPage = m_currentPage;
  const QString currentPath = m_currentPath;

  AsyncTask<QImage>::run(
      this,
      [currentPath, requestedPage, targetDim](const auto &) {
        return renderPdfPage(currentPath, requestedPage, targetDim);
      },
      [this, currentPath, requestedPage, avail](const QImage &image) {
        if (m_currentPath != currentPath || m_currentPage != requestedPage || image.isNull()) {
          return;
        }
        const QPixmap pixmap = QPixmap::fromImage(image);
        m_imageLabel->setPixmap(
            pixmap.scaled(avail, Qt::KeepAspectRatio, Qt::SmoothTransformation));
      });
}

void FilePreviewFullscreenDialog::updatePdfPage(int delta) {
  if (!m_isPdf || m_totalPages <= 1) {
    return;
  }
  const int target = std::clamp(m_currentPage + delta, 1, m_totalPages);
  if (target != m_currentPage) {
    loadPdfPage(target);
  }
}

void FilePreviewFullscreenDialog::keyPressEvent(QKeyEvent *event) {
  switch (event->key()) {
  case Qt::Key_Escape:
  case Qt::Key_Q:
    close();
    return;
  case Qt::Key_Space:
    if (m_isPdf) {
      updatePdfPage(1);
    } else {
      close();
    }
    return;
  case Qt::Key_Down:
  case Qt::Key_PageDown:
  case Qt::Key_Right:
  case Qt::Key_J:
    updatePdfPage(1);
    return;
  case Qt::Key_Up:
  case Qt::Key_PageUp:
  case Qt::Key_Left:
  case Qt::Key_K:
    updatePdfPage(-1);
    return;
  case Qt::Key_Home:
    loadPdfPage(1);
    return;
  case Qt::Key_End:
    loadPdfPage(m_totalPages);
    return;
  default:
    break;
  }
  QDialog::keyPressEvent(event);
}

void FilePreviewFullscreenDialog::mousePressEvent(QMouseEvent *event) {
  // Clicking a text page must start a selection, not dismiss the viewer.
  if (!m_isText) {
    close();
    event->accept();
    return;
  }
  QDialog::mousePressEvent(event);
}

bool FilePreviewFullscreenDialog::eventFilter(QObject *watched, QEvent *event) {
  if (watched == m_textView && event->type() == QEvent::KeyPress) {
    auto *key = static_cast<QKeyEvent *>(event);
    if (key->key() == Qt::Key_Space || key->key() == Qt::Key_Escape || key->key() == Qt::Key_Q) {
      close();
      return true;
    }
  }
  return QDialog::eventFilter(watched, event);
}

void FilePreviewFullscreenDialog::wheelEvent(QWheelEvent *event) {
  if (m_isPdf) {
    const int dy = event->angleDelta().y();
    if (dy < 0) {
      updatePdfPage(1);
    } else if (dy > 0) {
      updatePdfPage(-1);
    }
    event->accept();
    return;
  }
  QDialog::wheelEvent(event);
}

} // namespace CommonUi

