#include "media/playback/foldermanager.h"
#include "media/history/historyloader.h"
#include "core/models.h"
#include "media/playback/playbackresolver.h"

#include <common-qt/prelude.h>
#include <QTextStream>
#include <QtTest>


namespace {

/// Deterministic xorshift PRNG, so every run (and CI) sees the same cases and a
/// failure names the seed it came from.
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

constexpr quint64 kSeed = 0x9a7b5eedULL;

const QStringList &titles() {
  static const QStringList names = {
      QStringLiteral("Example Series B"),
      QStringLiteral("Blade Runner"),
      QStringLiteral("Example Series B"),
      QStringLiteral("Show"),
      QStringLiteral("Example Series I"),
      QStringLiteral("Example Series A"),
  };
  return names;
}

const QStringList &extensions() {
  static const QStringList names = {QStringLiteral(".mkv"), QStringLiteral(".mp4"),
                                    QStringLiteral(".MKV"), QStringLiteral(".webm")};
  return names;
}

bool writeFile(const QString &path) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile file(path);
  return file.open(QIODevice::WriteOnly);
}

QString codedName(const QString &title, int season, int episode) {
  return QStringLiteral("%1 S%2E%3%4")
      .arg(title)
      .arg(season, 2, 10, QLatin1Char('0'))
      .arg(episode, 2, 10, QLatin1Char('0'))
      .arg(QStringLiteral(".mkv"));
}

QString dashedName(const QString &title, int episode) {
  return QStringLiteral("%1 - %2.mkv").arg(title).arg(episode, 2, 10, QLatin1Char('0'));
}

/// An episode-only name: the season lives in the folder ("Season 2/Show E05").
QString episodeOnlyName(const QString &title, int episode) {
  return QStringLiteral("%1 E%2.mkv").arg(title).arg(episode, 2, 10, QLatin1Char('0'));
}

/// Episode number from the dash convention, independent of the resolver.
int dashedEpisodeOf(const QString &fileNameOrPath) {
  static const QRegularExpression afterDash(QStringLiteral(R"(\s-\s*(\d{1,3}))"));
  const QRegularExpressionMatch match = afterDash.match(QFileInfo(fileNameOrPath).fileName());
  return match.hasMatch() ? match.captured(1).toInt() : -1;
}

/// The functions under test always return either the file they were given or an
/// existing media file next to it; this is the shared check for that.
void verifySiblingOrSelf(const QString &result, const QString &currentPath) {
  if (result == currentPath) {
    return;
  }
  const QFileInfo current(currentPath);
  const QFileInfo resolved(result);
  QVERIFY2(!result.isEmpty(), "a non-self target must be a path");
  QVERIFY2(resolved.isFile(), qPrintable(QStringLiteral("missing file: ") + result));
  QVERIFY2(resolved.absolutePath() == current.absolutePath(),
           qPrintable(QStringLiteral("outside the episode folder: ") + result));
  QVERIFY2(result != currentPath, "must not re-open the same file as the next one");
  QVERIFY2(CommonUi::MediaFilenameParser::isMediaFile(resolved.fileName()),
           qPrintable(QStringLiteral("not a media file: ") + result));
}

} // namespace

class PlaybackPathFuzzTest : public QObject {
  Q_OBJECT

private slots:
  void findNextEpisodeFileFindsExactlyTheNextEpisode();
  void findNextEpisodeFileOnlyReturnsARealNextEpisode();
  void choosePlayTargetOnlyReturnsTheCurrentOrTheNextFile();
  void resolvePlayTargetDoesNotAdvanceWithoutANextEpisode();
  void relocateRecordedPathOnlyReturnsExistingFiles();
  void latestPositionForPathFollowsTheNewestMatchingStop();
  void historyLineRoundTripsRealPaths();
  void nearestMarkedDirectoryStaysBelowAMarkedRoot();
  void revealTargetKeepsExistingPaths();
};

