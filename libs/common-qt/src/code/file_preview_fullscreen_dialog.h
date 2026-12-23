#pragma once

#include <QDialog>
#include <QString>

class QEvent;
class QKeyEvent;
class QLabel;
class QMouseEvent;
class QObject;
class QPixmap;
class QPlainTextEdit;
class QWheelEvent;
class QWidget;

namespace CommonUi {

class SyntaxHighlighter;

/// Fullscreen viewer used by FilePreviewPane: images fit the screen and PDFs
/// page with the arrow keys, PageUp/PageDown, Space and Home/End.
class FilePreviewFullscreenDialog : public QDialog {
  Q_OBJECT
public:
  explicit FilePreviewFullscreenDialog(QWidget *parent = nullptr);

  void showImage(const QString &imagePath);
  void showImage(const QPixmap &pixmap);
  void showText(const QString &text, const QString &syntaxDefinition);
  void showPdf(const QString &pdfPath);
  void setLineNumbersVisible(bool visible);

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void wheelEvent(QWheelEvent *event) override;

private:
  void loadPdfPage(int page);
  void updatePdfPage(int delta);

  QLabel *m_imageLabel = nullptr;
  QWidget *m_textPage = nullptr;
  QPlainTextEdit *m_textView = nullptr;
#ifdef HAVE_KF6_SYNTAX_HIGHLIGHTING
  SyntaxHighlighter *m_highlighter = nullptr;
#endif
  QLabel *m_pageIndicator = nullptr;
  QString m_currentPath;
  bool m_isPdf = false;
  bool m_isText = false;
  int m_currentPage = 1;
  int m_totalPages = 1;
};

} // namespace CommonUi
