#pragma once

#include <common-qt/file_preview_pane.h>

namespace CommonUi {

/// Factory implemented by the optional common-qt-preview-audio target.
FilePreviewAudioBinding createFilePreviewAudioBinding(QWidget *parent);

} // namespace CommonUi