void PlaybackPathFuzzTest::findNextEpisodeFileFindsExactlyTheNextEpisode() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  FuzzRng rng(kSeed);
  for (int i = 0; i < 150; ++i) {
    const QString title = rng.pick(titles());
    const int season = 1 + rng.below(6);
    const int episode = rng.below(20);
    // Three naming schemes: SxxExx, a dashed absolute number, and an
    // episode-only name whose season comes from the "Season N" folder.
    const int scheme = rng.below(3);
    const bool coded = scheme == 0;
    QString folder = tempDir.filePath(QStringLiteral("case%1").arg(i));
    if (scheme == 2) {
      folder += QStringLiteral("/Show/Season %1").arg(season);
    }
    QVERIFY(QDir().mkpath(folder));
    const auto name = [&](int episodeNumber) {
      return scheme == 0 ? codedName(title, season, episodeNumber)
                         : scheme == 1 ? dashedName(title, episodeNumber)
                                       : episodeOnlyName(title, episodeNumber);
    };

    const QString current = folder + QLatin1Char('/') + name(episode);
    const QString next = folder + QLatin1Char('/') + name(episode + 1);
    QVERIFY(writeFile(current));
    QVERIFY(writeFile(next));

    // Decoys that must never be taken for the next episode.
    if (episode > 0) {
      QVERIFY(writeFile(folder + QLatin1Char('/') + name(episode - 1)));
    }
    if (scheme != 2) {
      QVERIFY(writeFile(folder + QLatin1Char('/') + codedName(title, season + 1, episode + 1)));
      QVERIFY(writeFile(folder + QLatin1Char('/') +
                        (coded ? dashedName(title, episode + 1)
                               : codedName(title, season, episode + 1))));
    } else {
      // A season-coded neighbour from another season must not pass for the
      // next episode of the folder's season.
      QVERIFY(writeFile(folder + QLatin1Char('/') + codedName(title, season + 1, episode + 1)));
    }
    QVERIFY(writeFile(folder + QLatin1Char('/') + title +
                      QStringLiteral(" S01E%1.srt").arg(episode + 1)));

    const QString found = PlaybackResolver::findNextEpisodeFile(
        current, PlaybackResolver::seasonEpisodeFromPath(current));
    QCOMPARE(found, QFileInfo(next).absoluteFilePath());
  }
}

void PlaybackPathFuzzTest::findNextEpisodeFileOnlyReturnsARealNextEpisode() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  FuzzRng rng(kSeed ^ 0x101);
  for (int i = 0; i < 150; ++i) {
    const QString folder = tempDir.filePath(QStringLiteral("random%1").arg(i));
    QVERIFY(QDir().mkpath(folder));
    const QString title = rng.pick(titles());
    const int season = 1 + rng.below(6);
    const int episode = rng.below(20);
    const bool coded = rng.chance(50);
    const QString current =
        folder + QLatin1Char('/') +
        (coded ? codedName(title, season, episode) : dashedName(title, episode));
    QVERIFY(writeFile(current));

    // A random mix around the current episode, with no promise that the next
    // one exists.
    QStringList siblings;
    for (int sibling = 0; sibling < 6; ++sibling) {
      const int offset = rng.below(5) - 2;
      const int candidateEpisode = episode + offset;
      if (candidateEpisode < 0) {
        continue;
      }
      const bool siblingCoded = rng.chance(50);
      const QString name = siblingCoded ? codedName(title, season + rng.below(3), candidateEpisode)
                                        : dashedName(title, candidateEpisode);
      if (name == QFileInfo(current).fileName()) {
        continue;
      }
      siblings.append(name);
      QVERIFY(writeFile(folder + QLatin1Char('/') + name));
    }

    const QString found = PlaybackResolver::findNextEpisodeFile(
        current, PlaybackResolver::seasonEpisodeFromPath(current));
    if (found.isEmpty()) {
      continue;
    }
    verifySiblingOrSelf(found, current);
    if (found == current) {
      continue;
    }
    // Whatever it picked is an episode of the same scheme, exactly one later.
    const CommonUi::SeasonEpisode candidate = PlaybackResolver::seasonEpisodeFromPath(found);
    if (coded) {
      const CommonUi::SeasonEpisode self = PlaybackResolver::seasonEpisodeFromPath(current);
      QVERIFY2(candidate.isValid(), qPrintable(found));
      QCOMPARE(candidate.season, self.season);
      QCOMPARE(candidate.episode, self.episode + 1);
    } else {
      // The current name has no season; the next sibling may carry an explicit
      // season code (the parser reads it from the full path) or another dashed
      // number. Either way its episode number is exactly one later.
      const int foundEpisode =
          candidate.isValid() ? candidate.episode : dashedEpisodeOf(found);
      QCOMPARE(foundEpisode, dashedEpisodeOf(current) + 1);
    }
  }
}

