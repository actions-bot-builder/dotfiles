#include "core/annasarchiveresolver.h"
#include "media/historyloader.h"
#include "core/ipccommand.h"
#include "library/kindlelibrary.h"
#include "core/models.h"
#include "media/playbackresolver.h"

#include "fuzz_sandbox.h"

#include <common-qt/text_utils.h>
#include <common-qt/widgets.h>

namespace {

void ensureQtApp() { FuzzSandbox::ensureQtApp(); }

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  if (size > 1024 * 1024) {
    return 0;
  }
  ensureQtApp();

  const QByteArray bytes(reinterpret_cast<const char *>(data), static_cast<qsizetype>(size));
  const QString input = QString::fromUtf8(bytes);
  const qsizetype half = input.size() / 2;
  const QString firstHalf = input.left(half);
  const QString secondHalf = input.mid(half);

  Q_UNUSED(HistoryLoader::extractPathFromLine(input));
  Q_UNUSED(HistoryLoader::parseTimestampFromLine(input));
  Q_UNUSED(PlaybackResolver::isCreditsChapterTitle(input));

  const SeasonEpisodeNumber se = PlaybackResolver::seasonEpisodeFromPath(input);
  const QPair<int, int> numbers = seasonEpisodeNumbersFromPath(input);
  const QString code = seasonEpisodeCodeFromPath(input);
  if (se.isValid()) {
    if (numbers.first != se.season || numbers.second != se.episode || code != se.code()) {
      __builtin_trap();
    }
  } else {
    if (numbers.first != 0 || numbers.second != 0 || !code.isEmpty()) {
      __builtin_trap();
    }
  }

  Q_UNUSED(parseMymediaUrl(input));
  Q_UNUSED(parseAddRequestCommand(input));
  Q_UNUSED(resolveAddRequest(firstHalf, secondHalf, {input}));

  Q_UNUSED(KindleLibrary::normalizeSearchText(input));
  Q_UNUSED(KindleLibrary::openLibraryQuery(firstHalf, secondHalf));
  Q_UNUSED(KindleLibrary::sidecarPathFor(input));
  Q_UNUSED(KindleLibrary::isBookFileName(input));

  const QString bookId = KindleLibrary::bookIdFor(input);
  static const QRegularExpression idAlphabet(QStringLiteral("^kindle:[a-z0-9:-]+$"));
  if (!idAlphabet.match(bookId).hasMatch()) {
    __builtin_trap();
  }

  Q_UNUSED(AnnasArchiveResolver::buildSearchUrl(firstHalf, secondHalf, input));
  Q_UNUSED(CommonUi::Text::stripHtml(input));
  Q_UNUSED(normalizeTags({firstHalf, secondHalf}));
  return 0;
}
