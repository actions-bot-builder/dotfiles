#pragma once

#include <QCryptographicHash>
#include <QDateTime>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QPixmap>
#include <QRunnable>
#include <QSet>
#include <QString>
#include <QThreadPool>

namespace CommonUi {

class ThumbnailTask : public QObject, public QRunnable {
  Q_OBJECT
public:
  ThumbnailTask(QString filePath, QString cachePath);
  void run() override;

signals:
  void ready(const QString &filePath, const QImage &image);

private:
  QString m_filePath;
  QString m_cachePath;
};

class ThumbnailManager : public QObject {
  Q_OBJECT
public:
  explicit ThumbnailManager(QObject *parent = nullptr);

  QPixmap getThumbnail(const QString &filePath);
  void requestThumbnail(const QString &filePath);

  /// RAM the decoded thumbnails may occupy, least recently used evicted first.
  /// A non-positive budget keeps the cache unbounded.
  void setByteBudget(qint64 bytes);
  qint64 byteBudget() const { return m_byteBudget; }
  qint64 bytesUsed() const;

  /// On-disk cache directory; tests point it at their own temporary dir so
  /// parallel suites cannot see each other's entries.
  void setCacheDir(const QString &dir);
  QString cacheDir() const { return m_cacheDir; }

signals:
  void thumbnailLoaded(const QString &filePath);

private slots:
  void onThumbnailReady(const QString &filePath, const QImage &image);

private:
  QString getSystemXdgThumbnail(const QString &filePath) const;
  QString cacheFilePath(const QString &filePath) const;

  QString m_cacheDir;
  QHash<QString, QPixmap> m_cache;
  QHash<QString, quint64> m_lastUsed;
  QHash<QString, QDateTime> m_sourceMtimes;
  quint64 m_clock = 0;
  qint64 m_bytesUsed = 0;
  qint64 m_byteBudget = 0;
  QSet<QString> m_pending;
  QThreadPool m_pool;

  void store(const QString &filePath, const QPixmap &pixmap);
  void evictToBudget();
};

}