void PlaybackPathFuzzTest::choosePlayTargetOnlyReturnsTheCurrentOrTheNextFile() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  FuzzRng rng(kSeed ^ 0x202);
  static const QStringList chapterTitles = {
      QStringLiteral("Chapter 01"),
      QStringLiteral("ED"),
      QStringLiteral("Preview"),
      QStringLiteral("End Credits"),
      QStringLiteral("CM"),
      QStringLiteral("Next Episode"),
      QString(),
      QStringLiteral("Outro"),
  };
  for (int i = 0; i < 200; ++i) {
    const QString folder = tempDir.filePath(QStringLiteral("chapters%1").arg(i));
    QVERIFY(QDir().mkpath(folder));
    const QString title = rng.pick(titles());
    const int episode = rng.below(20);
    const QString current = folder + QLatin1Char('/') + codedName(title, 1, episode);
    const QString next = folder + QLatin1Char('/') + codedName(title, 1, episode + 1);
    QVERIFY(writeFile(current));
    if (rng.chance(80)) {
      QVERIFY(writeFile(next));
    }

    QList<MediaChapter> chapters;
    double start = 0.0;
    const int count = 1 + rng.below(4);
    for (int chapter = 0; chapter < count; ++chapter) {
      const double length = 60.0 + rng.below(600);
      chapters.append(MediaChapter{start, start + length, rng.pick(chapterTitles)});
      start += length;
    }
    PlaybackPosition position;
    position.found = true;
    position.lengthSeconds = start;
    position.timeSeconds = static_cast<double>(rng.below(static_cast<int>(start) + 60));

    const QString target = PlaybackResolver::choosePlayTarget(current, position, chapters);
    QVERIFY2(target == current || target == QFileInfo(next).absoluteFilePath(),
             qPrintable(QStringLiteral("unexpected target: ") + target));
    verifySiblingOrSelf(target, current);
  }
}

void PlaybackPathFuzzTest::resolvePlayTargetDoesNotAdvanceWithoutANextEpisode() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  FuzzRng rng(kSeed ^ 0x303);
  for (int i = 0; i < 30; ++i) {
    const QString folder = tempDir.filePath(QStringLiteral("finale%1").arg(i));
    QVERIFY(QDir().mkpath(folder));
    const QString title = rng.pick(titles());
    const QString current = folder + QLatin1Char('/') + codedName(title, 1, 1 + rng.below(20));
    QVERIFY(writeFile(current));
    // Decoys that are not the next episode of this scheme.
    QVERIFY(writeFile(folder + QLatin1Char('/') + codedName(title, 2, 1)));
    QVERIFY(writeFile(folder + QLatin1Char('/') + dashedName(title, 99)));

    PlaybackPosition position;
    position.found = true;
    position.timeSeconds = 100.0 + rng.below(2000);
    const QList<MediaChapter> chapters = {
        MediaChapter{0.0, 60.0, QStringLiteral("Chapter 01")},
        MediaChapter{60.0, 120.0, QStringLiteral("ED")},
    };

    // Only end chapters and nothing to advance to: the recorded file stays.
    QCOMPARE(PlaybackResolver::choosePlayTarget(current, position, chapters), current);
    const QString resolved =
        PlaybackResolver::resolvePlayTarget(current, QString(), position.timeSeconds);
    QCOMPARE(resolved, current);
  }
}

