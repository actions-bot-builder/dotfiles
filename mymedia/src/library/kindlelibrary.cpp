#include "library/kindlelibrary.h"
#include <common-qt/date_utils.h>

#include <common-qt/prelude.h>

// IMPORTANT: not worth moving into watchlistd.

namespace {

constexpr int kSshTimeoutMs = 25000;
constexpr int kMaxSlugLength = 60;

/// A parsed KOReader sidecar: top-level values plus the members of its first
/// level tables (doc_props, stats, summary, …).
struct LuaTable {
  QHash<QString, QString> top;
  QHash<QString, QHash<QString, QString>> sections;
};

QString unquoted(const QString &raw) {
  QString value = raw.trimmed();
  if (value.endsWith(QLatin1Char(','))) {
    value.chop(1);
  }
  if (value.size() >= 2 && value.startsWith(QLatin1Char('"')) && value.endsWith(QLatin1Char('"'))) {
    value = value.mid(1, value.size() - 2);
    value.replace(QStringLiteral("\\\""), QStringLiteral("\""));
    value.replace(QStringLiteral("\\n"), QStringLiteral("\n"));
    value.replace(QStringLiteral("\\\\"), QStringLiteral("\\"));
  }
  return value;
}

/// KOReader writes a Lua table literal; the handful of fields needed here are
/// flat `["key"] = value` lines, so this reads keys by depth instead of
/// embedding a Lua parser.
LuaTable parseLua(const QString &text) {
  LuaTable table;
  const QRegularExpression openTable(QStringLiteral(R"re(^\["([^"]+)"\] = \{$)re"));
  const QRegularExpression closeTable(QStringLiteral(R"re(^\},?$)re"));
  const QRegularExpression assignment(QStringLiteral(R"re(^\["([^"]+)"\] = (.+)$)re"));

  int depth = 0;
  QString section;
  const QStringList lines = text.split(QLatin1Char('\n'));
  for (const QString &line : lines) {
    const QString trimmed = line.trimmed();
    if (trimmed.isEmpty() || trimmed.startsWith(QStringLiteral("--"))) {
      continue;
    }

    QRegularExpressionMatch match = openTable.match(trimmed);
    if (match.hasMatch()) {
      ++depth;
      if (depth == 1) {
        section = match.captured(1);
      }
      continue;
    }
    if (closeTable.match(trimmed).hasMatch()) {
      if (depth > 0) {
        --depth;
      }
      if (depth == 0) {
        section.clear();
      }
      continue;
    }

    match = assignment.match(trimmed);
    if (!match.hasMatch()) {
      continue;
    }
    const QString key = match.captured(1);
    const QString value = unquoted(match.captured(2));
    if (depth == 0) {
      table.top.insert(key, value);
    } else if (depth == 1 && !section.isEmpty()) {
      table.sections[section].insert(key, value);
    }
  }
  return table;
}

/// KOReader writes "N/A" for metadata a document does not carry.
QString cleaned(const QString &value) {
  const QString trimmed = value.trimmed();
  if (trimmed.isEmpty() || trimmed.compare(QStringLiteral("N/A"), Qt::CaseInsensitive) == 0) {
    return {};
  }
  return trimmed;
}

QString sectionValue(const LuaTable &table, const QString &section, const QString &key) {
  return cleaned(table.sections.value(section).value(key));
}

/// The file name without its last extension, which is how KOReader names the
/// sidecar folder (`Example Movie.kepub.epub` -> `Example Movie.kepub.sdr`).
QString stemOf(const QString &fileName) {
  const int dot = fileName.lastIndexOf(QLatin1Char('.'));
  return dot > 0 ? fileName.left(dot) : fileName;
}

QString normalizedPath(const QString &path) {
  const QString clean = path.startsWith(QStringLiteral("./")) ? path.mid(2) : path;
  return clean;
}

}
KindleLibrary::KindleLibrary(QObject *parent) : QObject(parent) {}

bool KindleLibrary::isBookFileName(const QString &fileName) {
  static const QSet<QString> extensions = {
      QStringLiteral("epub"), QStringLiteral("mobi"),  QStringLiteral("azw"),
      QStringLiteral("azw3"), QStringLiteral("pdf"),   QStringLiteral("fb2"),
      QStringLiteral("fbz"),  QStringLiteral("cbz"),   QStringLiteral("cbr"),
      QStringLiteral("txt"),  QStringLiteral("rtf"),   QStringLiteral("lit"),
      QStringLiteral("djvu"), QStringLiteral("kepub"),
  };
  const QString suffix = QFileInfo(fileName).suffix().toLower();
  if (extensions.contains(suffix)) {
    return true;
  }
  // A `.kepub.epub` book has epub as its last suffix; anything else with that
  // shape is still an EPUB.
  return fileName.endsWith(QStringLiteral(".kepub.epub"), Qt::CaseInsensitive);
}

QString KindleLibrary::sidecarPathFor(const QString &bookPath) {
  const QString suffix = QFileInfo(bookPath).suffix();
  if (suffix.isEmpty()) {
    return {};
  }
  const QString stem = bookPath.left(bookPath.size() - suffix.size() - 1);
  return QStringLiteral("%1.sdr/metadata.%2.lua").arg(stem, suffix);
}

QString KindleLibrary::bookIdFor(const QString &fileName) {
  const QString stem = stemOf(fileName);
  QString slug;
  slug.reserve(stem.size());
  for (const QChar character : stem) {
    const QChar lower = character.toLower();
    const bool keep = (lower >= QLatin1Char('a') && lower <= QLatin1Char('z')) ||
                      (lower >= QLatin1Char('0') && lower <= QLatin1Char('9'));
    if (keep) {
      slug.append(lower);
    } else if (!slug.isEmpty() && !slug.endsWith(QLatin1Char('-'))) {
      slug.append(QLatin1Char('-'));
    }
  }
  while (slug.endsWith(QLatin1Char('-'))) {
    slug.chop(1);
  }
  if (slug.isEmpty()) {
    slug = QStringLiteral("book");
  }
  slug.truncate(kMaxSlugLength);
  while (slug.endsWith(QLatin1Char('-'))) {
    slug.chop(1);
  }

  // The id has to be stable for the file (so re-imports update one item) and
  // unique per file name (so two books that slug the same stay apart). The
  // daemon lowercases ids, so everything here is lowercase already.
  const QByteArray digest =
      QCryptographicHash::hash(fileName.toUtf8(), QCryptographicHash::Sha1).toHex();
  return QStringLiteral("kindle:%1-%2").arg(slug, QString::fromLatin1(digest.left(8)));
}

bool KindleLibrary::parseKoreaderMetadata(const QString &lua, KindleBook *book) {
  if (!book) {
    return false;
  }
  const LuaTable table = parseLua(lua);
  if (table.top.isEmpty() && table.sections.isEmpty()) {
    return false;
  }

  const QString docPath = table.top.value(QStringLiteral("doc_path"));
  if (!book->fileName.isEmpty() && !docPath.isEmpty() &&
      QFileInfo(docPath).fileName().compare(book->fileName, Qt::CaseInsensitive) != 0) {
    // A sidecar that names another document (a stale or moved file) is not this
    // book's progress.
    return false;
  }

  const QString title =
      !sectionValue(table, QStringLiteral("doc_props"), QStringLiteral("title")).isEmpty()
          ? sectionValue(table, QStringLiteral("doc_props"), QStringLiteral("title"))
          : sectionValue(table, QStringLiteral("stats"), QStringLiteral("title"));
  if (!title.isEmpty()) {
    book->title = title;
  }

  const QString authors =
      !sectionValue(table, QStringLiteral("doc_props"), QStringLiteral("authors")).isEmpty()
          ? sectionValue(table, QStringLiteral("doc_props"), QStringLiteral("authors"))
          : sectionValue(table, QStringLiteral("stats"), QStringLiteral("authors"));
  if (!authors.isEmpty()) {
    book->creator = authors;
  }

  const QString series =
      !sectionValue(table, QStringLiteral("doc_props"), QStringLiteral("series")).isEmpty()
          ? sectionValue(table, QStringLiteral("doc_props"), QStringLiteral("series"))
          : sectionValue(table, QStringLiteral("stats"), QStringLiteral("series"));
  if (!series.isEmpty()) {
    book->series = series;
  }

  bool pagesOk = false;
  quint32 pages = table.top.value(QStringLiteral("doc_pages")).toUInt(&pagesOk);
  if (!pagesOk || pages == 0) {
    pages = sectionValue(table, QStringLiteral("stats"), QStringLiteral("pages")).toUInt(&pagesOk);
  }
  if (pagesOk && pages > 0) {
    book->pages = pages;
  }

  bool percentOk = false;
  const double percent = table.top.value(QStringLiteral("percent_finished")).toDouble(&percentOk);
  const QString status = sectionValue(table, QStringLiteral("summary"), QStringLiteral("status"));
  book->hasProgress = true;
  if (percentOk) {
    book->percent = qBound(0.0, percent, 1.0);
  }
  book->finished = percentOk ? book->percent >= 0.995
                             : status.compare(QStringLiteral("complete"), Qt::CaseInsensitive) == 0;
  if (status.compare(QStringLiteral("complete"), Qt::CaseInsensitive) == 0) {
    book->finished = true;
    book->percent = 1.0;
  }
  book->lastRead = sectionValue(table, QStringLiteral("summary"), QStringLiteral("modified"));

  if (book->pages > 0) {
    const quint32 read = static_cast<quint32>(qRound(book->percent * book->pages));
    book->progress = qBound<quint32>(0, read, book->pages);
    if (book->finished) {
      book->progress = book->pages;
    }
  }
  return true;
}

QList<KindleBook> KindleLibrary::booksFromDump(const QByteArray &dump,
                                               const QString &documentsDir) {
  const QStringList lines = QString::fromUtf8(dump).split(QLatin1Char('\n'));

  QStringList bookPaths;
  QHash<QString, QString> metadataByPath;
  int stage = 0;
  QString sidecarPath;
  QString sidecarLua;
  const auto flushSidecar = [&]() {
    if (!sidecarPath.isEmpty()) {
      metadataByPath.insert(normalizedPath(sidecarPath), sidecarLua);
    }
    sidecarPath.clear();
    sidecarLua.clear();
  };

  for (const QString &line : lines) {
    const QString trimmed = line.trimmed();
    if (stage == 0) {
      if (trimmed == QStringLiteral("@@BOOKS")) {
        stage = 1;
      }
      continue;
    }
    if (stage == 1) {
      if (trimmed == QStringLiteral("@@END")) {
        stage = 2;
        continue;
      }
      if (!trimmed.isEmpty()) {
        bookPaths.append(trimmed);
      }
      continue;
    }
    // A sidecar dump is headed by its path; the commentary inside KOReader's
    // file also names that path (`-- /mnt/us/.../metadata.epub.lua`), so only a
    // line that looks like a path starts a record.
    const bool looksLikePath =
        trimmed.startsWith(QStringLiteral("./")) || trimmed.startsWith(QLatin1Char('/'));
    if (looksLikePath && trimmed.endsWith(QStringLiteral(".lua")) &&
        trimmed.contains(QStringLiteral("/metadata."))) {
      flushSidecar();
      sidecarPath = trimmed;
      continue;
    }
    if (!sidecarPath.isEmpty()) {
      sidecarLua += line + QLatin1Char('\n');
    }
  }
  flushSidecar();

  QList<KindleBook> books;
  QSet<QString> seenIds;
  for (const QString &rawPath : bookPaths) {
    const QString relative = normalizedPath(rawPath);
    const QString fileName = QFileInfo(relative).fileName();
    if (fileName.isEmpty() || !isBookFileName(fileName)) {
      continue;
    }

    KindleBook book;
    book.fileName = fileName;
    book.devicePath = documentsDir.endsWith(QLatin1Char('/'))
                          ? documentsDir + relative
                          : documentsDir + QLatin1Char('/') + relative;
    book.id = bookIdFor(fileName);
    book.title = stemOf(fileName);
    // A kepub keeps its format inside the file stem ("Example Movie.kepub"), which is
    // not part of the title and would only confuse the catalogue search. The id
    // is left alone so existing imports keep updating the same item.
    if (book.title.endsWith(QStringLiteral(".kepub"), Qt::CaseInsensitive)) {
      book.title.chop(6);
    }
    if (seenIds.contains(book.id)) {
      continue;
    }

    const QString sidecar = normalizedPath(sidecarPathFor(relative));
    QString lua = metadataByPath.value(sidecar);
    if (lua.isEmpty()) {
      // Case differences between a file and its sidecar happen after a rename
      // on a case-insensitive filesystem; match those tolerantly.
      for (auto it = metadataByPath.cbegin(); it != metadataByPath.cend(); ++it) {
        if (it.key().compare(sidecar, Qt::CaseInsensitive) == 0) {
          lua = it.value();
          break;
        }
      }
    }
    if (!lua.isEmpty()) {
      parseKoreaderMetadata(lua, &book);
    }

    seenIds.insert(book.id);
    books.append(book);
  }

  std::sort(books.begin(), books.end(), [](const KindleBook &a, const KindleBook &b) {
    const int byTitle = QString::compare(a.title, b.title, Qt::CaseInsensitive);
    return byTitle != 0 ? byTitle < 0 : a.fileName < b.fileName;
  });
  return books;
}

QString KindleLibrary::remoteCommand(const QString &documentsDir) {
  // Single quotes for the remote shell, with embedded ones escaped so a path
  // containing an apostrophe cannot end the quoting.
  QString quotedDir = documentsDir.trimmed();
  quotedDir.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
  return QStringLiteral(
             "cd '%1' && printf '@@BOOKS\\n' && find . -maxdepth 3 -type f -print && "
             "printf '@@END\\n' && find . -maxdepth 4 -type f -name 'metadata.*.lua' -print "
             "-exec cat {} \\;")
      .arg(quotedDir);
}

void KindleLibrary::fetch(const Connection &connection, Callback done) {
  auto finishOnce = std::make_shared<bool>(false);
  auto *process = new QProcess(this);
  process->setProgram(m_sshProgram);
  process->setArguments({QStringLiteral("-o"), QStringLiteral("BatchMode=yes"),
                         QStringLiteral("-o"), QStringLiteral("ConnectTimeout=8"),
                         QStringLiteral("-p"), QString::number(connection.port),
                         QStringLiteral("%1@%2").arg(connection.user, connection.host),
                         remoteCommand(connection.documentsDir)});

  const QString documentsDir = connection.documentsDir;
  const auto fail = [process, done, finishOnce](const QString &message) {
    if (*finishOnce) {
      return;
    }
    *finishOnce = true;
    process->deleteLater();
    if (done) {
      done(false, {}, message);
    }
  };

  connect(process, &QProcess::errorOccurred, this, [process, fail](QProcess::ProcessError error) {
    if (error == QProcess::FailedToStart) {
      fail(QStringLiteral("Could not run %1: is an SSH client installed?").arg(process->program()));
    }
  });
  connect(
      process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
      [process, documentsDir, done, finishOnce, fail](int exitCode, QProcess::ExitStatus status) {
        if (*finishOnce) {
          return;
        }
        const QByteArray output = process->readAllStandardOutput();
        const QString errorText = QString::fromUtf8(process->readAllStandardError()).trimmed();
        if (status != QProcess::NormalExit) {
          fail(errorText.isEmpty() ? QStringLiteral("The connection to the Kindle was interrupted.")
                                   : errorText);
          return;
        }
        if (exitCode != 0) {
          fail(errorText.isEmpty() ? QStringLiteral("ssh exited with code %1.").arg(exitCode)
                                   : errorText);
          return;
        }
        if (!output.contains("@@BOOKS")) {
          fail(QStringLiteral("Unexpected reply from the Kindle; is %1 a readable folder?")
                   .arg(documentsDir));
          return;
        }
        *finishOnce = true;
        process->deleteLater();
        if (done) {
          done(true, booksFromDump(output, documentsDir), QString());
        }
      });

  // A device that vanished mid-session can leave ssh waiting on a socket.
  QTimer::singleShot(kSshTimeoutMs, process, [process]() {
    if (process->state() != QProcess::NotRunning) {
      process->kill();
    }
  });

  process->start();
}

QString KindleLibrary::normalizeSearchText(const QString &raw) {
  QString text = raw;

  // Downloaded names are "title -- author -- <year> -- <publisher> -- <hash> --
  // Anna's Archive", so only the first two fields are search terms.
  static const QRegularExpression archiveName(QStringLiteral(R"(--\s*anna['’]?s\s+archive\b)"),
                                              QRegularExpression::CaseInsensitiveOption);
  // "title -- author -- 1965 -- publisher": the year starts the tail.
  static const QRegularExpression yearTail(QStringLiteral(R"((?:^|\s)(?:1[89]|20)\d{2}\s*--\s*)"));
  // The same tail without a year, still ending in the archive marker.
  static const QRegularExpression archiveTail(
      QStringLiteral(R"(\s*--\s*anna['’]?s\s+archive\b.*\z)"),
      QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression dashes(QStringLiteral(R"(\s+--\s+)"));
  static const QRegularExpression digits(QStringLiteral(R"(\d)"));
  // "1." numbers the series, but 1984 and 2001 are titles: only 1-3 digits
  // followed by the dot are a prefix.
  static const QRegularExpression seriesPrefix(QStringLiteral(R"(^\s*\d{1,3}\.\s+)"));

  if (archiveName.match(text).hasMatch()) {
    const QStringList fields = text.split(dashes, Qt::SkipEmptyParts);
    QString title = fields.value(0).trimmed();
    const QString author = fields.value(1).trimmed();
    // A segment with digits is series/edition data, not an author.
    if (!author.isEmpty() && !author.contains(digits)) {
      title += QLatin1Char(' ') + author;
    }
    text = title;
  } else {
    const QRegularExpressionMatch tail = yearTail.match(text);
    if (tail.hasMatch()) {
      text.truncate(tail.capturedStart());
    }
    text.remove(archiveTail);
  }
  text.remove(seriesPrefix);

  // Punctuation separates words: "sci-fi" becomes "sci fi".
  QString spaced;
  spaced.reserve(text.size());
  for (const QChar character : std::as_const(text)) {
    if (character.isLetterOrNumber()) {
      spaced.append(character);
    } else if (!spaced.isEmpty() && !spaced.endsWith(QLatin1Char(' '))) {
      spaced.append(QLatin1Char(' '));
    }
  }
  return spaced.simplified().toLower();
}

QString KindleLibrary::openLibraryQuery(const KindleBook &book) {
  // KOReader never opened the book: the file name is all there is.
  const QString title = book.title.trimmed().isEmpty() ? stemOf(book.fileName) : book.title;
  return openLibraryQuery(title, book.creator);
}

QString KindleLibrary::openLibraryQuery(const QString &title, const QString &creator) {
  const QString normalizedTitle = normalizeSearchText(title);
  const QString normalizedCreator = normalizeSearchText(creator);
  if (normalizedTitle.isEmpty()) {
    return normalizedCreator;
  }
  // Don't repeat an author the file name already carries.
  if (normalizedCreator.isEmpty() || normalizedTitle.contains(normalizedCreator)) {
    return normalizedTitle;
  }
  return normalizedTitle + QLatin1Char(' ') + normalizedCreator;
}

int KindleLibrary::bestOpenLibraryMatch(const KindleBook &book,
                                        const QList<BookSearchResult> &results) {
  const auto key = [](const QString &value) { return CommonUi::Text::alphanumericKey(value); };
  const auto similarTitle = [](const QString &wanted, const QString &candidate) {
    const QString a = CommonUi::Text::alphanumericKey(wanted);
    const QString b = CommonUi::Text::alphanumericKey(candidate);
    if (a.isEmpty() || b.isEmpty()) {
      return false;
    }
    if (a == b) {
      return true;
    }
    // Edition metadata may append a series name, so require substantial title
    // overlap instead of accepting any raw prefix.
    const QString shorter = a.size() <= b.size() ? a : b;
    const QString longer = a.size() <= b.size() ? b : a;
    if (shorter.size() < 4) {
      return false;
    }
    return longer.contains(shorter) && shorter.size() * 2 >= longer.size();
  };
  const auto similarAuthor = [&key](const QString &wanted, const QString &candidate) {
    if (key(wanted) == key(candidate)) {
      return true;
    }
    // One matching name (usually the surname) is enough: "J. L. Bourne" and
    // "J.L. Bourne" differ only in punctuation, and a middle initial can be
    // absent on one side.
    for (const QString &word :
         wanted.split(QRegularExpression(QStringLiteral("[^\\p{L}\\p{N}]+")), Qt::SkipEmptyParts)) {
      const QString token = key(word);
      if (token.size() >= 3 && key(candidate).contains(token)) {
        return true;
      }
    }
    return false;
  };

  for (int i = 0; i < results.size(); ++i) {
    const BookSearchResult &result = results.at(i);
    // Without cover art the match cannot serve its purpose.
    if (result.coverUrl.trimmed().isEmpty()) {
      continue;
    }
    // A book KOReader never opened keeps the file name's "Title - Author",
    // which the catalogue result does not repeat.
    bool titleOk = similarTitle(book.title, result.title);
    const int separator = book.title.lastIndexOf(QStringLiteral(" - "));
    if (!titleOk && separator > 0) {
      titleOk = similarTitle(book.title.left(separator), result.title);
    }
    if (!titleOk) {
      continue;
    }
    if (!book.creator.trimmed().isEmpty() && !result.author.trimmed().isEmpty() &&
        !similarAuthor(book.creator, result.author)) {
      continue;
    }
    return i;
  }
  return -1;
}

MediaItem KindleLibrary::toMediaItem(const KindleBook &book) {
  MediaItem item;
  item.id = book.id;
  item.type = QStringLiteral("book");
  item.title = book.title.trimmed().isEmpty() ? book.fileName : book.title.trimmed();
  item.creator = book.creator;
  item.unitName = QStringLiteral("Page");
  item.addedAt = QDateTime::currentDateTimeUtc();
  if (book.pages > 0) {
    item.totalUnits = book.pages;
  }
  if (book.progress > 0) {
    item.progress = book.progress;
  }
  if (book.finished) {
    QDateTime completedAt = CommonUi::Dates::instant(book.lastRead);
    if (!completedAt.isValid()) {
      completedAt = QDateTime::currentDateTimeUtc();
    }
    item.completedAt = completedAt;
  }
  return item;
}
