#include "file_preview_media.h"

#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImageReader>
#include <QLabel>
#include <QMimeDatabase>
#include <QPalette>
#include <QProcess>
#include <QRegularExpression>
#include <QScreen>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QCursor>

#include <algorithm>

namespace CommonUi::FilePreviewMedia {

// Qt's image plugins (kimageformats, qt6-svg) make formats such as PSD, SVG and
// XCF available at runtime. QImageReader knows which of them are installed, so
// previewability is decided by the reader rather than by a hardcoded extension
// list that would silently fall back to the text view.
bool canPreviewAsImage(const QString &path) {
  if (QFileInfo(path).suffix().compare(QLatin1String("pdf"), Qt::CaseInsensitive) == 0) {
    return false;
  }
  QImageReader reader(path);
  return reader.canRead();
}

bool isSvgPath(const QString &path) {
  const QString suffix = QFileInfo(path).suffix().toLower();
  return suffix == QStringLiteral("svg") || suffix == QStringLiteral("svgz");
}

namespace {

QString nameWithoutPartialSuffix(QString path) {
  if (path.endsWith(QStringLiteral(".!qB"), Qt::CaseInsensitive)) {
    path.chop(4);
  }
  return path;
}

} // namespace

bool isVideoFile(const QString &path) {
  const QString ext = QFileInfo(nameWithoutPartialSuffix(path)).suffix().toLower();
  static const QSet<QString> videoExtensions = {
      QStringLiteral("mp4"),  QStringLiteral("mkv"),  QStringLiteral("avi"),
      QStringLiteral("mov"),  QStringLiteral("webm"), QStringLiteral("flv"),
      QStringLiteral("wmv"),  QStringLiteral("m4v"),  QStringLiteral("ts"),
      QStringLiteral("m2ts"), QStringLiteral("mts"),  QStringLiteral("mpg"),
      QStringLiteral("mpeg"), QStringLiteral("vob"),  QStringLiteral("ogv"),
      QStringLiteral("3gp")
  };
  return videoExtensions.contains(ext);
}

bool isAudioFile(const QString &path) {
  const QString ext = QFileInfo(nameWithoutPartialSuffix(path)).suffix().toLower();
  static const QSet<QString> audioExtensions = {
      QStringLiteral("mp3"),  QStringLiteral("flac"), QStringLiteral("ogg"),
      QStringLiteral("opus"), QStringLiteral("oga"),  QStringLiteral("m4a"),
      QStringLiteral("aac"),  QStringLiteral("wav"),  QStringLiteral("wave"),
      QStringLiteral("aif"),  QStringLiteral("aiff"), QStringLiteral("wma"),
      QStringLiteral("ape"),  QStringLiteral("wv"),   QStringLiteral("m4b")
  };
  return audioExtensions.contains(ext);
}

bool sharesVideoAndTextName(const QString &path) {
  const QString ext = QFileInfo(nameWithoutPartialSuffix(path)).suffix().toLower();
  return ext == QStringLiteral("ts") || ext == QStringLiteral("mts");
}

bool isTextFile(const QString &path) {
  // MatchContent ignores the name, so a transport stream resolves to
  // video/mp2t while TypeScript resolves to a text type even when both are
  // named .ts or .mts.
  const QMimeType mime =
      QMimeDatabase().mimeTypeForFile(path, QMimeDatabase::MatchContent);
  if (mime.inherits(QStringLiteral("text/plain"))) {
    return true;
  }

  // Empty files and data without a magic signature have no text MIME. Read a
  // small sample instead: a NUL byte marks binary data, which is how an actual
  // transport stream that the MIME matcher did not recognise is kept as video.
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

// Icons are often exported as white paths on a transparent canvas. On the dark
// preview surface those are visible, while a normal dark/coloured drawing is
// not. Inspect the rendered pixels rather than the XML: it covers `fill`,
// `stroke`, CSS and gradients without parsing SVG by hand. Fully transparent
// pixels are ignored, so only what the user can actually see decides.
bool hasOnlyWhiteInk(const QImage &image) {
  if (image.isNull()) {
    return false;
  }
  const QImage argb = image.convertToFormat(QImage::Format_ARGB32);
  bool sawVisiblePixel = false;
  for (int y = 0; y < argb.height(); ++y) {
    const auto *line = reinterpret_cast<const QRgb *>(argb.constScanLine(y));
    for (int x = 0; x < argb.width(); ++x) {
      const QRgb pixel = line[x];
      if (qAlpha(pixel) < 8) {
        continue;
      }
      sawVisiblePixel = true;
      if (qRed(pixel) < 240 || qGreen(pixel) < 240 || qBlue(pixel) < 240) {
        return false;
      }
    }
  }
  return sawVisiblePixel;
}

/// SVGs with white-only ink need the dark preview surface; every other SVG
/// gets a white canvas so dark and coloured artwork stays legible.
QColor imageCanvasColour(const QString &path, const QImage &image) {
  if (isSvgPath(path) && !hasOnlyWhiteInk(image)) {
    return QColor(Qt::white);
  }
  return QColor();
}

void applyImageCanvas(QLabel *label, const QColor &colour) {
  if (!label) {
    return;
  }
  // An opaque canvas is the label's own fill; without one it stays see-through
  // and the pane (or the dialog's surface) shows behind the artwork.
  const bool opaque = colour.isValid() && colour.alpha() > 0;
  label->setAutoFillBackground(opaque);
  if (opaque) {
    QPalette palette = label->palette();
    palette.setColor(QPalette::Window, colour);
    label->setPalette(palette);
  }
}

// Raster formats are read at their intrinsic size. Vector formats are rendered
// at the requested size so they stay sharp instead of being upscaled from a
// tiny intrinsic bitmap.
QImage readImageForDisplay(const QString &path, const QSize &maxSize) {
  QImageReader reader(path);
  reader.setAutoTransform(true);
  if (!reader.canRead()) {
    return {};
  }

  const QByteArray format = reader.format();
  if (format == "svg" || format == "svgz") {
    const QSize intrinsic = reader.size();
    if (!intrinsic.isEmpty()) {
      const QSize target = maxSize.isValid() && !maxSize.isEmpty() ? maxSize : QSize(2048, 2048);
      reader.setScaledSize(intrinsic.scaled(target, Qt::KeepAspectRatio));
    }
  }

  return reader.read();
}

QImage renderPdfWithPdftoppm(const QString &pdfPath, int page1Based, int targetDim = 1024) {
  if (QStandardPaths::findExecutable(QStringLiteral("pdftoppm")).isEmpty()) {
    return {};
  }
  QTemporaryDir tempDir;
  if (!tempDir.isValid()) {
    return {};
  }
  const QString outPrefix = tempDir.filePath(QStringLiteral("page"));
  QProcess proc;
  QStringList args;
  args << QStringLiteral("-jpeg") << QStringLiteral("-singlefile") << QStringLiteral("-f")
       << QString::number(page1Based) << QStringLiteral("-l") << QString::number(page1Based)
       << QStringLiteral("-scale-to") << QString::number(targetDim) << pdfPath << outPrefix;
  proc.start(QStringLiteral("pdftoppm"), args);
  if (!proc.waitForStarted(1500) || !proc.waitForFinished(6000)) {
    proc.kill();
    return {};
  }
  const QString outPath = tempDir.filePath(QStringLiteral("page.jpg"));
  QImage img(outPath);
  return img;
}

QImage renderPdfWithGs(const QString &pdfPath, int page1Based, int targetDim = 1024) {
  if (QStandardPaths::findExecutable(QStringLiteral("gs")).isEmpty()) {
    return {};
  }
  const int dpi = std::clamp((targetDim * 72) / 800, 72, 300);
  QProcess proc;
  QStringList args;
  args << QStringLiteral("-sDEVICE=jpeg")
       << QStringLiteral("-dFirstPage=") + QString::number(page1Based)
       << QStringLiteral("-dLastPage=") + QString::number(page1Based)
       << QStringLiteral("-r") + QString::number(dpi) << QStringLiteral("-q")
       << QStringLiteral("-dNOPAUSE") << QStringLiteral("-dBATCH") << QStringLiteral("-dSAFER")
       << QStringLiteral("-sOutputFile=-") << pdfPath;
  proc.start(QStringLiteral("gs"), args);
  if (!proc.waitForStarted(1500) || !proc.waitForFinished(6000)) {
    proc.kill();
    return {};
  }
  QImage img;
  img.loadFromData(proc.readAllStandardOutput(), "JPEG");
  return img;
}

QImage renderPdfPage(const QString &pdfPath, int page1Based, int targetDim) {
  QImage img = renderPdfWithPdftoppm(pdfPath, page1Based, targetDim);
  if (!img.isNull()) {
    return img;
  }
  return renderPdfWithGs(pdfPath, page1Based, targetDim);
}

int pdfPageCount(const QString &pdfPath) {
  if (!QStandardPaths::findExecutable(QStringLiteral("pdfinfo")).isEmpty()) {
    QProcess proc;
    proc.start(QStringLiteral("pdfinfo"), {pdfPath});
    if (proc.waitForStarted(1000) && proc.waitForFinished(2000)) {
      const QString out = QString::fromUtf8(proc.readAllStandardOutput());
      for (const QString &line : out.split(QLatin1Char('\n'))) {
        if (line.startsWith(QStringLiteral("Pages:"))) {
          const int pages = line.mid(6).trimmed().toInt();
          if (pages > 0) {
            return pages;
          }
        }
      }
    }
  }

  QFile file(pdfPath);
  if (file.open(QIODevice::ReadOnly)) {
    const qint64 size = file.size();
    file.seek(std::max<qint64>(0, size - 65536));
    const QByteArray tail = file.readAll();
    static const QRegularExpression countRegex(QStringLiteral(R"(/Count\s+(\d+))"));
    auto it = countRegex.globalMatch(QString::fromLatin1(tail));
    int maxCount = 1;
    while (it.hasNext()) {
      const int count = it.next().captured(1).toInt();
      if (count > maxCount) {
        maxCount = count;
      }
    }
    if (maxCount > 1) {
      return maxCount;
    }
  }

  return 1;
}

QSize availableScreenSize() {
  QScreen *screen = QGuiApplication::screenAt(QCursor::pos());
  if (!screen) {
    screen = QGuiApplication::primaryScreen();
  }
  return screen ? screen->availableSize() - QSize(40, 60) : QSize(1920, 1080);
}

} // namespace CommonUi::FilePreviewMedia
