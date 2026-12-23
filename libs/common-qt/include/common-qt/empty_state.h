#pragma once

#include <QIcon>
#include <QWidget>

#include <functional>

class QLabel;
class QPushButton;
class QVBoxLayout;

namespace CommonUi {

/// Placeholder shown by lists, tables and dialogs when they have no content:
/// an optional icon, a title, a muted explanation and an optional action
/// button.
///
/// The content is vertically centred by default. Call setContentCentered(false)
/// to pin it to the top, which suits panels that reserve space below a table.
class EmptyState : public QWidget {
  Q_OBJECT
public:
  explicit EmptyState(QWidget *parent = nullptr);

  void setTitle(const QString &title);
  void setMessage(const QString &message);

  /// The icon is hidden until one is set; clearIcon() hides it again.
  void setIcon(const QIcon &icon);
  void clearIcon();

  /// Adds the action button. An empty text removes it.
  void setAction(const QString &text, std::function<void()> handler = {});
  void clearAction();

  /// Alignment of the title and message text. Default: centred.
  void setTextAlignment(Qt::Alignment alignment);
  /// Whether the content is centred vertically within the widget.
  void setContentCentered(bool centered);

  QLabel *titleLabel() const { return m_title; }
  QLabel *messageLabel() const { return m_message; }
  QLabel *iconLabel() const { return m_icon; }
  QPushButton *actionButton() const { return m_action; }

signals:
  void actionTriggered();

private:
  void updateContentVisibility();

  QVBoxLayout *m_layout = nullptr;
  QLabel *m_icon = nullptr;
  QLabel *m_title = nullptr;
  QLabel *m_message = nullptr;
  QPushButton *m_action = nullptr;
  std::function<void()> m_actionHandler;
};

}