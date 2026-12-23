#pragma once

#include <QString>
#include <QStringView>

namespace CommonUi::FileClassification {

/// Whether `extension` (without a leading dot) identifies a supported video
/// or audio format. Comparisons are case-insensitive.
bool isVideoExtension(QStringView extension);
bool isAudioExtension(QStringView extension);

/// `.ts` and `.mts` are both source-code and MPEG transport-stream suffixes.
bool sharesVideoAndTextExtension(QStringView extension);

/// Content-based text check used to distinguish ambiguous video suffixes.
/// Empty files are text; unreadable files are not.
bool isTextFile(const QString &path);

} // namespace CommonUi::FileClassification
