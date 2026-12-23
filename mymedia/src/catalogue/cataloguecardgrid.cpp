#include "catalogue/cataloguecardgrid.h"

#include "catalogue/cataloguecontroller.h"

#include <common-qt/network_image_cache.h>
#include <common-qt/theme.h>

#include <QGridLayout>
#include <QPixmap>
#include <QScrollArea>
#include <QUrl>
#include <QWidget>

void CatalogueCardGrid::configure(QScrollArea *scrollArea, int margin, int spacing) {
  if (!scrollArea) {
    return;
  }
  scrollArea->setWidgetResizable(true);
  auto *container = new QWidget(scrollArea);
  m_container = container;
  m_layout = new QGridLayout(container);
  m_layout->setAlignment(Qt::AlignTop);
  m_layout->setContentsMargins(margin, margin, margin, margin);
  m_layout->setSpacing(spacing);
  for (int column = 0; column < kColumns; ++column) {
    m_layout->setColumnStretch(column, 1);
  }
  scrollArea->setWidget(container);
  // setWidget() re-enables background auto-fill on its content widget, so
  // clear it after the widget is installed to keep the panel background.
  CommonUi::makeFlat(container);
}

void CatalogueCardGrid::clear() {
  if (!m_layout) {
    return;
  }
  while (QLayoutItem *child = m_layout->takeAt(0)) {
    if (child->widget()) {
      child->widget()->deleteLater();
    }
    delete child;
  }
  m_count = 0;
  m_posterTargets.clear();
}

void CatalogueCardGrid::addCard(QWidget *card) {
  if (!m_layout || !card) {
    return;
  }
  m_layout->addWidget(card, m_count / kColumns, m_count % kColumns);
  ++m_count;
}

void CatalogueCardGrid::requestPoster(CatalogueController *catalogue, const QString &url,
                                      std::function<void(const QPixmap &)> applyPoster) {
  if (!m_layout || url.isEmpty() || !applyPoster) {
    return;
  }
  const QString key = CommonUi::NetworkImageCache::normalizeKey(url);
  m_posterTargets[key].append(applyPoster);
  if (!catalogue || !catalogue->artworkCache()) {
    return;
  }
  const QPixmap poster =
      catalogue->artworkCache()->cachedOrRequest(QUrl(url), url, false);
  if (!poster.isNull()) {
    applyPoster(poster);
  }
}

void CatalogueCardGrid::deliverPoster(const QString &url, const QPixmap &poster) {
  const auto targets =
      m_posterTargets.constFind(CommonUi::NetworkImageCache::normalizeKey(url));
  if (targets == m_posterTargets.cend()) {
    return;
  }
  for (const auto &applyPoster : *targets) {
    if (applyPoster) {
      applyPoster(poster);
    }
  }
}
