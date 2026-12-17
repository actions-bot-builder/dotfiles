#pragma once

#include <QFrame>
#include <QPixmap>
#include <QString>

class QLabel;
class QPlainTextEdit;

namespace CommonUi {

/// Media header panel.
class MediaHeaderPanel : public QFrame {
  Q_OBJECT
public:
  enum class Layout {
    /// Poster on the left, synopsis on the right (details and import dialogs).
    PosterBesideSynopsis,
    /// Poster above the synopsis (cards and narrow panes).
    PosterAboveSynopsis
  };

  explicit MediaHeaderPanel(Layout layout = Layout::PosterBesideSynopsis,
                            QWidget *parent = nullptr);

  /// Height every poster is fitted to. Defaults to 266.
  void setPosterHeight(int height);
  int posterHeight() const { return m_posterHeight; }

  /// Width bounds for the scaled artwork. A fixed width wins over the bounds.
  void setPosterMinimumWidth(int width);
  void setPosterMaximumWidth(int width);

  /// Fixed artwork width; 0 restores the aspect-ratio width.
  void setPosterFixedWidth(int width);
  int posterFixedWidth() const { return m_posterFixedWidth; }

  void setPosterAlignment(Qt::Alignment alignment);

  /// Text shown while no poster is loaded. Defaults to "[No artwork]".
  void setPosterPlaceholder(const QString &text);

  /// Fits `pixmap` to the poster box. A null pixmap clears the artwork.
  void setPoster(const QPixmap &pixmap);
  void clearPoster();
  QPixmap posterPixmap() const;
  QLabel *posterLabel() const { return m_posterLabel; }

  void setSynopsisVisible(bool visible);
  bool isSynopsisVisible() const;
  void setSynopsis(const QString &text);
  void clearSynopsis();
  void setSynopsisHeight(int height);
  QPlainTextEdit *synopsisEdit() const { return m_synopsisEdit; }

  /// Percentage score drawn in the badge; 0..100. A non-positive value hides
  /// the badge.
  void setScore(int percent);
  void clearScore();
  QLabel *scoreBadge() const { return m_scoreBadge; }

signals:
  void posterClicked();

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  void updatePosterWidth();
  void positionScoreBadge();

  QLabel *m_posterLabel = nullptr;
  QPlainTextEdit *m_synopsisEdit = nullptr;
  QLabel *m_scoreBadge = nullptr;
  Layout m_layout = Layout::PosterBesideSynopsis;
  QString m_posterPlaceholder = QStringLiteral("[No artwork]");
  int m_posterHeight = 266;
  int m_posterMinimumWidth = 120;
  int m_posterMaximumWidth = 0;
  int m_posterFixedWidth = 0;
};

}