void PlaybackPathFuzzTest::relocateRecordedPathOnlyReturnsExistingFiles() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  FuzzRng rng(kSeed ^ 0x404);
  for (int i = 0; i < 120; ++i) {
    const QString root = tempDir.filePath(QStringLiteral("tree%1").arg(i));
    const QString title = rng.pick(titles());
    const QString seasonFolder = root + QLatin1Char('/') + title + QStringLiteral("/Season 1");
    QVERIFY(QDir().mkpath(seasonFolder));

    // One copy of the wanted episode, possibly under a different release name.
    const QString wanted = seasonFolder + QLatin1Char('/') + codedName(title, 1, 5);
    const bool copyExists = rng.chance(70);
    if (copyExists) {
      QVERIFY(writeFile(wanted));
    }
    if (rng.chance(50)) {
      QVERIFY(writeFile(seasonFolder + QLatin1Char('/') + title + QStringLiteral(" S01E06.mkv")));
    }

    const QString recorded =
        rng.chance(70) ? seasonFolder + QLatin1Char('/') + title + QStringLiteral(" S01E05.mkv")
                       : seasonFolder + QLatin1Char('/') + codedName(title, 1, 5);
    if (recorded == wanted && copyExists) {
      QCOMPARE(PlaybackResolver::relocateRecordedPath(recorded, root),
               QFileInfo(wanted).absoluteFilePath());
      continue;
    }

    const QString relocated = PlaybackResolver::relocateRecordedPath(recorded, root);
    // Whatever it answers, it is a file or nothing: never a path that would
    // make the caller try to play something missing.
    QVERIFY2(relocated.isEmpty() || QFileInfo(relocated).isFile(),
             qPrintable(QStringLiteral("missing relocation: ") + relocated));
    if (QFileInfo(recorded).isFile()) {
      QCOMPARE(relocated, recorded);
    }
    if (!relocated.isEmpty()) {
      const CommonUi::SeasonEpisode found = PlaybackResolver::seasonEpisodeFromPath(relocated);
      QVERIFY(found.isValid());
      QCOMPARE(found.season, 1);
      QCOMPARE(found.episode, 5);
      QCOMPARE(relocated.isEmpty(), !copyExists && !QFileInfo(recorded).isFile());
    }
  }
}

void PlaybackPathFuzzTest::latestPositionForPathFollowsTheNewestMatchingStop() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  FuzzRng rng(kSeed ^ 0x505);
  const QString media = tempDir.filePath(QStringLiteral("Show S01E01.mkv"));
  QVERIFY(writeFile(media));
  const QString other = tempDir.filePath(QStringLiteral("Other S01E01.mkv"));
  QVERIFY(writeFile(other));

  for (int i = 0; i < 60; ++i) {
    const QString logPath = tempDir.filePath(QStringLiteral("mpvHistory%1.log").arg(i));
    QFile log(logPath);
    QVERIFY(log.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream stream(&log);
    QStringList lines;
    int expectedMatches = 0;
    double expectedTime = 0.0;
    const int count = 1 + rng.below(8);
    for (int line = 0; line < count; ++line) {
      const bool forMedia = rng.chance(60);
      const QString path = forMedia ? media : other;
      const double time = static_cast<double>(rng.below(10000));
      lines.append(QStringLiteral("%1 time=%2 length=1433.620").arg(path).arg(time, 0, 'f', 3));
      if (forMedia) {
        ++expectedMatches;
        expectedTime = time;
      }
      if (rng.chance(20)) {
        lines.append(QStringLiteral("garbage line %1 without a path").arg(rng.below(1000)));
      }
    }
    stream << lines.join(QLatin1Char('\n')) << '\n';
    log.close();

    const PlaybackPosition position = PlaybackResolver::latestPositionForPath(logPath, media);
    QCOMPARE(position.found, expectedMatches > 0);
    if (position.found) {
      QVERIFY2(std::abs(position.timeSeconds - expectedTime) < 0.001,
               qPrintable(QStringLiteral("%1 != %2").arg(position.timeSeconds).arg(expectedTime)));
    }
  }
}

