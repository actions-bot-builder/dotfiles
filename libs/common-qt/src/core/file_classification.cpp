#include <common-qt/file_classification.h>

#include <QFile>
#include <QMimeDatabase>
#include <QMimeType>

#include <algorithm>
#include <array>

namespace CommonUi::FileClassification {
namespace {

template <std::size_t N>
bool containsExtension(QStringView extension,
                       const std::array<QLatin1StringView, N> &extensions) {
  return std::any_of(extensions.begin(), extensions.end(),
                     [extension](QLatin1StringView candidate) {
                       return extension.compare(candidate,
                                                Qt::CaseInsensitive) == 0;
                     });
}

constexpr std::array kVideoExtensions{
    QLatin1StringView("mp4"),  QLatin1StringView("mkv"),
    QLatin1StringView("avi"),  QLatin1StringView("mov"),
    QLatin1StringView("webm"), QLatin1StringView("flv"),
    QLatin1StringView("wmv"),  QLatin1StringView("m4v"),
    QLatin1StringView("ts"),   QLatin1StringView("m2ts"),
    QLatin1StringView("mts"),  QLatin1StringView("mpg"),
    QLatin1StringView("mpeg"), QLatin1StringView("vob"),
    QLatin1StringView("ogv"),  QLatin1StringView("3gp"),
    QLatin1StringView("divx")};

constexpr std::array kAudioExtensions{
    QLatin1StringView("mp3"),  QLatin1StringView("flac"),
    QLatin1StringView("ogg"),  QLatin1StringView("opus"),
    QLatin1StringView("oga"),  QLatin1StringView("m4a"),
    QLatin1StringView("aac"),  QLatin1StringView("wav"),
    QLatin1StringView("wave"), QLatin1StringView("aif"),
    QLatin1StringView("aiff"), QLatin1StringView("wma"),
    QLatin1StringView("ape"),  QLatin1StringView("wv"),
    QLatin1StringView("m4b")};

} // namespace

bool isVideoExtension(QStringView extension) {
  return containsExtension(extension, kVideoExtensions);
}

bool isAudioExtension(QStringView extension) {
  return containsExtension(extension, kAudioExtensions);
}

bool sharesVideoAndTextExtension(QStringView extension) {
  return extension.compare(QLatin1StringView("ts"), Qt::CaseInsensitive) == 0 ||
         extension.compare(QLatin1StringView("mts"), Qt::CaseInsensitive) == 0;
}

bool isTextFile(const QString &path) {
  // MatchContent ignores the name, so transport streams resolve to video/mp2t
  // while TypeScript resolves to a text type despite sharing the suffix.
  const QMimeType mime =
      QMimeDatabase().mimeTypeForFile(path, QMimeDatabase::MatchContent);
  if (mime.inherits(QStringLiteral("text/plain"))) {
    return true;
  }

  // Empty files and data without a magic signature have no text MIME. A NUL
  // byte marks binary data; without one the file is still text.
  if (mime.name() != QLatin1String("application/octet-stream") &&
      mime.name() != QLatin1String("application/x-zerosize")) {
    return false;
  }
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    return false;
  }
  return !file.read(4096).contains('\0');
}

} // namespace CommonUi::FileClassification
