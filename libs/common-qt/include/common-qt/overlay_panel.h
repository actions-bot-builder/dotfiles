#pragma once

#include <QString>
#include <QWidget>

class QLabel;
class QVBoxLayout;

namespace CommonUi {

/// Full-window dimmed overlay with a centered panel. Clicking outside or
/// pressing Escape closes it; resizing the parent resizes the overlay.

class OverlayPanel : public QWidget {
  Q_OBJECT
public:
  explicit OverlayPanel(QWidget *parentWindow);

  void showOver(QWidget *content, const QString &headerText = QString());

  /// Shows the panel with the content already installed.
  void showOver(const QString &headerText = QString());

  /// Hides the panel if it is up; returns whether it was showing.
  bool closePopup();

  QWidget *panel() const { return m_panel; }
  QVBoxLayout *panelLayout() const { return m_panelLayout; }
  QLabel *headerLabel() const { return m_header; }
  void setHeaderText(const QString &text);
  QWidget *content() const { return m_content; }

signals:
  void closed();

protected:
  void keyPressEvent(QKeyEvent *event) override;
  void paintEvent(QPaintEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;
  void hideEvent(QHideEvent *event) override;
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  void layoutPanel();

  QWidget *m_parentWindow = nullptr;
  QWidget *m_panel = nullptr;
  QVBoxLayout *m_panelLayout = nullptr;
  QLabel *m_header = nullptr;
  QWidget *m_content = nullptr;
};

}
