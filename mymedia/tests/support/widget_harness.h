#pragma once

#include "core/config.h"
#include "catalogue/imdbapi.h"
#include "api/watchlistclient.h"
#include "watchlist/model/watchlistmodel.h"
#include "watchlist/controller/watchlistservices.h"
#include "watchlist/view/watchlistwidget.h"
#include "support/test_support.h"

#include <QTemporaryDir>
#include <QApplication>
#include <QPushButton>

#include <functional>
#include <memory>

class QTableWidget;

/// Test harness owning temporary config, offline client, and WatchlistWidget.
class WidgetHarness {
public:
  /// `useStartupView` turns on the recently-watched-only model filter for
  /// tests that exercise that view; most list-mechanics tests seed titles
  /// without playback history, which that view hides.
  explicit WidgetHarness(const std::function<void(Config &)> &configure = {},
                         QWidget *parent = nullptr, bool useStartupView = false);

  bool ready() const { return tempDir.isValid() && client && list && model; }

  template <typename T = QWidget> T *control(const char *name) const {
    T *found = qobject_cast<T *>(widget.findChild<QWidget *>(QString::fromUtf8(name)));
    auto verify = [&]() {
      QVERIFY2(found, qPrintable(QStringLiteral("WidgetHarness: missing control '%1' "
                                                "(check its objectName in the widget) "
                                                "of type %2")
                                     .arg(QString::fromUtf8(name), T::staticMetaObject.className())));
    };
    verify();
    return found;
  }

  /// Pushes `shows` into the client, optionally shows the widget and selects a row,
  /// then processes pending UI updates. `selectedRow == -1` means "no selection"; `selectedRow == 0`
  /// is the common case. `show == false` keeps the widget hidden so tests that
  /// assert pre-show state can call it without changing the order of events.
  void loadAndShow(QList<MediaItem> shows, int selectedRow = 0, bool show = true);

  void loadAndShowAndSelect(QList<MediaItem> shows, const QString &imdbId, bool show = true);

  void selectId(const QString &imdbId);

  /// Switches the details pane to its watch-order table and returns it.
  QTableWidget *showWatchOrderTable();

  /// Finds the button by objectName, asserts it is enabled, and clicks it.
  /// Deliberately does NOT use QTest::mouseClick — some tests assert real
  /// mouse-event delivery and must keep using QTest::mouseClick themselves.
  void clickButton(const char *name);

  QTemporaryDir tempDir;
  Config config;
  ImdbApi api;
  std::unique_ptr<WatchlistClient> ownedClient;
  std::unique_ptr<WatchlistServices> ownedServices;
  WatchlistWidget widget;
  WatchlistClient *client = nullptr;
  QListView *list = nullptr;
  WatchlistModel *model = nullptr;

private:
  static Config makeConfig(const QTemporaryDir &tempDir,
                           const std::function<void(Config &)> &configure);
};
