#include <common-qt/thumbnail_manager.h>

#include <QCryptographicHash>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QPixmap>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUrl>
#include <QtTest>

namespace {

class ScopedCacheHome {
public:
  explicit ScopedCacheHome(const QString &path)
      : m_wasSet(qEnvironmentVariableIsSet("XDG_CACHE_HOME")),
        m_previous(qgetenv("XDG_CACHE_HOME")) {
    qputenv("XDG_CACHE_HOME", path.toUtf8());
  }

  ~ScopedCacheHome() {
    if (m_wasSet) {
      qputenv("XDG_CACHE_HOME", m_previous);
    } else {
      qunsetenv("XDG_CACHE_HOME");
    }
  }

  ScopedCacheHome(const ScopedCacheHome &) = delete;
  ScopedCacheHome &operator=(const ScopedCacheHome &) = delete;

private:
  bool m_wasSet;
  QByteArray m_previous;
};

QString xdgThumbnailPath(const QString &source) {
  const QByteArray uri = QUrl::fromLocalFile(QFileInfo(source).canonicalFilePath())
                             .toEncoded();
  const QString hash = QString::fromLatin1(
      QCryptographicHash::hash(uri, QCryptographicHash::Md5).toHex());
  return QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) +
         "/thumbnails/normal/" + hash + ".png";
}

QString privateThumbnailPath(const QString &cacheDir, const QString &source) {
  const QString hash = QString::fromLatin1(
      QCryptographicHash::hash(source.toUtf8(), QCryptographicHash::Sha1).toHex());
  return cacheDir + "/" + hash + ".jpg";
}

QImage testImage() {
  QImage image(8, 8, QImage::Format_RGB32);
  image.fill(Qt::red);
  return image;
}

quint32 pngCrc32(const QByteArray &bytes) {
  quint32 crc = 0xffffffffU;
  for (const unsigned char byte : bytes) {
    crc ^= byte;
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc >> 1) ^ ((crc & 1U) ? 0xedb88320U : 0U);
    }
  }
  return crc ^ 0xffffffffU;
}

void appendBigEndian(QByteArray &bytes, quint32 value) {
  bytes.append(static_cast<char>((value >> 24) & 0xff));
  bytes.append(static_cast<char>((value >> 16) & 0xff));
  bytes.append(static_cast<char>((value >> 8) & 0xff));
  bytes.append(static_cast<char>(value & 0xff));
}

bool appendPngText(const QString &path, const QString &key, const QString &value) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    return false;
  }
  QByteArray png = file.readAll();
  file.close();
  if (png.size() < 12 || png.right(8) != QByteArray::fromHex("49454e44ae426082")) {
    return false;
  }

  QByteArray data = key.toLatin1();
  data.append('\0');
  data.append(value.toUtf8());
  QByteArray chunk;
  appendBigEndian(chunk, static_cast<quint32>(data.size()));
  chunk.append("tEXt", 4);
  chunk.append(data);
  appendBigEndian(chunk, pngCrc32(chunk.mid(4)));
  png.insert(png.size() - 12, chunk);

  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    return false;
  }
  return file.write(png) == png.size();
}

} // namespace

class ThumbnailManagerTest : public QObject {
  Q_OBJECT

private slots:
  void defaultCacheUsesXdgCacheLocation();
  void xdgThumbnailWithMatchingMetadataIsReusedUntilSourceChanges();
  void xdgThumbnailRequiresMatchingSourceMetadata();
  void privateThumbnailIsRejectedWhenSourceIsNewer();
};

void ThumbnailManagerTest::defaultCacheUsesXdgCacheLocation() {
  CommonUi::ThumbnailManager manager;
  QCOMPARE(manager.cacheDir(),
           QStandardPaths::writableLocation(QStandardPaths::CacheLocation) +
               "/thumbnails");
}

