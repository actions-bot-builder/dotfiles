#include <common-qt/media_cli_utils.h>
#include <common-qt/media_filename_parser.h>
#include <common-qt/path_utils.h>
#include <common-qt/text_utils.h>

#include <common-qt/prelude.h>
#include <QtTest>


namespace {

/// Deterministic xorshift PRNG: a failure reproduces from the seed in its
/// message instead of depending on the platform's random source, and CI runs
/// the same cases every time.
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

constexpr quint64 kSeed = 0x5eed1e55ULL;
constexpr int kNames = 4000;

const QStringList &titleParts() {
  static const QStringList parts = {
      QStringLiteral("Show"),       QStringLiteral("Example Series B"),
      QStringLiteral("Blade"),      QStringLiteral("Runner"),
      QStringLiteral("The"),        QStringLiteral("Of"),
      QStringLiteral("Monogatari"), QStringLiteral("Series"),
      QStringLiteral("S2"),         QStringLiteral("1080p"),
      QStringLiteral("ExampleGroup"),       QStringLiteral("x264"),
  };
  return parts;
}

/// Separators and decoration that can never be read as an episode code.
const QStringList &separators() {
  static const QStringList parts = {
      QStringLiteral(" "),        QStringLiteral(" - "), QStringLiteral("."),  QStringLiteral("_"),
      QStringLiteral(" ["),       QStringLiteral("]"),   QStringLiteral(" ("), QStringLiteral(")"),
      QStringLiteral(" \u2013 "), QStringLiteral(" + "), QStringLiteral(":"),  QStringLiteral("/"),
      QStringLiteral("'"),        QStringLiteral("\""),  QStringLiteral("\t"), QStringLiteral(""),
  };
  return parts;
}

const QStringList &episodeCodes() {
  static const QStringList codes = {
      QStringLiteral("S01E02"),       QStringLiteral("s2e13"),
      QStringLiteral("1x04"),         QStringLiteral("Season 3 Episode 2"),
      QStringLiteral("E09"),          QStringLiteral("S01.Episode.1"),
      QStringLiteral("Season.1.E.2"), QStringLiteral("S12E100"),
      QStringLiteral("S01E00"),
  };
  return codes;
}

const QStringList &extensions() {
  static const QStringList parts = {
      QStringLiteral(".mkv"),  QStringLiteral(".MKV"),     QStringLiteral(".mp4"),
      QStringLiteral(".srt"),  QStringLiteral(".mkv.!qB"), QStringLiteral(".avi"),
      QStringLiteral(""),      QStringLiteral("."),        QStringLiteral(".mkv.txt"),
      QStringLiteral(".webm"), QStringLiteral(".flac"),    QStringLiteral(".iso"),
  };
  return parts;
}

QString randomName(FuzzRng &rng) {
  QString name;
  const int parts = 1 + rng.below(5);
  for (int i = 0; i < parts; ++i) {
    switch (rng.below(3)) {
    case 0:
      name += rng.pick(titleParts());
      break;
    case 1:
      name += rng.pick(separators());
      break;
    default:
      name += rng.pick(episodeCodes());
      break;
    }
  }
  return name + rng.pick(extensions());
}

/// A video aspect ratio written like a cross-format code is deliberately not
/// an episode ("Show 16x9"): the parser must never decode a tag as a season.
bool aspectRatio(int season, int episode) {
  return (season == 4 && episode == 3) || (season == 16 && episode == 9) ||
         (season == 16 && episode == 10) || (season == 21 && episode == 9);
}

/// A name whose episode code is unambiguous: a plain title, a separator that
/// the code patterns accept and no other token that could match first.
QString craftedName(FuzzRng &rng, int season, int episode, int tokenKind) {
  static const QStringList titles = {QStringLiteral("Example Series B"),
                                     QStringLiteral("Blade Runner"),
                                     QStringLiteral("Monogatari Series"), QStringLiteral("Show")};
  const QString title = rng.pick(titles);
  QString code;
  switch (tokenKind) {
  case 0:
    code = QStringLiteral("S%1E%2")
               .arg(season, 2, 10, QLatin1Char('0'))
               .arg(episode, 2, 10, QLatin1Char('0'));
    break;
  case 1:
    code = QStringLiteral("%1x%2").arg(season).arg(episode);
    break;
  default:
    code = QStringLiteral("Season %1 Episode %2").arg(season).arg(episode);
    break;
  }
  QString name = title + QStringLiteral(" - ") + code;
  if (rng.chance(50)) {
    name += QStringLiteral(" [1080p]");
  }
  return name + rng.pick(extensions());
}

QByteArray chaptersJson(const QStringList &titles) {
  QJsonArray chapters;
  double start = 0.0;
  for (const QString &title : titles) {
    QJsonObject chapter;
    chapter.insert(QStringLiteral("start_time"), QString::number(start, 'f', 6));
    chapter.insert(QStringLiteral("end_time"), QString::number(start + 60.0, 'f', 6));
    QJsonObject tags;
    tags.insert(QStringLiteral("title"), title);
    chapter.insert(QStringLiteral("tags"), tags);
    chapters.append(chapter);
    start += 60.0;
  }
  QJsonObject root;
  root.insert(QStringLiteral("chapters"), chapters);
  return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

} // namespace

class MediaFilenameFuzzTest : public QObject {
  Q_OBJECT

private slots:
  void parseSeasonEpisodeIsTotalAndSane();
  void parseSeasonEpisodeRoundTripsThroughItsCode();
  void parseSeasonEpisodeKeepsTheTokenItWasBuiltFrom();
  void aspectRatiosAndResolutionsAreNotEpisodeCodes();
  void episodeMarkersResolveTheirSeasonFolder();
  void showTitleNeverKeepsTheEpisodeCode();
  void showTitlePreservesMoviePartSuffix();
  void cleanTitleIsIdempotent();
  void isMediaFileIsCaseInsensitiveAndExtensionBound();
  void resolveIncompleteDownloadOnlyRewritesRealCompletions();
  void parseChaptersJsonSurvivesMutations();
  void textKeysAgreeWithEachOther();
  void nameMatchesTitleIsReflexiveAndToleratesDecoration();
  void movieNameMatchesTitleDistinguishesNumberedFilms();
  void expandUserPathOnlyTouchesTheTildeAndFileUrl();
  void expandIsIdempotentAndKeepsNoVariables();
  void cleanCanonicalIsIdempotent();
  void toDisplayRoundTripsThroughExpandHome();
  void formatBytesKeepsItsValue();
};

void MediaFilenameFuzzTest::parseSeasonEpisodeIsTotalAndSane() {
  using CommonUi::MediaFilenameParser::parseSeasonEpisode;
  FuzzRng rng(kSeed);
  for (int i = 0; i < kNames; ++i) {
    const QString name = randomName(rng);
    const CommonUi::SeasonEpisode parsed = parseSeasonEpisode(name);
    // Whatever the name is, the parser must answer without crashing and stay
    // inside its own contract: a valid result always carries a positive season.
    if (parsed.isValid()) {
      QVERIFY2(parsed.season > 0, qPrintable(name));
      QVERIFY2(parsed.episode >= 0, qPrintable(name));
      QVERIFY2(!parsed.code().isEmpty(), qPrintable(name));
    } else {
      QVERIFY2(!(parsed.season > 0 && parsed.episode >= 0), qPrintable(name));
    }
    // Parsing is a pure function of the name.
    const CommonUi::SeasonEpisode again = parseSeasonEpisode(name);
    QCOMPARE(again.season, parsed.season);
    QCOMPARE(again.episode, parsed.episode);
  }
}

void MediaFilenameFuzzTest::parseSeasonEpisodeRoundTripsThroughItsCode() {
  using CommonUi::MediaFilenameParser::parseSeasonEpisode;
  FuzzRng rng(kSeed ^ 0x11);
  for (int i = 0; i < kNames; ++i) {
    const QString name = randomName(rng);
    const CommonUi::SeasonEpisode parsed = parseSeasonEpisode(name);
    if (!parsed.isValid() || parsed.season > 99 || parsed.episode > 99) {
      continue;
    }
    // code() prints SxxExx; feeding it back must not drift.
    const CommonUi::SeasonEpisode roundTrip =
        parseSeasonEpisode(parsed.code() + QStringLiteral(".mkv"));
    QVERIFY2(roundTrip.isValid(), qPrintable(name));
    QCOMPARE(roundTrip.season, parsed.season);
    QCOMPARE(roundTrip.episode, parsed.episode);
  }
}

void MediaFilenameFuzzTest::parseSeasonEpisodeKeepsTheTokenItWasBuiltFrom() {
  using CommonUi::MediaFilenameParser::parseSeasonEpisode;
  FuzzRng rng(kSeed ^ 0x22);
  for (int i = 0; i < kNames; ++i) {
    const int season = 1 + rng.below(9);
    const int episode = rng.below(100);
    const int tokenKind = rng.below(3);
    // "4x3" is the code this generator would build for season 4 episode 3, but
    // the parser reads it as a video aspect ratio on purpose; skip that pair so
    // the round-trip property stays about real episode codes.
    if (tokenKind == 1 && aspectRatio(season, episode)) {
      continue;
    }
    const QString name = craftedName(rng, season, episode, tokenKind);
    const CommonUi::SeasonEpisode parsed = parseSeasonEpisode(name);
    QVERIFY2(parsed.isValid(), qPrintable(name));
    QCOMPARE(parsed.season, season);
    QCOMPARE(parsed.episode, episode);
  }
}

void MediaFilenameFuzzTest::aspectRatiosAndResolutionsAreNotEpisodeCodes() {
  using CommonUi::MediaFilenameParser::parseSeasonEpisode;
  // Every video aspect ratio and resolution tag that could be read as a
  // cross-format code, in the four decorations a release name uses.
  const QStringList tags = {
      QStringLiteral("4x3"),      QStringLiteral("16x9"),    QStringLiteral("16x10"),
      QStringLiteral("21x9"),     QStringLiteral("1280x720"), QStringLiteral("1920x1080"),
      QStringLiteral("720x480"),  QStringLiteral("640x360"), QStringLiteral("3840x2160"),
  };
  for (const QString &tag : tags) {
    for (const QString &decoration :
         {QStringLiteral(" %1.mkv"), QStringLiteral(" [%1].mkv"),
          QStringLiteral(" (%1).mkv"), QStringLiteral(".%1.mkv")}) {
      const QString name = QStringLiteral("Show") + decoration.arg(tag);
      QVERIFY2(!parseSeasonEpisode(name).isValid(), qPrintable(name));
    }
  }

  // A ratio tag must not shadow a real token that follows it.
  const CommonUi::SeasonEpisode crossFormat = parseSeasonEpisode("Show 16x9 1x02.mkv");
  QVERIFY(crossFormat.isValid());
  QCOMPARE(crossFormat.season, 1);
  QCOMPARE(crossFormat.episode, 2);
  const CommonUi::SeasonEpisode explicitCode = parseSeasonEpisode("Show [4x3] S02E05.mkv");
  QVERIFY(explicitCode.isValid());
  QCOMPARE(explicitCode.season, 2);
  QCOMPARE(explicitCode.episode, 5);

  // A title is still a title: the tag is not an episode code to strip.
  QCOMPARE(CommonUi::MediaFilenameParser::showTitle(QStringLiteral("Show 16x9.mkv")),
           QStringLiteral("Show"));
}

void MediaFilenameFuzzTest::episodeMarkersResolveTheirSeasonFolder() {
  using CommonUi::MediaFilenameParser::parseSeasonEpisode;
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString seasonDir = tempDir.filePath(QStringLiteral("Show/Season 2"));
  QVERIFY(QDir().mkpath(seasonDir));

  const QList<QPair<QString, int>> names = {
      {QStringLiteral("Show E03.mkv"), 3},
      {QStringLiteral("Show Ep. 4.mkv"), 4},
      {QStringLiteral("Show Episode 12.mkv"), 12},
      {QStringLiteral("Show EP05.mkv"), 5},
  };
  for (const auto &[name, episode] : names) {
    const CommonUi::SeasonEpisode parsed = parseSeasonEpisode(seasonDir + '/' + name);
    QVERIFY2(parsed.isValid(), qPrintable(name));
    QCOMPARE(parsed.season, 2);
    QCOMPARE(parsed.episode, episode);
  }

  // The same names outside a season folder cannot resolve a season, and the
  // parser stays total rather than guessing one.
  const QString bareDir = tempDir.filePath(QStringLiteral("Show"));
  QVERIFY(QDir().mkpath(bareDir));
  QVERIFY(!parseSeasonEpisode(bareDir + QStringLiteral("/Show Ep. 4.mkv")).isValid());
  QVERIFY(!parseSeasonEpisode(bareDir + QStringLiteral("/Show Episode 12.mkv")).isValid());

  // A season folder named for the year is not a season number.
  const QString yearDir = tempDir.filePath(QStringLiteral("Show/Season 2024"));
  QVERIFY(QDir().mkpath(yearDir));
  QVERIFY(!parseSeasonEpisode(yearDir + QStringLiteral("/Show E03.mkv")).isValid());
}

void MediaFilenameFuzzTest::showTitleNeverKeepsTheEpisodeCode() {
  using CommonUi::MediaFilenameParser::parseSeasonEpisode;
  using CommonUi::MediaFilenameParser::showTitle;
  FuzzRng rng(kSeed ^ 0x33);
  for (int i = 0; i < kNames; ++i) {
    const int season = 1 + rng.below(9);
    const int episode = rng.below(100);
    const QString name = craftedName(rng, season, episode, 0);
    const QString title = showTitle(name);
    const QString code = parseSeasonEpisode(name).code();
    QVERIFY2(!title.isEmpty(), qPrintable(name));
    // The title is what precedes the code: the code itself and the release tags
    // around it must not leak into it.
    QVERIFY2(!title.contains(code, Qt::CaseInsensitive),
             qPrintable(name + QStringLiteral(" -> ") + title));
    QVERIFY2(!title.contains(QLatin1Char('[')), qPrintable(title));
    QVERIFY2(!title.contains(QLatin1Char(']')), qPrintable(title));
    QCOMPARE(title, title.trimmed());
    QCOMPARE(showTitle(name), title);
  }
}

void MediaFilenameFuzzTest::showTitlePreservesMoviePartSuffix() {
  using CommonUi::MediaFilenameParser::showTitle;
  using CommonUi::MediaFilenameParser::parseSeasonEpisode;

  // Movies with "Part N" or "Part One/Two/Three" suffixes should preserve the
  // part in the title (they are distinct movies, not episodes of the same show).
  const QList<QPair<QString, QString>> cases = {
      {QStringLiteral("Example Novel C.2021.mkv"), QStringLiteral("Example Novel C 2021")},
      {QStringLiteral("Example Novel C.Part.Two.mkv"), QStringLiteral("Example Novel C 2")},
      {QStringLiteral("Example Novel C.Part.2.mkv"), QStringLiteral("Example Novel C 2")},
      {QStringLiteral("Example Novel C.Part.Two.2024.mkv"), QStringLiteral("Example Novel C 2 2024")},
      {QStringLiteral("Movie.Name.Part.Three.mkv"), QStringLiteral("Movie Name 3")},
      {QStringLiteral("Movie.Name.Part.3.mkv"), QStringLiteral("Movie Name 3")},
      {QStringLiteral("Example Novel C.mkv"), QStringLiteral("Example Novel C")},
      {QStringLiteral("Example Novel C.2021.[1080p].mkv"), QStringLiteral("Example Novel C 2021")},
      {QStringLiteral("Example Novel C.Part.Two.[1080p].mkv"), QStringLiteral("Example Novel C 2")},
  };

  for (const auto &[filename, expectedTitle] : cases) {
    const QString title = showTitle(filename);
    QCOMPARE(title, expectedTitle);
    // These are movies, not TV episodes, so parseSeasonEpisode should not find a season/episode.
    QVERIFY2(!parseSeasonEpisode(filename).isValid(), qPrintable(filename));
  }

  // TV shows with season/episode codes should still extract the show title correctly.
  const QList<QPair<QString, QString>> tvCases = {
      {QStringLiteral("Show.S01E02.mkv"), QStringLiteral("Show")},
      {QStringLiteral("Show.1x02.mkv"), QStringLiteral("Show")},
      {QStringLiteral("Show.Season.1.Episode.2.mkv"), QStringLiteral("Show")},
      {QStringLiteral("Show.S01E02.Part.2.mkv"), QStringLiteral("Show")}, // Part after episode code is ignored
  };

  for (const auto &[filename, expectedTitle] : tvCases) {
    const QString title = showTitle(filename);
    QCOMPARE(title, expectedTitle);
    QVERIFY2(parseSeasonEpisode(filename).isValid(), qPrintable(filename));
  }

  // Generic names like "Episode 1" or "Part Two" alone should return empty title.
  QCOMPARE(showTitle(QStringLiteral("Episode.1.mkv")), QString());
  QCOMPARE(showTitle(QStringLiteral("Part.Two.mkv")), QString());
}

void MediaFilenameFuzzTest::cleanTitleIsIdempotent() {
  using CommonUi::MediaFilenameParser::cleanTitle;
  FuzzRng rng(kSeed ^ 0x44);
  for (int i = 0; i < kNames; ++i) {
    const QString name = randomName(rng);
    const QString once = cleanTitle(name);
    QVERIFY2(!once.startsWith(QLatin1Char(' ')), qPrintable(name));
    QVERIFY2(!once.endsWith(QLatin1Char(' ')), qPrintable(name));
    QVERIFY2(!once.contains(QStringLiteral("  ")), qPrintable(name));
    // Already-clean text must survive a second pass untouched, or callers that
    // clean a cleaned name (titles, folder names) drift.
    QCOMPARE(cleanTitle(once), once);
  }
}

void MediaFilenameFuzzTest::isMediaFileIsCaseInsensitiveAndExtensionBound() {
  using CommonUi::MediaFilenameParser::isMediaFile;
  FuzzRng rng(kSeed ^ 0x55);
  for (int i = 0; i < kNames; ++i) {
    const QString name = randomName(rng);
    QCOMPARE(isMediaFile(name.toUpper()), isMediaFile(name));
    QCOMPARE(isMediaFile(name.toLower()), isMediaFile(name));
    // A qBittorrent placeholder classifies like the file it stands for (one
    // suffix only: a name that is already a placeholder cannot become another).
    if (!name.endsWith(QStringLiteral(".!qB"), Qt::CaseInsensitive)) {
      QCOMPARE(isMediaFile(name + QStringLiteral(".!qB")), isMediaFile(name));
    }
    // No dot means no extension to classify.
    const QString extensionless = name.split(QLatin1Char('.')).first();
    if (!extensionless.contains(QLatin1Char('.'))) {
      QCOMPARE(isMediaFile(extensionless), false);
    }
    // Paths classify by their file name, not by their folders.
    if (!name.contains(QLatin1Char('/'))) {
      QCOMPARE(isMediaFile(QStringLiteral("/media/Show.mkv/") + name), isMediaFile(name));
    }
  }
}

void MediaFilenameFuzzTest::resolveIncompleteDownloadOnlyRewritesRealCompletions() {
  using CommonUi::MediaFilenameParser::resolveIncompleteDownload;
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  FuzzRng rng(kSeed ^ 0x66);
  const QStringList stems = {QStringLiteral("Show S01E01"), QStringLiteral("Show - 02"),
                             QStringLiteral("[ExampleGroup] Example Series B - 01v2 [346DABB1]")};
  for (int i = 0; i < 200; ++i) {
    const QString stem = rng.pick(stems);
    const QString placeholder = tempDir.filePath(stem + QStringLiteral(".mkv.!qB"));
    const QString completed = tempDir.filePath(stem + QStringLiteral(".mkv"));
    QFile::remove(placeholder);
    QFile::remove(completed);
    const bool writePlaceholder = rng.chance(60);
    const bool writeCompleted = rng.chance(60);
    if (writePlaceholder) {
      QFile file(placeholder);
      QVERIFY(file.open(QIODevice::WriteOnly));
    }
    if (writeCompleted) {
      QFile file(completed);
      QVERIFY(file.open(QIODevice::WriteOnly));
    }

    QString path = placeholder;
    const bool changed = resolveIncompleteDownload(path);
    // The rewrite happens only when it points at something real: the completed
    // file exists and the placeholder is gone.
    QCOMPARE(changed, writeCompleted && !writePlaceholder);
    if (changed) {
      QCOMPARE(path, completed);
    } else {
      QCOMPARE(path, placeholder);
    }
    QVERIFY2(!path.endsWith(QStringLiteral(".!qB")) || !changed, qPrintable(path));

    // A finished path is left alone.
    QString finishedPath = completed;
    QVERIFY(!resolveIncompleteDownload(finishedPath));
    QCOMPARE(finishedPath, completed);
  }
}

void MediaFilenameFuzzTest::parseChaptersJsonSurvivesMutations() {
  using CommonUi::MediaCli::parseChaptersJson;
  const QByteArray base =
      chaptersJson({QStringLiteral("Chapter 01"), QStringLiteral("ED"), QStringLiteral("Preview")});
  QCOMPARE(parseChaptersJson(base).size(), 3);

  FuzzRng rng(kSeed ^ 0x77);
  for (int i = 0; i < kNames; ++i) {
    QByteArray mutated = base;
    const int edits = 1 + rng.below(4);
    for (int edit = 0; edit < edits && !mutated.isEmpty(); ++edit) {
      const int position = rng.below(mutated.size());
      switch (rng.below(3)) {
      case 0:
        mutated[position] = static_cast<char>(rng.below(256));
        break;
      case 1:
        mutated.remove(position, 1);
        break;
      default:
        mutated.insert(position, static_cast<char>(rng.below(256)));
        break;
      }
    }
    const QList<CommonUi::MediaChapter> chapters = parseChaptersJson(mutated);
    for (const CommonUi::MediaChapter &chapter : chapters) {
      // Whatever survives, the values stay usable: no NaN or infinity from a
      // malformed timestamp string.
      QVERIFY(std::isfinite(chapter.startSeconds));
      QVERIFY(std::isfinite(chapter.endSeconds));
    }
    // Truncated or mangled input must not take the parser down, and the same
    // bytes must always give the same chapters.
    QCOMPARE(parseChaptersJson(mutated).size(), chapters.size());
  }
}

void MediaFilenameFuzzTest::textKeysAgreeWithEachOther() {
  FuzzRng rng(kSeed ^ 0x88);
  for (int i = 0; i < kNames; ++i) {
    const QString value = randomName(rng);
    const QString key = CommonUi::Text::alphanumericKey(value);
    // Letters and digits only, case-folded, and stable under case changes.
    QCOMPARE(key, CommonUi::Text::alphanumericKey(value.toUpper()));
    QCOMPARE(CommonUi::Text::alphanumericKey(key), key);
    for (const QChar character : key) {
      QVERIFY(character.isLetterOrNumber());
    }
    // The word split must describe the same characters as the key.
    const QStringList words = CommonUi::Text::sanitizedWords(value);
    QCOMPARE(words.join(QString()), key);
    for (const QString &word : words) {
      QVERIFY(!word.isEmpty());
      for (const QChar character : word) {
        QVERIFY(character.isLetterOrNumber());
      }
    }
  }
}

void MediaFilenameFuzzTest::nameMatchesTitleIsReflexiveAndToleratesDecoration() {
  FuzzRng rng(kSeed ^ 0x99);
  const QStringList titles = {QStringLiteral("Example Series B"),
                              QStringLiteral("Blade Runner"),
                              QStringLiteral("Monogatari Series Second Season"),
                              QStringLiteral("Show"),
                              QStringLiteral("Example Series A"),
                              QStringLiteral("Example Series I")};
  for (int i = 0; i < 500; ++i) {
    const QString title = rng.pick(titles);
    // A title always matches itself and its own release folder decoration.
    QVERIFY2(CommonUi::Text::nameMatchesTitle(title, title), qPrintable(title));
    QVERIFY2(CommonUi::Text::nameMatchesTitle(QStringLiteral("[ExampleGroup] ") + title, title),
             qPrintable(title));
    QVERIFY2(CommonUi::Text::nameMatchesTitle(title + QStringLiteral(" (2024) [1080p]"), title),
             qPrintable(title));
    QVERIFY2(CommonUi::Text::nameMatchesTitle(title.toLower(), title), qPrintable(title));
    // An unrelated name is not a match.
    QVERIFY2(!CommonUi::Text::nameMatchesTitle(QStringLiteral("Completely Different Thing"), title),
             qPrintable(title));
  }
}

void MediaFilenameFuzzTest::movieNameMatchesTitleDistinguishesNumberedFilms() {
  using CommonUi::Text::movieNameMatchesTitle;
  using CommonUi::Text::nameMatchesTitle;

  // The 2021 film is "Example Novel C" regardless of its release folder decoration.
  const QStringList exampleMovieNames = {
      QStringLiteral("Example Novel C"),
      QStringLiteral("Example Novel C (2021) [2160p] [4K] [WEB] [HDR] [5.1] [YTS.MX]"),
      QStringLiteral("Example Novel C.2021.2160p.4K.WEB.x265.10bit.HDR.AAC5.1-[YTS.MX].mkv"),
  };
  for (const QString &name : exampleMovieNames) {
    QVERIFY2(movieNameMatchesTitle(name, QStringLiteral("Example Novel C")), qPrintable(name));
  }

  // The sequel is its own title: "Example Novel C Part Two" reads as "Example Novel C 2", and it must
  // not answer for the base film (this is the pair the media tree used to merge).
  const QStringList partTwo = {
      QStringLiteral("Example Novel C Part Two (2024) [2160p] [4K] [WEB] [5.1] [YTS.MX]"),
      QStringLiteral("Example Novel C.Part.Two.2024.2160p.4K.WEB.x265.10bit.AAC5.1-[YTS.MX].mkv"),
      QStringLiteral("Example Novel C.Part.2.2160p.mkv"),
      QStringLiteral("Example Novel C 2 (2024) [2160p]"),
  };
  for (const QString &name : partTwo) {
    QVERIFY2(movieNameMatchesTitle(name, QStringLiteral("Example Novel C: Part Two")), qPrintable(name));
    QVERIFY2(movieNameMatchesTitle(name, QStringLiteral("Example Novel C 2")), qPrintable(name));
    QVERIFY2(!movieNameMatchesTitle(name, QStringLiteral("Example Novel C")), qPrintable(name));
  }

  QVERIFY(!movieNameMatchesTitle(QStringLiteral("Example Novel C (2021) [2160p]"),
                                 QStringLiteral("Example Novel C: Part Two")));
  QVERIFY(!movieNameMatchesTitle(QStringLiteral("Example Novel C.Part.Two.2024.mkv"),
                                 QStringLiteral("Example Novel C: Part Three")));
  // A bracketed release-group prefix does not hide the part number.
  QVERIFY(movieNameMatchesTitle(QStringLiteral("[YTS.MX] Example Novel C Part Two (2024) [2160p]"),
                                QStringLiteral("Example Novel C: Part Two")));

  // Series keep the existing heuristic: an episode file still matches its show,
  // and the movie-only rule never changes that.
  QVERIFY(nameMatchesTitle(QStringLiteral("Example Series F S04E28.mkv"),
                           QStringLiteral("Example Series F")));
  QVERIFY(nameMatchesTitle(QStringLiteral("Example Series K Part 2 - 01.mkv"),
                           QStringLiteral("Example Series K")));
}

void MediaFilenameFuzzTest::expandUserPathOnlyTouchesTheTildeAndFileUrl() {
  using CommonUi::PathUtils::expandUserPath;
  FuzzRng rng(kSeed ^ 0xaa);
  const QString home = QDir::homePath();
  for (int i = 0; i < kNames; ++i) {
    const QString tail =
        QStringLiteral("%1/%2 %3")
            .arg(rng.pick(titleParts()), rng.pick(titleParts()), rng.pick(separators())) +
        (rng.chance(30) ? QStringLiteral(" [$name]") : QString());
    // A leading tilde becomes the home directory, once, with nothing else
    // changed (a `$` is part of a log's file name, not a variable).
    const QString expanded = expandUserPath(QStringLiteral("~/") + tail);
    QVERIFY2(expanded.startsWith(home + QLatin1Char('/')), qPrintable(expanded));
    QCOMPARE(expanded.mid(home.size() + 1), expandUserPath(tail));
    QCOMPARE(expandUserPath(expanded), expanded);
    if (tail.contains(QLatin1Char('$'))) {
      QVERIFY(expanded.contains(QLatin1Char('$')));
    }

    // file:// URLs decode to the path they name, including spaces. Surrounding
    // whitespace is trimmed either way, like every other path entry point.
    const QString absolute = QStringLiteral("/tmp/%1").arg(tail).trimmed();
    QCOMPARE(expandUserPath(QStringLiteral("file://") + absolute), absolute);

    // Bare text is only trimmed.
    QCOMPARE(expandUserPath(QStringLiteral("  ") + absolute + QStringLiteral("\t")), absolute);
    QCOMPARE(expandUserPath(QString()), QString());
  }
}

void MediaFilenameFuzzTest::expandIsIdempotentAndKeepsNoVariables() {
  using CommonUi::PathUtils::expand;
  FuzzRng rng(kSeed ^ 0xbb);
  const QString home = QDir::homePath();
  for (int i = 0; i < kNames; ++i) {
    const QString tail =
        QStringLiteral("%1/%2").arg(rng.pick(titleParts()), rng.pick(titleParts()));
    const QString raw = QStringLiteral("  ~/%1 ").arg(tail);
    const QString once = expand(raw);
    QVERIFY2(once.startsWith(home + QLatin1Char('/')), qPrintable(once));
    QVERIFY2(!once.endsWith(QLatin1Char(' ')), qPrintable(once));
    QCOMPARE(once, QDir::cleanPath(once));
    // A second expansion finds nothing left to expand.
    QCOMPARE(expand(once), once);

    // Unset variables disappear instead of leaving `$NAME` in the path.
    const QString withVariable = expand(QStringLiteral("/tmp/$FUZZ_UNSET_VARIABLE/%1").arg(tail));
    QVERIFY2(!withVariable.contains(QStringLiteral("$FUZZ_UNSET_VARIABLE")),
             qPrintable(withVariable));
  }
}

void MediaFilenameFuzzTest::cleanCanonicalIsIdempotent() {
  using CommonUi::PathUtils::cleanCanonical;
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  FuzzRng rng(kSeed ^ 0xcc);
  for (int i = 0; i < 300; ++i) {
    const QString folder = tempDir.filePath(QStringLiteral("f%1").arg(i));
    const bool create = rng.chance(60);
    if (create) {
      QVERIFY(QDir().mkpath(folder));
    }
    const QString path = folder + QStringLiteral("/../f%1/./file.mkv").arg(i);
    const QString cleaned = cleanCanonical(path);
    // Whatever it answers, a second pass must not change it and it never keeps
    // a dot segment.
    QCOMPARE(cleanCanonical(cleaned), cleaned);
    if (!cleaned.isEmpty()) {
      QVERIFY2(!cleaned.contains(QStringLiteral("/./")), qPrintable(cleaned));
      QVERIFY2(!cleaned.contains(QStringLiteral("/../")), qPrintable(cleaned));
    }
    QCOMPARE(cleanCanonical(QStringLiteral("   ")), QString());
  }
}

void MediaFilenameFuzzTest::toDisplayRoundTripsThroughExpandHome() {
  using CommonUi::PathUtils::expandHome;
  using CommonUi::PathUtils::toDisplay;
  FuzzRng rng(kSeed ^ 0xdd);
  for (int i = 0; i < kNames; ++i) {
    const QString tail =
        QStringLiteral("%1/%2").arg(rng.pick(titleParts()), rng.pick(titleParts()));
    const QString home = QDir::homePath();
    const QString display = toDisplay(home + QLatin1Char('/') + tail);
    QVERIFY2(display.startsWith(QStringLiteral("~/")), qPrintable(display));
    QCOMPARE(expandHome(display), home + QLatin1Char('/') + tail);
    QCOMPARE(toDisplay(home), QStringLiteral("~"));

    // Paths outside the home directory are shown as they are.
    const QString outside = QStringLiteral("/media/%1").arg(tail);
    QCOMPARE(toDisplay(outside), outside);
    QCOMPARE(expandHome(outside), outside);
  }
}

void MediaFilenameFuzzTest::formatBytesKeepsItsValue() {
  using CommonUi::PathUtils::formatBytes;
  FuzzRng rng(kSeed ^ 0xee);
  static const QRegularExpression formatted(QStringLiteral(R"(^(\d+(?:\.\d+)?) (B|KB|MB|GB)$)"));
  for (int i = 0; i < kNames; ++i) {
    const quint64 bytes = (static_cast<quint64>(rng.next()) << 20) ^ rng.next();
    const QString text = formatBytes(bytes);
    const QRegularExpressionMatch match = formatted.match(text);
    QVERIFY2(match.hasMatch(), qPrintable(text));
    const double value = match.captured(1).toDouble();
    const QString unit = match.captured(2);
    double scale = 1.0;
    if (unit == QStringLiteral("KB")) {
      scale = 1024.0;
    } else if (unit == QStringLiteral("MB")) {
      scale = 1024.0 * 1024.0;
    } else if (unit == QStringLiteral("GB")) {
      scale = 1024.0 * 1024.0 * 1024.0;
    }
    // The printed number must stay the same size as the input, within the
    // rounding the unit allows.
    const double ratio = static_cast<double>(bytes) / (value * scale);
    QVERIFY2(std::abs(ratio - 1.0) < 0.02, qPrintable(text));
  }
}

QTEST_MAIN(MediaFilenameFuzzTest)
#include "media_filename_fuzz_test.moc"
