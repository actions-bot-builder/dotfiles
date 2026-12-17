#pragma once

#include <QWidget>

class QLabel;
class QLineEdit;
class QStackedLayout;

namespace CommonUi {

/// A label that turns into a line edit on demand: Enter commits, Escape
/// cancels, losing focus commits.
class InlineLabelEdit : public QWidget {
  Q_OBJECT
public:
  explicit InlineLabelEdit(QWidget *parent = nullptr);

  void setText(const QString &text);
  QString text() const;

  void setPlaceholderText(const QString &text);
  bool isEditing() const;

  QLabel *label() const { return m_label; }
  QLineEdit *editor() const { return m_editor; }

  QSize sizeHint() const override;
  QSize minimumSizeHint() const override;

public slots:
  void beginEdit();
  void commit();
  void cancel();

signals:
  void editStarted();
  void editFinished(const QString &text);
  void cancelled();

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  void showLabel();

  QStackedLayout *m_stack = nullptr;
  QLabel *m_label = nullptr;
  QLineEdit *m_editor = nullptr;
  /// Hiding the focused editor sends FocusOut; this keeps that event from
  /// being read as a commit while commit()/cancel() are already running.
  bool m_switching = false;
};

}