void ThumbnailManagerTest::xdgThumbnailRequiresMatchingSourceMetadata() {
  QTemporaryDir xdgCache;
  QTemporaryDir files;
  QVERIFY(xdgCache.isValid());
  QVERIFY(files.isValid());
  ScopedCacheHome cacheHome(xdgCache.path());

  const QString sourcePath = files.filePath(QStringLiteral("source.mp4"));
  QFile source(sourcePath);
  QVERIFY(source.open(QIODevice::WriteOnly));
  QVERIFY(source.write("source"));
  source.close();
  const QString canonical = QFileInfo(sourcePath).canonicalFilePath();
  const QString imagePath = xdgThumbnailPath(sourcePath);
  QVERIFY(QDir().mkpath(QFileInfo(imagePath).absolutePath()));

  QImage image = testImage();
  image.setText(QStringLiteral("Thumb::URI"),
                QString::fromUtf8(QUrl::fromLocalFile(canonical).toEncoded()));
  image.setText(QStringLiteral("Thumb::MTime"),
                QString::number(QFileInfo(sourcePath).lastModified().toSecsSinceEpoch() - 1));
  QVERIFY(image.save(imagePath));

  CommonUi::ThumbnailManager manager;
  manager.setCacheDir(files.filePath(QStringLiteral("private")));
  QVERIFY(manager.getThumbnail(sourcePath).isNull());

}

void ThumbnailManagerTest::xdgThumbnailWithMatchingMetadataIsReusedUntilSourceChanges() {
  QTemporaryDir xdgCache;
  QTemporaryDir files;
  QVERIFY(xdgCache.isValid());
  QVERIFY(files.isValid());
  ScopedCacheHome cacheHome(xdgCache.path());

  const QString sourcePath = files.filePath(QStringLiteral("source.mp4"));
  QFile source(sourcePath);
  QVERIFY(source.open(QIODevice::WriteOnly));
  QVERIFY(source.write("source"));
  source.close();
  const QString imagePath = xdgThumbnailPath(sourcePath);
  QVERIFY(QDir().mkpath(QFileInfo(imagePath).absolutePath()));

  QVERIFY(testImage().save(imagePath, "PNG"));
  QVERIFY(appendPngText(
      imagePath, QStringLiteral("Thumb::URI"),
      QString::fromUtf8(QUrl::fromLocalFile(
                            QFileInfo(sourcePath).canonicalFilePath())
                            .toEncoded())));
  QVERIFY(appendPngText(imagePath, QStringLiteral("Thumb::MTime"),
                        QString::number(QFileInfo(sourcePath)
                                            .lastModified()
                                            .toSecsSinceEpoch())));
  QImageReader reader(imagePath);
  QVERIFY(!reader.read().isNull());

  CommonUi::ThumbnailManager manager;
  manager.setCacheDir(files.filePath(QStringLiteral("private")));
  QVERIFY(!manager.getThumbnail(sourcePath).isNull());
  QVERIFY(source.open(QIODevice::Append));
  QVERIFY(source.write("changed"));
  QVERIFY(source.flush());
  QVERIFY(source.setFileTime(QDateTime::currentDateTime().addSecs(2),
                             QFileDevice::FileModificationTime));
  source.close();
  QVERIFY(manager.getThumbnail(sourcePath).isNull());

}

void ThumbnailManagerTest::privateThumbnailIsRejectedWhenSourceIsNewer() {
  QTemporaryDir files;
  QVERIFY(files.isValid());
  const QString sourcePath = files.filePath(QStringLiteral("source.mp4"));
  QFile source(sourcePath);
  QVERIFY(source.open(QIODevice::WriteOnly));
  QVERIFY(source.write("source"));
  source.close();

  const QString cacheDir = files.filePath(QStringLiteral("private"));
  QVERIFY(QDir().mkpath(cacheDir));
  const QString cachePath = privateThumbnailPath(cacheDir, sourcePath);
  QVERIFY(testImage().save(cachePath, "JPEG"));
  QFile cachedImage(cachePath);
  QVERIFY(cachedImage.open(QIODevice::ReadWrite));
  QVERIFY(cachedImage.setFileTime(QDateTime::fromSecsSinceEpoch(1),
                                  QFileDevice::FileModificationTime));

  CommonUi::ThumbnailManager manager;
  manager.setCacheDir(cacheDir);
  QVERIFY(manager.getThumbnail(sourcePath).isNull());
}

QTEST_MAIN(ThumbnailManagerTest)
#include "thumbnail_manager_test.moc"
