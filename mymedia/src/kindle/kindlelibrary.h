#pragma once

#include "core/models.h"
#include "catalogue/openlibraryclient.h"

#include <QByteArray>
#include <QDateTime>
#include <QList>
#include <QObject>
#include <QString>

#include <functional>

/// One book file on the Kindle, enriched with the reading progress KOReader
/// keeps for it.
struct KindleBook {
  /// Absolute path on the device, e.g. /mnt/us/documents/Example Movie.epub.
  QString devicePath;
  QString fileName;
  /// Watchlist id: stable for the file name, since device files are not
  /// renamed (the watchlist API only accepts [a-z0-9_-:]).
  QString id;
  QString title;
  QString creator;
  QString series;
  /// KOReader's page count for the document; 0 when it never opened the book.
  quint32 pages = 0;
  /// Pages read, derived from KOReader's percent_finished.
  quint32 progress = 0;
  /// KOReader's raw fraction finished, 0..1.
  double percent = 0.0;
  bool finished = false;
  /// KOReader's last reading date (YYYY-MM-DD), empty when unknown.
  QString lastRead;
  /// False for a book KOReader never opened, so there is no progress at all.
  bool hasProgress = false;
};

/// Reads the book list and KOReader metadata over SSH without modifying the device.
class KindleLibrary : public QObject {
  Q_OBJECT
public:
  struct Connection {
    QString host = QStringLiteral("kindle");
    int port = 2222;
    QString user = QStringLiteral("root");
    QString documentsDir = QStringLiteral("/mnt/us/documents");
  };

  using Callback = std::function<void(bool, const QList<KindleBook> &, const QString &)>;

  explicit KindleLibrary(QObject *parent = nullptr);

  void setSshProgram(const QString &program) { m_sshProgram = program; }

  /// Runs one SSH command and parses the result. Never blocks the event loop;
  /// `done` runs once, with `ok` false and a message when the device cannot be
  /// reached (it is unplugged, asleep, or its SSH server is not up).
  void fetch(const Connection &connection, Callback done);

  static bool isBookFileName(const QString &fileName);

  /// `<dir>/<name>.epub` maps to `<dir>/<name>.sdr/metadata.epub.lua`.
  static QString sidecarPathFor(const QString &bookPath);

  /// Watchlist id for a device file: readable slug plus a short stable hash, so
  /// re-imports update the same item and two files never collide.
  static QString bookIdFor(const QString &fileName);

  /// Parses one KOReader `metadata.<ext>.lua`. Returns false when the text is
  /// not a KOReader sidecar at all.
  static bool parseKoreaderMetadata(const QString &lua, KindleBook *book);

  static QList<KindleBook> booksFromDump(const QByteArray &dump, const QString &documentsDir);

  static MediaItem toMediaItem(const KindleBook &book);

  /// The words an automatic OpenLibrary lookup searches for this book. Device
  /// names carry noise that is not the title: a series number ("1. Autumn -
  /// David Moody") and the "<title> -- <author> -- <year> -- … -- Anna's
  /// Archive" tail.
  static QString openLibraryQuery(const KindleBook &book);
  static QString openLibraryQuery(const QString &title, const QString &creator);

  /// Folds `raw` into the search words: no series prefix, no file tail, no
  /// punctuation, lowercase.
  static QString normalizeSearchText(const QString &raw);

  /// Index of the first OpenLibrary result that plausibly names this book, or
  /// -1 when none does. Only results with cover art can be returned: the match
  /// exists to give the imported book a poster. A result whose title does not
  /// closely resemble the device's (its file name is "Title - Author" when
  /// KOReader never opened the book) or whose author contradicts it is not a
  /// match, which is how a wrong edition gets flagged for review.
  static int bestOpenLibraryMatch(const KindleBook &book, const QList<BookSearchResult> &results);

  /// The SSH command fetch() runs; documentsDir is quoted for the remote shell.
  static QString remoteCommand(const QString &documentsDir);

private:
  QString m_sshProgram = QStringLiteral("ssh");
};

Q_DECLARE_METATYPE(KindleBook)
