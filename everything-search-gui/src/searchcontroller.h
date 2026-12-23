#pragma once

#include "search_model.h"

#include <QObject>
#include <QString>
#include <QStringList>

#include <atomic>
#include <cstddef>
#include <vector>

/// Metadata for one result response. The rows themselves live in model(); the
/// batch travels separately so the view can format the status line and arrange
/// selection without reaching into the C search ABI.
struct SearchBatch {
  size_t totalMatched = 0;
  double elapsedSec = 0.0;
  QString warning;
  bool isPreview = false;
  bool isRefresh = false;
  size_t indexLength = 0;
};

/// Application controller for Everything Search: owns the search session
/// lifecycle, converts engine payloads into the table model, stores query
/// history and runs warm-index rebuilds. MainWindow remains the view that
/// builds SearchOptions from its controls and renders model changes.
class SearchController : public QObject {
  Q_OBJECT
public:
  struct SearchOptions {
    QString query;
    bool fuzzy = false;
    bool caseSensitive = false;
    bool foldersOnly = false;
    int backend = 0;
    uint32_t limit = 1000;
  };

  explicit SearchController(QObject *parent = nullptr);
  ~SearchController() override;

  SearchModel *model() const { return m_model; }

  void startSearch(const SearchOptions &options);
  bool hasReceivedResults() const { return m_receivedResults; }
  void setUiActive(bool active);
  bool indexIsStale() const;
  void reportRemovedPaths(const QList<QByteArray> &paths);

  QStringList queryHistory() const;
  bool rememberQuery(const QString &query, QString *error = nullptr);

  bool isRebuilding() const { return m_rebuildRunning; }
  void rebuildIndex();

signals:
  /// Emitted before the model reset so the view can snapshot its selection.
  void resultsAboutToApply(const SearchBatch &batch);
  /// Emitted after the new result rows are installed in model().
  void resultsReady(const SearchBatch &batch);
  void rebuildFinished(bool ok, const QString &error, qulonglong indexed);

private:
  static void onSearchCallback(const EsSearchResultPayload *payload, void *userData);
  void handleIncomingResults(std::vector<SearchResultItem> results, size_t totalMatched,
                             double elapsedSec, const QString &warning, bool isPreview);
  void cancelSession();

  SearchModel *m_model = nullptr;
  std::atomic<quint64> m_searchGeneration{0};
  EsSearchSession *m_currentSession = nullptr;
  bool m_receivedResults = false;
  bool m_rebuildRunning = false;
};
