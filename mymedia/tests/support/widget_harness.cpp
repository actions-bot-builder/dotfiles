#include "support/widget_harness.h"

#include "media/playback/foldermanager.h"
#include "watchlist/view/itemdetailswidget.h"
#include "support/test_support.h"

#include <QListView>
#include <QTableWidget>
#include <QUrl>

WidgetHarness::WidgetHarness(const std::function<void(Config &)> &configure, QWidget *parent,
                             bool useStartupView)
    : config(makeConfig(tempDir, configure)), api(),
      ownedClient(std::make_unique<WatchlistClient>(config)),
      ownedServices(std::make_unique<WatchlistServices>(ownedClient.get(), &api)),
      widget(this->config, ownedServices.get(), parent, nullptr, nullptr,
             FolderManager::existingFoldersFromDisk()),
      client(ownedClient.get()) {
  TestSupport::clearWatchOrders();
  api.setWatchlistClient(client);
  list = widget.findChild<QListView *>("watchlistItems");
  model = qobject_cast<WatchlistModel *>(list ? list->model() : nullptr);
  widget.setSortByRecentlyWatched(useStartupView);
}

Config WidgetHarness::makeConfig(const QTemporaryDir &tempDir,
                                 const std::function<void(Config &)> &configure) {
  Config config;
  config.watchlistApiUrl = TestSupport::kOfflineApiUrl;
  config.watchlistDir = tempDir.filePath("watchlist");
  if (configure) {
    configure(config);
  }
  return config;
}

void WidgetHarness::loadAndShow(QList<MediaItem> shows, int selectedRow, bool show) {
  if (show) {
    widget.show();
    widget.activateWindow();
    QApplication::processEvents();
  }
  TestSupport::emitShowsLoaded(*client, std::move(shows));
  for (const WatchOrderRecord &record : TestSupport::seededWatchOrders()) {
    client->cacheWatchOrderRecord(record);
  }
  QCoreApplication::processEvents();
  if (selectedRow >= 0 && selectedRow < list->model()->rowCount()) {
    list->setCurrentIndex(list->model()->index(selectedRow, 0));
  }
  QApplication::processEvents();
}

void WidgetHarness::selectId(const QString &imdbId) {
  TestSupport::selectId(list, imdbId);
  QApplication::processEvents();
}

QTableWidget *WidgetHarness::showWatchOrderTable() {
  auto *toggle = control<QPushButton>("watchlistShowRatings");
  if (toggle->text() == QStringLiteral("Show watch order")) {
    clickButton("watchlistShowRatings");
  }
  return control<QTableWidget>("watchOrderInlineTable");
}

void WidgetHarness::loadAndShowAndSelect(QList<MediaItem> shows, const QString &imdbId, bool show) {
  loadAndShow(std::move(shows), -1, show);
  selectId(imdbId);
}

void WidgetHarness::clickButton(const char *name) {
  auto *button = control<QPushButton>(name);
  if (!button) return;
  QVERIFY2(button->isEnabled(),
           qPrintable(QStringLiteral("WidgetHarness: button '%1' is disabled")
                          .arg(QString::fromUtf8(name))));
  button->click();
  QApplication::processEvents();
}
