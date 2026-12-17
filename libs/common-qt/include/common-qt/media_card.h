#pragma once

#include <QFrame>
#include <QMargins>
#include <QString>

class QLabel;
class QPixmap;
class QVBoxLayout;

namespace CommonUi {

class MediaHeaderPanel;

/// Poster-card shell: the shared card surface with a poster above a
/// caller-filled content column. Subclasses add the title, metadata and
/// actions that belong to their catalogue.
class MediaCard : public QFrame {
  Q_OBJECT
public:
  explicit MediaCard(QWidget *parent = nullptr);
  MediaCard(const QMargins &contentMargins, int contentSpacing,
            const QString &posterPlaceholder, QWidget *parent = nullptr);

  QVBoxLayout *contentLayout() const { return m_contentLayout; }
  QLabel *posterLabel() const;
  void setPoster(const QPixmap &pixmap);

  /// Artwork box for cards that are not the catalogue's default 266x188.
  void setPosterHeight(int height);
  void setPosterFixedWidth(int width);

private:
  QVBoxLayout *m_contentLayout = nullptr;
  MediaHeaderPanel *m_headerPanel = nullptr;
};

} // namespace CommonUi
