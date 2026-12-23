#include "playlist/m3u_sync.h"

#include <common-qt/prelude.h>
#include <QtTest>

namespace {

/// Deterministic xorshift PRNG: every run (and CI) sees the same cases.
class FuzzRng {
public:
  explicit FuzzRng(quint64 seed) : m_state(seed == 0 ? 0x9e3779b97f4a7c15ULL : seed) {}

  quint32 next() {
    m_state ^= m_state << 13;
    m_state ^= m_state >> 7;
    m_state ^= m_state << 17;
    return static_cast<quint32>(m_state >> 16);
  }

  int below(int bound) {
    return bound <= 1 ? 0 : static_cast<int>(next() % static_cast<quint32>(bound));
  }

  bool chance(int percent) { return below(100) < percent; }

  QString pick(const QStringList &list) { return list.at(below(list.size())); }

private:
  quint64 m_state;
};

constexpr quint64 kSeed = 0x7715eedULL;

/// File stems that exercise the playlist path rules: spaces, unicode, `#`, `;`,
/// quotes, brackets and a trailing dot.
const QStringList &stems() {
  static const QStringList names = {
      QStringLiteral("01 - Track One"),
      QStringLiteral("02 \u2013 Caf\u00e9 del Mar"),
      QStringLiteral("#03 Hash Start"),
      QStringLiteral("04; semicolon"),
      QStringLiteral("05 [Remix] (feat. Someone)"),
      QStringLiteral("06 \"quoted\" name"),
      QStringLiteral("07 100% pure"),
      QStringLiteral("08 ending dot."),
      QStringLiteral("09 - dash - dash"),
  };
  return names;
}

QList<TrackItem> makeTracks(const QStringList &paths) {
  QList<TrackItem> tracks;
  for (const QString &path : paths) {
    TrackItem track;
    track.filePath = path;
    track.canonicalPath = path;
    track.title = QFileInfo(path).completeBaseName();
    track.durationMs = 180000;
    tracks.append(track);
  }
  return tracks;
}

QString writePlaylist(QTemporaryDir &dir, const QByteArray &content, int index) {
  const QString path = dir.filePath(QStringLiteral("playlist%1.m3u8").arg(index));
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly)) {
    return {};
  }
  file.write(content);
  return path;
}

} // namespace

class PlaylistPathFuzzTest : public QObject {
  Q_OBJECT

private slots:
  void sanitizePathIsIdempotentAndCleansThePath();
  void m3uRoundTripKeepsAbsolutePaths();
  void m3uRoundTripKeepsRelativePaths();
  void m3uContentIsDeterministic();
  void makeRelativeRoundTripsThroughTheBaseDirectory();
};

void PlaylistPathFuzzTest::sanitizePathIsIdempotentAndCleansThePath() {
  FuzzRng rng(kSeed);
  const QStringList prefixes = {QString(),
                                QStringLiteral("file://"),
                                QStringLiteral("file:///sdcard/"),
                                QStringLiteral("primary/"),
                                QStringLiteral("/storage/emulated/0/"),
                                QStringLiteral("ABCD-1234/")};
  for (int i = 0; i < 1500; ++i) {
    const QString separator = rng.chance(30) ? QStringLiteral("\\") : QStringLiteral("/");
    QString raw = rng.pick(prefixes) + QStringLiteral("Music") + separator + rng.pick(stems()) +
                  separator + QStringLiteral("../") + rng.pick(stems()) + QStringLiteral(".flac");
    if (rng.chance(20)) {
      raw = QStringLiteral("  ") + raw + QStringLiteral(" ");
    }

    const QString cleaned = M3uSync::sanitizePath(raw);
    // The result is a clean POSIX path and a second pass changes nothing.
    QVERIFY2(!cleaned.contains(QLatin1Char('\\')), qPrintable(raw));
    QVERIFY2(!cleaned.startsWith(QStringLiteral("file://")), qPrintable(raw));
    QVERIFY2(!cleaned.startsWith(QStringLiteral("/storage/emulated/0/")), qPrintable(raw));
    QVERIFY2(!cleaned.startsWith(QStringLiteral("/sdcard/")), qPrintable(raw));
    QVERIFY2(!cleaned.contains(QStringLiteral("/../")), qPrintable(cleaned));
    QVERIFY2(!cleaned.contains(QStringLiteral("/./")), qPrintable(cleaned));
    QCOMPARE(cleaned, cleaned.trimmed());
    QCOMPARE(M3uSync::sanitizePath(cleaned), cleaned);
  }
}

