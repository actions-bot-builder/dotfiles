#pragma once

#include <QHash>
#include <QList>
#include <QString>

#include <functional>

class QGridLayout;
class QPixmap;
class QScrollArea;
class QWidget;
class CatalogueController;

/// Ownership-free helper for the four-column catalogue dialogs: configures the
/// scroll area/grid, assigns card positions, and routes normalized poster URLs
/// back to live cards.
class CatalogueCardGrid {
public:
  static constexpr int kColumns = 4;

  void configure(QScrollArea *scrollArea, int margin, int spacing);
  QWidget *container() const { return m_container; }
  void clear();
  void addCard(QWidget *card);
  void requestPoster(CatalogueController *catalogue, const QString &url,
                     std::function<void(const QPixmap &)> applyPoster);
  void deliverPoster(const QString &url, const QPixmap &poster);

private:
  QWidget *m_container = nullptr;
  QGridLayout *m_layout = nullptr;
  int m_count = 0;
  QHash<QString, QList<std::function<void(const QPixmap &)>>> m_posterTargets;
};
