#pragma once

#include <common-qt/splitter.h>

#include <QList>
#include <QString>
#include <QTimer>

class QShowEvent;

namespace CommonUi {

/// GripSplitter that remembers pane sizes between launches.
/// Call setDefaultSizes() (optional) and enablePersistence() after adding panes.
/// Sizes stored per host under `<config>/<app>/<fileName>`; saved on drag debounce and destruction.
class PersistedSplitter : public GripSplitter {
  Q_OBJECT
public:
  explicit PersistedSplitter(Qt::Orientation orientation, QWidget *parent = nullptr);
  ~PersistedSplitter() override;

  /// Enables persistence. `stateKey` separates splitters in one app; `fileName` defaults to splitter_layout.json.
  void enablePersistence(const QString &appName,
                         const QString &stateKey = QStringLiteral("main"),
                         const QString &fileName = QStringLiteral("splitter_layout.json"));

  /// Sizes used when no saved state exists. Call before enablePersistence().
  void setDefaultSizes(const QList<int> &sizes);

  /// Writes current sizes immediately.
  void saveLayout();

  /// Restores saved sizes or defaults.
  void restoreLayout();

private:
  QString statePath() const;
  void scheduleSave();
  void showEvent(QShowEvent *event) override;

  QString m_appName;
  QString m_stateKey = QStringLiteral("main");
  QString m_fileName = QStringLiteral("splitter_layout.json");
  QList<int> m_defaultSizes;
  QList<int> m_initialSizes;
  QTimer m_saveTimer;
  bool m_restoreAttempted = false;
  bool m_dirty = false;
};

}