void PlaybackPathFuzzTest::historyLineRoundTripsRealPaths() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  FuzzRng rng(kSeed ^ 0x606);
  const QStringList decorations = {QString(), QStringLiteral("[ExampleGroup] "), QStringLiteral("[ExampleGroup] "),
                                   QStringLiteral("\u2013 ")};
  for (int i = 0; i < 120; ++i) {
    const QString folder = tempDir.filePath(QStringLiteral("history%1/01 - Example Series B").arg(i));
    QVERIFY(QDir().mkpath(folder));
    const QString name = rng.pick(decorations) + rng.pick(titles()) +
                         QStringLiteral(" - %1").arg(i, 2, 10, QLatin1Char('0')) +
                         QStringLiteral(" [346DABB1]") + rng.pick(extensions());
    const QString path = folder + QLatin1Char('/') + name;
    QVERIFY(writeFile(path));

    // A plain path, an mpv-style timestamped line and a quoted one all resolve
    // back to the same file.
    QCOMPARE(HistoryLoader::extractPathFromLine(path), path);
    QCOMPARE(HistoryLoader::extractPathFromLine(QStringLiteral("[2026-01-01 10:00:00] ") + path),
             path);
    QCOMPARE(HistoryLoader::extractPathFromLine(QStringLiteral("2026-01-01 10:00:00 ") + path),
             path);
    QCOMPARE(HistoryLoader::extractPathFromLine(QStringLiteral("\"%1\"").arg(path)), path);
    QCOMPARE(
        HistoryLoader::extractPathFromLine(path + QStringLiteral(" time=12.500 length=1433.620")),
        path);
  }
}

void PlaybackPathFuzzTest::nearestMarkedDirectoryStaysBelowAMarkedRoot() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  FuzzRng rng(kSeed ^ 0xa0a);
  for (int i = 0; i < 60; ++i) {
    const QString marked = tempDir.filePath(QStringLiteral("marked%1").arg(i));
    QVERIFY(QDir().mkpath(marked));
    const QString nested = marked + QStringLiteral("/Show/Season 1");
    const QString empty = marked + QStringLiteral("/Empty");
    if (rng.chance(60)) {
      QVERIFY(QDir().mkpath(nested));
    }
    if (rng.chance(60)) {
      QVERIFY(QDir().mkpath(empty));
    }
    const QString file = nested + QStringLiteral("/Show S01E01.mkv");
    if (rng.chance(60)) {
      QVERIFY(writeFile(file));
    }

    const QString result = nearestMarkedDirectory(file, {marked});
    // Either nothing can be revealed, or it is a real folder strictly inside
    // the marked root (opening the root itself reveals nothing).
    if (!result.isEmpty()) {
      QVERIFY2(QFileInfo(result).isDir(), qPrintable(result));
      QVERIFY2(result.startsWith(QFileInfo(marked).absoluteFilePath() + QLatin1Char('/')),
               qPrintable(result));
      QVERIFY2(QFileInfo(result).absoluteFilePath() != QFileInfo(marked).absoluteFilePath(),
               qPrintable(result));
    }
    // An empty marked list has nothing to reveal against.
    QVERIFY(nearestMarkedDirectory(file, {}).isEmpty());
    QVERIFY(nearestMarkedDirectory(QString(), {marked}).isEmpty());
  }
}

void PlaybackPathFuzzTest::revealTargetKeepsExistingPaths() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  FuzzRng rng(kSeed ^ 0xb0b);
  for (int i = 0; i < 100; ++i) {
    const QString folder = tempDir.filePath(QStringLiteral("reveal%1").arg(i));
    QVERIFY(QDir().mkpath(folder));
    const QString file = folder + QLatin1Char('/') + codedName(rng.pick(titles()), 1, 1);
    const bool exists = rng.chance(60);
    if (exists) {
      QVERIFY(writeFile(file));
    }

    const QString target = revealTargetForPath(file, {tempDir.path()});
    QVERIFY2(target.isEmpty() || QFileInfo(target).exists(), qPrintable(target));
    if (exists) {
      QCOMPARE(target, file);
    }
    QVERIFY(revealTargetForPath(QString(), {tempDir.path()}).isEmpty());
  }
}

QTEST_MAIN(PlaybackPathFuzzTest)
#include "playback_path_fuzz_test.moc"
