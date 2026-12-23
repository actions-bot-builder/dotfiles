#pragma once

#include <QColor>
#include <QImage>
#include <QSize>
#include <QString>

class QLabel;

namespace CommonUi::FilePreviewMedia {

bool canPreviewAsImage(const QString &path);
bool isSvgPath(const QString &path);
bool isVideoFile(const QString &path);
bool isAudioFile(const QString &path);

/// True when `.ts` or `.mts` names both a source file and an MPEG transport
/// stream, the two kinds whose bytes decide how they are previewed.
bool sharesVideoAndTextName(const QString &path);

/// True when `path` carries text, judged by its contents rather than its name.
/// Only consulted to break the tie for `sharesVideoAndTextName()`.
bool isTextFile(const QString &path);
QImage readImageForDisplay(const QString &path, const QSize &maxSize = QSize());

/// The canvas an image needs behind it: white for an SVG whose ink is not
/// already white, invalid ("none") for everything else, because every other
/// preview reads on the surface it sits on.
QColor imageCanvasColour(const QString &path, const QImage &image);

/// Gives `label` that canvas as its own background fill. Colour, not a
/// stylesheet: a canvas is data about the image, and the widget keeps following
/// the theme everywhere else.
void applyImageCanvas(QLabel *label, const QColor &colour);
QImage renderPdfPage(const QString &pdfPath, int page1Based, int targetDim = 1024);
int pdfPageCount(const QString &pdfPath);
QSize availableScreenSize();

} // namespace CommonUi::FilePreviewMedia
