#include "mainwindow.h"

#include "cliplistmodel.h"
#include "clip_text_utils.h"

#include <common-qt/core.h>
#include <common-qt/design_tokens.h>
#include <common-qt/ui.h>
#include <common-qt/syntax_highlighter.h>
#include <common-qt/widgets.h>

#include <QScrollBar>
#include <QTextCursor>
#include <optional>

namespace {

QImage fittedThumbnail(const QImage &image,
                       int width = CommonUi::DesignTokens::List::ThumbnailWidth,
                       int height = CommonUi::DesignTokens::List::ThumbnailHeight) {
    if (image.isNull()) {
        return {};
    }
    const QImage scaled = image.scaled(width, height, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    QImage canvas(width, height, QImage::Format_ARGB32_Premultiplied);
    canvas.fill(Qt::transparent);
    QPainter painter(&canvas);
    painter.drawImage((width - scaled.width()) / 2, (height - scaled.height()) / 2, scaled);
    painter.end();
    return canvas;
}

/// Local path a text entry points at, or an empty string. Only a single
/// absolute path is considered, so arbitrary text that happens to name a
/// local file or folder is never mistaken for a navigation target.
QString localPathFromText(const QString &text) {
    QString path = text.trimmed();
    if (path.isEmpty() || path.contains(QLatin1Char('\n')) ||
        path.contains(QLatin1Char('\r'))) {
        return {};
    }

    if (path.startsWith(QStringLiteral("file://"), Qt::CaseInsensitive)) {
        const QUrl url(path);
        if (!url.isLocalFile()) {
            return {};
        }
        path = url.toLocalFile();
    } else if (path.size() >= 2 &&
               ((path.startsWith(QLatin1Char('"')) && path.endsWith(QLatin1Char('"'))) ||
                (path.startsWith(QLatin1Char('\'')) && path.endsWith(QLatin1Char('\''))))) {
        path = path.mid(1, path.size() - 2);
    }

    const QString home = QDir::homePath();
    if (path == QLatin1String("$HOME") || path.startsWith(QLatin1String("$HOME/"))) {
        path = home + path.mid(5);
    } else if (path == QLatin1String("~") || path.startsWith(QLatin1String("~/"))) {
        path = home + path.mid(1);
    }
    if (path.isEmpty() || !QFileInfo(path).isAbsolute()) {
        return {};
    }
    return QDir::cleanPath(path);
}

} // namespace

QPixmap ClipHistBrowser::thumbnail(const QString &entryId) const {
    if (auto cached = m_thumbnailCache.get(entryId)) {
        return *cached;
    }
    return {};
}

void ClipHistBrowser::requestDecode(const ClipEntry &entry) {
    if (m_loadingIds.contains(entry.entryId) || m_textCache.contains(entry.entryId) ||
        m_imageCache.contains(entry.entryId)) {
        return;
    }
    m_loadingIds.insert(entry.entryId);

    const QString cachedFilePath = m_cacheDir + "/" + entry.entryId + "." + entry.imageFormat;
    if (entry.isBinary && QFile::exists(cachedFilePath)) {
        // Decode cached images off-thread; DecorationRole can run during paint.
        const QString entryId = entry.entryId;
        CommonUi::AsyncTask<QPair<QImage, QImage>>::run(
            this,
            [cachedFilePath](const auto &) -> QPair<QImage, QImage> {
                const QImage image(cachedFilePath);
                if (image.isNull()) {
                    return {};
                }
                return {fittedThumbnail(image),
                        image.scaled(1200, 900, Qt::KeepAspectRatio, Qt::SmoothTransformation)};
            },
            [this, entryId, cachedFilePath](QPair<QImage, QImage> decoded) {
                if (decoded.first.isNull()) {
                    onDecodeFailed(entryId);
                    return;
                }
                m_binarySizeCache.insert(entryId, QFileInfo(cachedFilePath).size());
                onImageDecoded(entryId, decoded.first, decoded.second);
            });
        return;
    }

    CommonUi::ProcessRunner::runAsync(
        this, QStringLiteral("cliphist"), QStringList() << QStringLiteral("decode"), 10000,
        [this, entry](const CommonUi::ProcessResult &result) {
            if (!result.started || result.timedOut || result.exitCode != 0 ||
                result.standardOutput.isEmpty()) {
                onDecodeFailed(entry.entryId);
                return;
            }
            if (!entry.isBinary) {
                onTextDecoded(entry.entryId, QString::fromUtf8(result.standardOutput));
                return;
            }
            QFile file(m_cacheDir + "/" + entry.entryId + "." + entry.imageFormat);
            if (file.open(QIODevice::WriteOnly)) {
                file.write(result.standardOutput);
                file.close();
            }
            QImage image;
            if (!image.loadFromData(result.standardOutput)) {
                onDecodeFailed(entry.entryId);
                return;
            }
            m_binarySizeCache.insert(entry.entryId, result.standardOutput.size());
            onImageDecoded(entry.entryId, fittedThumbnail(image),
                           image.scaled(1200, 900, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        },
        QProcessEnvironment(), entry.rawLine);
}

void ClipHistBrowser::onDecodeFailed(const QString &entryId) {
    m_loadingIds.remove(entryId);
    if (m_pendingFullscreenEntryId == entryId) {
        m_pendingFullscreenEntryId.clear();
    }
}

void ClipHistBrowser::onImageDecoded(const QString &entryId, const QImage &thumb,
                                     const QImage &preview) {
    m_loadingIds.remove(entryId);
    m_thumbnailCache.insert(entryId, QPixmap::fromImage(thumb));
    const QPixmap previewPixmap = QPixmap::fromImage(preview);
    m_imageCache.insert(entryId, previewPixmap);

    for (int row = 0; row < m_model->rowCount(); ++row) {
        const std::optional<ClipEntry> e = m_model->entryAt(row);
        if (e && e->entryId == entryId) {
            const QModelIndex idx = m_model->index(row, 0);
            emit m_model->dataChanged(idx, idx, {Qt::DecorationRole});
            break;
        }
    }

    const QModelIndex cur = m_listView->currentIndex();
    if (cur.isValid()) {
        const std::optional<ClipEntry> currentEntry = m_model->entryAt(cur.row());
        if (currentEntry && currentEntry->entryId == entryId) {
            showImage(previewPixmap);
            if (m_pendingFullscreenEntryId == entryId) {
                m_pendingFullscreenEntryId.clear();
                m_previewPane->openFullscreen();
            }
        }
    }
    updatePreviewStats();
}

void ClipHistBrowser::onTextDecoded(const QString &entryId, const QString &text) {
    m_loadingIds.remove(entryId);
    m_textCache.insert(entryId, text);
    if (m_model) {
        m_model->updateEntryFullText(entryId, text);
    }

    const QModelIndex cur = m_listView->currentIndex();
    if (cur.isValid()) {
        const std::optional<ClipEntry> currentEntry = m_model->entryAt(cur.row());
        if (currentEntry && currentEntry->entryId == entryId) {
            showText(text);
            if (m_pendingFullscreenEntryId == entryId) {
                m_pendingFullscreenEntryId.clear();
                m_previewPane->openFullscreen(text);
            }
        }
    }
    updatePreviewStats();
}

void ClipHistBrowser::onCurrentRowChanged(const QModelIndex &current, const QModelIndex &) {
    m_pendingFullscreenEntryId.clear();
    m_previewEdited = false;
    updatePinButtonState();
    updatePreviewStats();
    // A pending confirmation belongs to the row that was current; a new row
    // must never be deleted by a click meant for the old one.
    if (m_deleteButton) {
        m_deleteButton->reset();
    }
    setPreviewTitleTone(false);
    m_previewTitle->setText("Preview");

    if (current.isValid() && current.row() == m_model->rowCount() - 1 && !m_model->pinnedOnly() &&
        m_search->text().trimmed().isEmpty()) {
        // Search-to-list keyboard navigation can reach the last loaded row while
        // the list itself has not received any scroll event.
        QTimer::singleShot(0, this, &ClipHistBrowser::requestMoreEntries);
    }

    std::optional<ClipEntry> entry;
    if (current.isValid()) entry = m_model->entryAt(current.row());
    if (!entry) {
        m_previewPane->setMinimumHeight(0);
        m_previewPane->clear();
        m_fileContentsPreviewPane->clear();
        m_fileContentsPreviewPane->hide();
        return;
    }
    m_previewPane->setMinimumHeight(0);
    m_fileContentsPreviewPane->clear();
    m_fileContentsPreviewPane->hide();

    if (entry->isBinary) {
        if (auto cached = m_imageCache.get(entry->entryId)) {
            showImage(*cached);
        } else {
            m_previewPane->showMessage("[Loading image…]");
            requestDecode(*entry);
        }
    } else {
        if (entry->isColor && entry->color.isValid()) {
            const QColor &c = entry->color;
            QString colorDetails = QString("%1\n"
                                           "HEX:  %2\n"
                                           "RGB:  rgb(%3, %4, %5)\n"
                                           "HSL:  hsl(%6, %7%, %8%)\n")
                                       .arg(entry->displayText)
                                       .arg(c.name(QColor::HexRgb).toUpper())
                                       .arg(c.red())
                                       .arg(c.green())
                                       .arg(c.blue())
                                       .arg(c.hslHue() >= 0 ? c.hslHue() : 0)
                                       .arg(int(c.hslSaturationF() * 100))
                                       .arg(int(c.lightnessF() * 100));
            if (c.alpha() < 255) {
                colorDetails += QString("RGBA: rgba(%1, %2, %3, %4)\n")
                                    .arg(c.red())
                                    .arg(c.green())
                                    .arg(c.blue())
                                    .arg(QString::number(c.alphaF(), 'f', 2));
            }
            showText(colorDetails);
        } else if (auto cached = m_textCache.get(entry->entryId)) {
            showText(*cached);
        } else {
            showText(entry->displayText + "\n[Loading preview…]");
            requestDecode(*entry);
        }
    }
}

void ClipHistBrowser::showImage(const QPixmap &pixmap) {
    m_previewPane->setMinimumHeight(0);
    m_previewPane->showImage(pixmap);
    const int availableHeight = m_previewSplitter->height() - m_previewSplitter->handleWidth();
    if (availableHeight > 0) {
        const int topHeight = availableHeight * 3 / 5;
        m_previewSplitter->setSizes({topHeight, availableHeight - topHeight});
    }
}

void ClipHistBrowser::fitTextPreviewToContents() {
    if (!m_previewPane || !m_previewSplitter || !m_previewPane->textView()->isVisible()) {
        return;
    }

    auto *editor = m_previewPane->textView();
    m_previewPane->setMinimumHeight(0);
    editor->verticalScrollBar()->setValue(editor->verticalScrollBar()->minimum());
    QTextCursor endCursor(editor->document());
    endCursor.movePosition(QTextCursor::End);
    // Keep a few pixels below the cursor so the last wrapped line does not
    // leave a tiny scroll range from viewport rounding.
    const int documentHeight = editor->cursorRect(endCursor).bottom() + 7;
    const int paneChromeHeight =
        qMax(0, m_previewPane->height() - editor->viewport()->height());
    const int availableHeight = m_previewSplitter->height() - m_previewSplitter->handleWidth();
    if (availableHeight <= 0) {
        return;
    }
    if (!m_fileContentsPreviewPane->isVisible()) {
        m_previewSplitter->setSizes({availableHeight, 0});
        return;
    }

    const int topMinimumHeight = m_previewPane->minimumSizeHint().height();
    const int lowerMinimumHeight = m_fileContentsPreviewPane->minimumSizeHint().height();
    const int requiredHeight = qMax(topMinimumHeight, paneChromeHeight + documentHeight);
    const int maxTopHeight = qMax(0, availableHeight - lowerMinimumHeight);
    const int topHeight = qMin(requiredHeight, maxTopHeight);
    m_previewSplitter->setSizes({topHeight, qMax(0, availableHeight - topHeight)});
}

namespace {
constexpr int kPreviewSeparatorLength = 5;
} // namespace

void ClipHistBrowser::showText(const QString &text) {
    const QString path = localPathFromText(text);
    const QFileInfo pathInfo(path);

    const ClipTextUtils::TruncatedPreview truncated =
        ClipTextUtils::truncatePreviewText(text.toStdU16String());
    const int separatorStart = truncated.separatorStart
                                   ? static_cast<int>(*truncated.separatorStart)
                                   : -1;
    setPreviewTitleTone(false);
    if (separatorStart >= 0) {
        m_previewTitle->setText(QStringLiteral("Preview <span style=\"color: %1;\">(trimmed)</span>")
                                    .arg(CommonUi::themeColor(CommonUi::ColorRole::Warning).name()));
    } else {
        m_previewTitle->setText("Preview");
    }
    m_settingPreviewText = true;
    m_previewEdited = false;
    m_previewPane->showText(QString::fromStdU16String(truncated.text));
    m_settingPreviewText = false;
    if (!path.isEmpty() && pathInfo.isDir()) {
        m_fileContentsPreviewPane->showDirectory(path);
        m_fileContentsPreviewPane->show();
    } else if (!path.isEmpty() && pathInfo.isFile()) {
        m_fileContentsPreviewPane->showFile(path);
        m_fileContentsPreviewPane->show();
    } else {
        m_fileContentsPreviewPane->clear();
        m_fileContentsPreviewPane->hide();
    }
    QTimer::singleShot(0, this, &ClipHistBrowser::fitTextPreviewToContents);

    QList<QTextEdit::ExtraSelection> selections;
    if (separatorStart >= 0) {
        QTextEdit::ExtraSelection separator;
        separator.cursor = QTextCursor(m_previewPane->textView()->document());
        separator.cursor.setPosition(separatorStart);
        separator.cursor.setPosition(separatorStart + kPreviewSeparatorLength, QTextCursor::KeepAnchor);
        separator.format.setForeground(CommonUi::themeColor(CommonUi::ColorRole::Warning));
        separator.format.setFontWeight(QFont::Bold);
        selections.append(separator);
    }
    m_previewPane->textView()->setExtraSelections(selections);
}

void ClipHistBrowser::openFullscreenPreviewForCurrent() {
    const QModelIndex cur = m_listView->currentIndex();
    std::optional<ClipEntry> entry;
    if (cur.isValid()) entry = m_model->entryAt(cur.row());
    if (!entry) {
        return;
    }

    if (entry->isBinary) {
        if (m_imageCache.contains(entry->entryId)) {
            m_previewPane->openFullscreen();
        } else {
            // The image preview lives in the pane only after the decoder finishes.
            m_pendingFullscreenEntryId = entry->entryId;
            requestDecode(*entry);
        }
        return;
    }

    if (entry->isColor) {
        m_previewPane->openFullscreen();
        return;
    }

    if (auto cached = m_textCache.get(entry->entryId)) {
        m_previewPane->openFullscreen(*cached);
        return;
    }

    // cliphist list output only carries a preview line, so wait for the full
    // decode instead of opening a trimmed page.
    m_pendingFullscreenEntryId = entry->entryId;
    requestDecode(*entry);
}