void PlaylistPathFuzzTest::m3uRoundTripKeepsAbsolutePaths() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  FuzzRng rng(kSeed ^ 0x11);
  for (int i = 0; i < 60; ++i) {
    const QString album = tempDir.filePath(QStringLiteral("Album %1").arg(i));
    QVERIFY(QDir().mkpath(album));

    QStringList paths;
    const int count = 1 + rng.below(5);
    for (int track = 0; track < count; ++track) {
      const QString path = album + QLatin1Char('/') + rng.pick(stems()) + QStringLiteral(".flac");
      QFile file(path);
      QVERIFY(file.open(QIODevice::WriteOnly));
      paths.append(QFileInfo(path).absoluteFilePath());
    }

    const QByteArray content = M3uSync::m3u8Content(makeTracks(paths));
    const QString playlist = writePlaylist(tempDir, content, i);
    QVERIFY(!playlist.isEmpty());

    // Every written path comes back, in order, exactly as the exporter wrote it.
    const QList<QString> imported = M3uSync::importM3u8(playlist);
    QList<QString> expected;
    for (const QString &path : paths) {
      expected.append(QDir::cleanPath(M3uSync::sanitizePath(path)));
    }
    QCOMPARE(imported, expected);
  }
}

void PlaylistPathFuzzTest::m3uRoundTripKeepsRelativePaths() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  FuzzRng rng(kSeed ^ 0x22);
  const QString baseDir = tempDir.path();
  for (int i = 0; i < 60; ++i) {
    const QString album = tempDir.filePath(QStringLiteral("export%1/Nested Album").arg(i));
    QVERIFY(QDir().mkpath(album));

    QStringList paths;
    const int count = 1 + rng.below(4);
    for (int track = 0; track < count; ++track) {
      const QString path = album + QLatin1Char('/') + rng.pick(stems()) + QStringLiteral(".mp3");
      QFile file(path);
      QVERIFY(file.open(QIODevice::WriteOnly));
      paths.append(QFileInfo(path).absoluteFilePath());
    }

    const QByteArray content =
        M3uSync::m3u8Content(makeTracks(paths), baseDir, /*useRelative=*/true);
    // Relative entries must not be absolute, or the flag does nothing.
    for (const QString &line : QString::fromUtf8(content).split(QLatin1Char('\n'))) {
      if (!line.isEmpty() && !line.startsWith(QLatin1Char('#'))) {
        QVERIFY2(!QFileInfo(line).isAbsolute(), qPrintable(line));
      }
    }

    const QString playlist = writePlaylist(tempDir, content, i);
    const QList<QString> imported = M3uSync::importM3u8(playlist, baseDir);
    QList<QString> expected;
    for (const QString &path : paths) {
      expected.append(QDir::cleanPath(path));
    }
    QCOMPARE(imported, expected);
  }
}

void PlaylistPathFuzzTest::m3uContentIsDeterministic() {
  FuzzRng rng(kSeed ^ 0x33);
  for (int i = 0; i < 200; ++i) {
    QStringList paths;
    const int count = rng.below(6);
    for (int track = 0; track < count; ++track) {
      paths.append(
          QStringLiteral("/media/Music/%1/%2.flac").arg(rng.pick(stems()), rng.pick(stems())));
    }
    const QList<TrackItem> tracks = makeTracks(paths);
    const QByteArray first = M3uSync::m3u8Content(tracks);
    QCOMPARE(M3uSync::m3u8Content(tracks), first);
    // The header leads and every track gets exactly one EXTINF line.
    QVERIFY(first.startsWith("#EXTM3U\n"));
    const QStringList lines = QString::fromUtf8(first).split(QLatin1Char('\n'));
    QCOMPARE(lines.count(QStringLiteral("#EXTM3U")), 1);
    int extinf = 0;
    for (const QString &line : lines) {
      if (line.startsWith(QStringLiteral("#EXTINF:"))) {
        ++extinf;
      }
    }
    QCOMPARE(extinf, count);
  }
}

void PlaylistPathFuzzTest::makeRelativeRoundTripsThroughTheBaseDirectory() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  FuzzRng rng(kSeed ^ 0x44);
  for (int i = 0; i < 500; ++i) {
    const QString baseDir = tempDir.filePath(QStringLiteral("lib%1").arg(i));
    const bool inside = rng.chance(70);
    const QString path = (inside ? baseDir : tempDir.filePath(QStringLiteral("outside"))) +
                         QLatin1Char('/') + QStringLiteral("Album %1").arg(rng.below(20)) +
                         QLatin1Char('/') + rng.pick(stems()) + QStringLiteral(".flac");

    const QString relative = M3uSync::makeRelative(path, baseDir);
    // A relative entry fed back through its base names the same file again, so
    // a playlist survives being written and read from the same root.
    QCOMPARE(QDir::cleanPath(QDir(baseDir).filePath(relative)), QDir::cleanPath(path));
    // An empty base keeps the path as it is.
    QCOMPARE(M3uSync::makeRelative(path, QString()), path);
  }
}

QTEST_MAIN(PlaylistPathFuzzTest)
#include "playlist_path_fuzz_test.moc"
