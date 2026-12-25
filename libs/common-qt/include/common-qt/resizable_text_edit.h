#pragma once

#include <QFrame>
#include <QLabel>
#include <QPlainTextEdit>
#include <QStringList>
#include <QVBoxLayout>

namespace CommonUi {

class ResizeGripHandle : public QWidget {
  Q_OBJECT
public:
  explicit ResizeGripHandle(QWidget *parent = nullptr);

signals:
  void dragStarted(int editorHeight);
  void heightRequested(int height);

protected:
  void paintEvent(QPaintEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void mouseMoveEvent(QMouseEvent *event) override;
  void mouseReleaseEvent(QMouseEvent *event) override;

private:
  int m_dragStartY = 0;
  int m_dragStartHeight = 0;
  bool m_dragging = false;
};

class ResizableTextEdit : public QFrame {
  Q_OBJECT
public:
  explicit ResizableTextEdit(QWidget *parent = nullptr);
  explicit ResizableTextEdit(const QString &title, const QString &hint = QString(),
                             QWidget *parent = nullptr);

  QPlainTextEdit *editor() const { return m_editor; }
  void setTitle(const QString &title);
  void setHint(const QString &hint);
  void setPlaceholderText(const QString &placeholder);

  QStringList items() const;
  void setItems(const QStringList &items);

  QString text() const;
  void setText(const QString &text);

  int editorHeight() const;
  void setEditorHeight(int height);

  /// When true the editor takes the parent layout's leftover vertical space
  /// instead of keeping the fixed height from setEditorHeight(). The drag
  /// handle then adjusts the editor's minimum height.
  void setEditorExpands(bool expands);
  bool editorExpands() const { return m_editorExpands; }

  /// Resizes the containing window by the same amount as the editor during
  /// a grip drag. Disabled by default.
  void setResizeWindowWithEditor(bool enabled);
  bool resizeWindowWithEditor() const { return m_resizeWindowWithEditor; }
  void setResizeGripVisible(bool visible);

signals:
  void textChanged();
  void editorResizeDeltaRequested(int delta);

private:
  void initUi(const QString &title, const QString &hint);

  QLabel *m_titleLabel = nullptr;
  QLabel *m_hintLabel = nullptr;
  QPlainTextEdit *m_editor = nullptr;
  ResizeGripHandle *m_gripHandle = nullptr;
  bool m_editorExpands = false;
  bool m_resizeWindowWithEditor = false;
  int m_dragStartEditorHeight = 0;
  int m_dragStartEditorMinimumHeight = 0;
  int m_lastRequestedEditorHeight = 0;
  int m_dragStartWindowHeight = 0;
  int m_dragStartWindowMinimumHeight = 0;
};

}
