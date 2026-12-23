#include "library/kindlelibrary.h"

#include "fuzz_sandbox.h"

#include <common-qt/widgets.h>

namespace {

void ensureQtApp() { FuzzSandbox::ensureQtApp(); }

void verifyDumpBooks(const QList<KindleBook> &books) {
  static const QRegularExpression idAlphabet(QStringLiteral("^kindle:[a-z0-9:-]+$"));
  QSet<QString> seenIds;
  for (const KindleBook &book : books) {
    if (book.fileName.isEmpty() || !idAlphabet.match(book.id).hasMatch() ||
        seenIds.contains(book.id)) {
      __builtin_trap();
    }
    seenIds.insert(book.id);
    const MediaItem item = KindleLibrary::toMediaItem(book);
    if (item.type != QLatin1String("book") || item.id != book.id) {
      __builtin_trap();
    }
  }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  if (size > 1024 * 1024) {
    return 0;
  }
  ensureQtApp();

  const QByteArray bytes(reinterpret_cast<const char *>(data), static_cast<qsizetype>(size));
  const QString text = QString::fromUtf8(bytes);

  KindleBook emptyBook;
  Q_UNUSED(KindleLibrary::parseKoreaderMetadata(text, &emptyBook));

  KindleBook namedBook;
  namedBook.fileName = QStringLiteral("Fuzz Book.epub");
  Q_UNUSED(KindleLibrary::parseKoreaderMetadata(text, &namedBook));

  verifyDumpBooks(KindleLibrary::booksFromDump(bytes, QStringLiteral("/mnt/us/documents")));

  // Also wrap the input inside the @@BOOKS/@@END framing so mutations explore
  // sidecar matching even without discovering the marker tokens from scratch.
  const QByteArray framed = QByteArrayLiteral("@@BOOKS\n./Fuzz Book.epub\n@@END\n" 
                                              "./Fuzz Book.sdr/metadata.epub.lua\n") +
                            bytes;
  verifyDumpBooks(KindleLibrary::booksFromDump(framed, QStringLiteral("/mnt/us/documents")));

  Q_UNUSED(KindleLibrary::remoteCommand(text));
  return 0;
}
