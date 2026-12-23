#include "common-qt/persisted_splitter.h"

#include <common-qt/json_store.h>

#include <algorithm>
#include <QJsonArray>
#include <QJsonObject>
#include <QShowEvent>

namespace CommonUi {

PersistedSplitter::PersistedSplitter(Qt::Orientation orientation, QWidget *parent)
    : GripSplitter(orientation, parent) {
  m_saveTimer.setSingleShot(true);
  m_saveTimer.setInterval(300);
  connect(&m_saveTimer, &QTimer::timeout, this, &PersistedSplitter::saveLayout);
  connect(this, &QSplitter::splitterMoved, this, [this]() {
    if (!m_appName.isEmpty()) {
      m_dirty = true;
      scheduleSave();
    }
  });
}

PersistedSplitter::~PersistedSplitter() {
  if (!m_dirty && !m_initialSizes.isEmpty() && sizes() != m_initialSizes) {
    m_dirty = true;
  }
  if (m_dirty) {
    saveLayout();
  }
}

void PersistedSplitter::showEvent(QShowEvent *event) {
  GripSplitter::showEvent(event);
  if (m_initialSizes.isEmpty()) {
    const QList<int> currentSizes = sizes();
    if (std::any_of(currentSizes.cbegin(), currentSizes.cend(),
                    [](int size) { return size > 0; })) {
      m_initialSizes = currentSizes;
    }
  }
}

void PersistedSplitter::enablePersistence(const QString &appName, const QString &stateKey,
                                          const QString &fileName) {
  m_appName = appName.trimmed();
  m_stateKey = stateKey.trimmed().isEmpty() ? QStringLiteral("main") : stateKey.trimmed();
  m_fileName = fileName.trimmed().isEmpty() ? QStringLiteral("splitter_layout.json")
                                            : fileName.trimmed();
  m_restoreAttempted = false;
  restoreLayout();
}

void PersistedSplitter::setDefaultSizes(const QList<int> &sizes) {
  m_defaultSizes = sizes;
  if (m_appName.isEmpty() && !sizes.isEmpty()) {
    setSizes(sizes);
  }
}

void PersistedSplitter::restoreLayout() {
  if (m_appName.isEmpty() || m_restoreAttempted) {
    return;
  }
  m_restoreAttempted = true;

  const QJsonArray saved =
      JsonStore::read(statePath()).value(m_stateKey).toArray();
  QList<int> sizes;
  sizes.reserve(saved.size());
  for (const QJsonValue &value : saved) {
    const int size = value.toInt();
    if (size > 0) {
      sizes.append(size);
    }
  }

  if (!sizes.isEmpty()) {
    setSizes(sizes);
  } else if (!m_defaultSizes.isEmpty()) {
    setSizes(m_defaultSizes);
  }
}

void PersistedSplitter::saveLayout() {
  if (m_appName.isEmpty()) {
    return;
  }
  m_saveTimer.stop();

  const QList<int> currentSizes = sizes();
  bool hasVisiblePane = false;
  for (int size : currentSizes) {
    hasVisiblePane = hasVisiblePane || size > 0;
  }
  if (currentSizes.isEmpty() || !hasVisiblePane) {
    return;
  }

  QJsonArray encoded;
  for (int size : currentSizes) {
    encoded.append(size);
  }
  if (JsonStore::update(statePath(),
                        [this, &encoded](QJsonObject &state) { state.insert(m_stateKey, encoded); })) {
    m_dirty = false;
    m_initialSizes = currentSizes;
  }
}

void PersistedSplitter::scheduleSave() { m_saveTimer.start(); }

QString PersistedSplitter::statePath() const {
  return JsonStore::hostConfigPath(m_appName, m_fileName);
}

}
