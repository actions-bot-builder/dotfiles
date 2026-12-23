#include "mainwindow.h"
#include "clip_text_utils.h"
#include <common-qt/prelude.h>
#include <common-qt/core.h>
#include <common-qt/design_tokens.h>
#include <common-qt/icons.h>
#include <common-qt/recent_values.h>
#include <common-qt/theme.h>
#include <common-qt/ui.h>
#include "cliplistmodel.h"
#include <common-qt/syntax_highlighter.h>
#include <common-qt/widgets.h>
#include <dotfiles-qt/update_notice.h>
#include <QJsonDocument>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <array>
#include <optional>
#include <string_view>


namespace {
constexpr int kMaxQueryHistory = 40;

CommonUi::RecentValues queryHistory(const QString &path) {
    return CommonUi::RecentValues(path, {.maxEntries = kMaxQueryHistory,
                                          .duplicateMatch = Qt::CaseSensitive,
                                          .normalizer = {}});
}

ClipEntry clipEntryFromLine(const QByteArray &rawLine) {
    const ClipTextUtils::ParsedEntry parsed =
        ClipTextUtils::parseEntry(rawLine.toStdString());
    const QString displayText = QString::fromStdString(parsed.displayText);
    return ClipEntry(rawLine, QString::fromStdString(parsed.entryId), displayText,
                     displayText.toCaseFolded(), parsed.isBinary,
                     QString::fromStdString(parsed.imageFormat), false, QColor(), QString());
}

QString shortByteSize(qint64 bytes) {
    if (bytes < 1024) {
        return QStringLiteral("%1B").arg(bytes);
    }
    constexpr std::array<std::string_view, 4> kSuffixes{"K", "M", "G", "T"};
    double scaled = static_cast<double>(bytes) / 1024.0;
    int suffix = 0;
    while (scaled >= 1024.0 && suffix < 3) {
        scaled /= 1024.0;
        ++suffix;
    }
    const int decimals = scaled >= 100 ? 0 : (scaled >= 10 ? 1 : 2);
    QString text = QString::number(scaled, 'f', decimals);
    if (text.contains(QLatin1Char('.'))) {
        while (text.endsWith(QLatin1Char('0'))) {
            text.chop(1);
        }
        if (text.endsWith(QLatin1Char('.'))) {
            text.chop(1);
        }
    }
    const std::string_view suffixText = kSuffixes[static_cast<std::size_t>(suffix)];
    return text + QLatin1String(suffixText.data(),
                                static_cast<qsizetype>(suffixText.size()));
}
} // namespace

ClipItemDelegate::ClipItemDelegate(QObject *parent)
    : CommonUi::StandardListItemDelegate(parent) {}

QVector<CommonUi::CardAction> ClipItemDelegate::actionAreas(
    const QStyleOptionViewItem &option, const QModelIndex &index) const {
    QVector<CommonUi::CardAction> areas;
    if (index.data(ClipListModel::IsColorRole).toBool() &&
        index.data(ClipListModel::ColorRole).value<QColor>().isValid()) {
        CommonUi::CardAction adjust;
        adjust.rect = colorSwatchRect(option.rect);
        adjust.actionId = AdjustColorAction;
        adjust.tooltip = tr("Adjust colour");
        areas.append(adjust);
    }
    if (index.data(ClipListModel::IsSongUrlRole).toBool()) {
        CommonUi::CardAction download;
        download.rect = downloadButtonRect(option.rect);
        download.actionId = DownloadSongAction;
        download.tooltip = tr("Download song");
        areas.append(download);
    }
    return areas;
}

QRect ClipItemDelegate::downloadButtonRect(const QRect &itemRect) {
    const int insetX = CommonUi::scalePx(CommonUi::DesignTokens::List::CardInsetX);
    const int insetY = CommonUi::scalePx(CommonUi::DesignTokens::List::CardInsetY);
    const QRect cell = itemRect.adjusted(insetX, insetY, -insetX, -insetY);
    const int buttonSide = CommonUi::scalePx(CommonUi::DesignTokens::List::ActionButtonSize);
    return QRect(cell.left() + CommonUi::scalePx(CommonUi::DesignTokens::List::PaddingHorizontal),
                 cell.center().y() - buttonSide / 2, buttonSide, buttonSide);
}

QRect ClipItemDelegate::downloadIconRect(const QRect &itemRect) {
    const int iconSide = CommonUi::scalePx(CommonUi::DesignTokens::List::ActionIconSize);
    const QRect button = downloadButtonRect(itemRect);
    return QRect(button.topLeft() +
                     QPoint((button.width() - iconSide) / 2, (button.height() - iconSide) / 2),
                 QSize(iconSide, iconSide));
}

QRect ClipItemDelegate::colorSwatchRect(const QRect &itemRect) {
    const int insetX = CommonUi::scalePx(CommonUi::DesignTokens::List::CardInsetX);
    const int insetY = CommonUi::scalePx(CommonUi::DesignTokens::List::CardInsetY);
    const QRect cell = itemRect.adjusted(insetX, insetY, -insetX, -insetY);
    const int swatchSide = CommonUi::scalePx(CommonUi::DesignTokens::List::SwatchSize);
    return QRect(cell.left() + CommonUi::scalePx(CommonUi::DesignTokens::List::PaddingHorizontal),
                 cell.center().y() - swatchSide / 2, swatchSide, swatchSide);
}

namespace {
/// Point size for a step of the shared type scale. The delegate paints with
/// point sizes, so derive them from the theme's scaled font rather than
/// hard-coding a value that ignores ui.json scaling.
int pointSizeForFont(const QFont &font) {
    return QFontInfo(font).pointSize();
}
} // namespace

void ClipItemDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option,
                             const QModelIndex &index) const {
    CommonUi::StandardListItemDelegate::paint(painter, option, index);
    if (!index.data(ClipListModel::IsSongUrlRole).toBool()) {
        return;
    }

    const bool hovered = option.state & QStyle::State_MouseOver;
    const QRect button = downloadButtonRect(option.rect);
    const QColor green = hovered ? CommonUi::themeColor(CommonUi::ColorRole::SuccessText)
                                 : CommonUi::themeColor(CommonUi::ColorRole::Success);

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setPen(Qt::NoPen);
    painter->setBrush(green);
    const int artworkRadius = CommonUi::scalePx(CommonUi::DesignTokens::List::ArtworkRadius);
    painter->drawRoundedRect(button, artworkRadius, artworkRadius);
    // A light hairline keeps the pastel button from blending into the row and
    // separates it from the artwork right next to it.
    painter->setBrush(Qt::NoBrush);
    painter->setPen(QPen(CommonUi::themeColor(CommonUi::ColorRole::ArtworkBorder), 1));
    painter->drawRoundedRect(QRectF(button).adjusted(0.5, 0.5, -0.5, -0.5), artworkRadius,
                             artworkRadius);

    const QIcon icon = CommonUi::Icons::themeIcon(
        {QStringLiteral("download"), QStringLiteral("cloud-download")}, QStyle::SP_ArrowDown);
    const QRect iconRect = downloadIconRect(option.rect);
    const qreal dpr = painter->device() ? painter->device()->devicePixelRatioF() : 1.0;
    painter->drawPixmap(
        iconRect,
        CommonUi::Icons::recolorPixmap(
            icon.pixmap(iconRect.size(), dpr),
            CommonUi::themeColor(CommonUi::ColorRole::WindowBackground)));
    painter->restore();
}

CommonUi::StandardListItemOptions
ClipItemDelegate::extractOptions(const QStyleOptionViewItem &option,
                                 const QModelIndex &index) const {
    auto options = baseOptions(option, index);
    options.isPinned = index.data(ClipListModel::IsPinnedRole).toBool();

    const bool isBinary = index.data(ClipListModel::IsBinaryRole).toBool();
    const bool isColor = index.data(ClipListModel::IsColorRole).toBool();
    const bool isSongUrl = index.data(ClipListModel::IsSongUrlRole).toBool();
    if (isBinary) {
        options.height = CommonUi::scalePx(CommonUi::DesignTokens::List::RowHeightThumbnail);
        options.artworkOutline = true;
        const QSize kThumbSize(CommonUi::scalePx(CommonUi::DesignTokens::List::ThumbnailWidth),
                               CommonUi::scalePx(CommonUi::DesignTokens::List::ThumbnailHeight));
        options.thumbnailSize = kThumbSize;
        const QPixmap pix = index.data(Qt::DecorationRole).value<QPixmap>();
        if (!pix.isNull()) {
            if (pix.size() == kThumbSize) {
                options.thumbnail = pix;
            } else {
                QPixmap canvas(kThumbSize);
                canvas.fill(Qt::transparent);
                const QPixmap scaled =
                    pix.scaled(kThumbSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
                QPainter p(&canvas);
                const int x = (kThumbSize.width() - scaled.width()) / 2;
                const int y = (kThumbSize.height() - scaled.height()) / 2;
                p.drawPixmap(x, y, scaled);
                p.end();
                options.thumbnail = canvas;
            }
        }
    } else if (isColor) {
        options.height = CommonUi::scalePx(CommonUi::DesignTokens::List::RowHeightMedium);
        options.artworkOutline = true;
        options.swatch = index.data(ClipListModel::ColorRole).value<QColor>();
        const QColor color = options.swatch;
        if (color.isValid()) {
            options.subtitle =
                QString("rgb(%1, %2, %3)").arg(color.red()).arg(color.green()).arg(color.blue());
            options.subtitleColor = options.isSelected
                                        ? CommonUi::themeColor(CommonUi::ColorRole::AccentText)
                                        : CommonUi::themeColor(CommonUi::ColorRole::Accent);
        }
    } else if (isSongUrl) {
        options.height = CommonUi::scalePx(CommonUi::DesignTokens::List::RowHeightMedium);
        options.indent = CommonUi::scalePx(CommonUi::DesignTokens::List::ActionIndent);
    } else {
        options.height = CommonUi::scalePx(CommonUi::DesignTokens::List::RowHeightCompact);
    }
    const QFont titleFont = CommonUi::themeFont(CommonUi::FontScale::Xxs);
    QFont subtitleFont = titleFont;
    subtitleFont.setPixelSize(std::max(9, titleFont.pixelSize() - CommonUi::scalePx(1)));
    options.titlePointSize = pointSizeForFont(titleFont);
    options.subtitlePointSize = pointSizeForFont(subtitleFont);
    options.titleBold = false;
    return options;
}

namespace {
constexpr int kClipHistoryPageSize = 100;

/// Streams `cliphist list` and reports batches as they are parsed. Runs on a
/// JobQueue worker and checks the cancellation token between reads and while
/// backing off.
ClipLoadEvent loadClipboardHistory(const ClipLoadQueue::CancelToken &cancelled,
                                   const ClipLoadQueue::Emit &report) {
    ClipLoadEvent result;
    int attempts = 0;
    const int maxAttempts = 5;
    int backoffMs = 100;
    QList<ClipEntry> batch;
    batch.reserve(50);
    QString errorOutput;

    const auto reportBatch = [&batch, &report]() {
        if (!batch.isEmpty()) {
            ClipLoadEvent event;
            event.batch = batch;
            report(event);
            batch.clear();
            batch.reserve(50);
        }
    };

    while (attempts < maxAttempts && !cancelled->load()) {
        QProcess proc;
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        // 32 KB limit is more than enough for broad search patterns while keeping RAM
        // usage light.
        env.insert("CLIPHIST_PREVIEW_WIDTH", "32768");
        proc.setProcessEnvironment(env);
        proc.start("cliphist", QStringList() << "-preview-width" << "32768" << "list");

        if (!proc.waitForStarted(2000)) {
            result.error = QString("Failed to start cliphist process: %1").arg(proc.errorString());
            return result;
        }

        errorOutput.clear();
        batch.clear();
        QByteArray pendingOutput;
        QByteArray standardError;

        auto processCompleteLines = [&]() {
            qsizetype consumed = 0;
            qsizetype newlineIndex = -1;
            while ((newlineIndex = pendingOutput.indexOf('\n', consumed)) >= 0) {
                QByteArray line = pendingOutput.mid(consumed, newlineIndex - consumed);
                consumed = newlineIndex + 1;
                if (line.endsWith('\r'))
                    line.chop(1);
                if (line.isEmpty())
                    continue;
                batch.append(clipEntryFromLine(line));
                if (batch.size() >= 50) {
                    reportBatch();
                }
            }
            if (consumed > 0)
                pendingOutput.remove(0, consumed);
        };

        while (!cancelled->load()) {
            if (proc.state() == QProcess::Running && proc.bytesAvailable() == 0)
                proc.waitForReadyRead(100);

            pendingOutput += proc.readAllStandardOutput();
            standardError += proc.readAllStandardError();
            processCompleteLines();

            if (proc.state() != QProcess::Running && proc.bytesAvailable() == 0)
                break;
        }

        if (proc.state() == QProcess::Running) {
            proc.kill();
            proc.waitForFinished(500);
        }

        pendingOutput += proc.readAllStandardOutput();
        standardError += proc.readAllStandardError();
        processCompleteLines();

        if (!pendingOutput.isEmpty()) {
            if (pendingOutput.endsWith('\r'))
                pendingOutput.chop(1);
            if (!pendingOutput.isEmpty())
                batch.append(clipEntryFromLine(pendingOutput));
        }

        errorOutput = QString::fromUtf8(standardError).trimmed();

        if (cancelled->load()) {
            return result;
        }

        if (proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0 &&
            !errorOutput.contains("timeout")) {
            break;
        }

        attempts++;
        if (attempts >= maxAttempts) {
            break;
        }

        // Sleep in slices so cancellation is not delayed by the backoff.
        for (int slept = 0; slept < backoffMs && !cancelled->load(); slept += 50) {
            QThread::msleep(50);
        }
        backoffMs *= 2;
    }

    if (cancelled->load()) {
        return result;
    }

    if (attempts >= maxAttempts) {
        result.error = QString("cliphist failed after %1 attempts. Last error: %2")
                           .arg(maxAttempts)
                           .arg(errorOutput);
        return result;
    }

    reportBatch();
    return result;
}
} // namespace

ClipHistBrowser::ClipHistBrowser(QWidget *parent)
    : QWidget(parent), m_cacheDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation) +
                                  "/cliphist-gui-cache"),
      m_placeholderIcon(CommonUi::DesignTokens::List::ThumbnailWidth,
                        CommonUi::DesignTokens::List::ThumbnailHeight) {
    // Must be explicitly registered here to prevent cross-thread signal drops
    qRegisterMetaType<ClipEntry>("ClipEntry");
    qRegisterMetaType<QList<ClipEntry>>("QList<ClipEntry>");
    QDir().mkpath(m_cacheDir);
    m_placeholderIcon.fill(CommonUi::themeColor(CommonUi::ColorRole::RaisedSurface));
    m_pinDir = pinDir();
    QDir().mkpath(m_pinDir);

    m_undoController = new CommonUi::UndoController(this);
    m_undoStack.setUndoLimit(50);
    m_undoController->registerStack(QStringLiteral("clip-pins"), &m_undoStack);

    setupUi();
    DotfilesQt::UpdateNotice::attachTo(this, QStringLiteral("cliphist-gui"));

    // Center the window on the current screen
    if (QScreen *screen = QGuiApplication::screenAt(QCursor::pos())) {
        const QRect available = screen->availableGeometry();
        move(available.center() - rect().center());
    }

    // Undo/redo of pinning works whenever the browser window has focus; the
    // controller steps aside for the read-only preview editor's own history.
    addAction(m_undoController->undoAction());
    addAction(m_undoController->redoAction());

    m_loader = new ClipLoadQueue(this, 1);
    const auto handleEvent = [this](const ClipLoadEvent &event) {
        if (!event.error.isEmpty()) {
            onLoaderError(event.error);
        }
        if (!event.batch.isEmpty()) {
            onBatchLoaded(event.batch);
        }
    };
    m_loader->setHandlers([handleEvent](quint64, const ClipLoadEvent &event) { handleEvent(event); },
                          [handleEvent](quint64, const ClipLoadEvent &event) { handleEvent(event); },
                          [this](quint64) { onLoadingFinished(); });

    reload();
}

void ClipHistBrowser::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
}

void ClipHistBrowser::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    if (m_idleTimer) {
        m_idleClock.restart();
        if (!m_idleTimer->isActive()) {
            m_idleTimer->start();
        }
    }
}

void ClipHistBrowser::changeEvent(QEvent *event) {
    QWidget::changeEvent(event);
    if (event->type() == QEvent::ActivationChange && isVisible() && isActiveWindow() &&
        m_idleTimer) {
        m_idleClock.restart();
        if (!m_idleTimer->isActive()) {
            m_idleTimer->start();
        }
    }
    if (event->type() == QEvent::ActivationChange && isVisible() && isActiveWindow() && m_initialLoadDone) {
        // Clipboard history may have changed
        QTimer::singleShot(150, this, [this]() {
            if (isVisible() && isActiveWindow()) {
                reload(true);
            }
        });
    }
}

ClipHistBrowser::~ClipHistBrowser() {
    if (m_loader) {
        m_loader->cancelAll();
        delete m_loader;
        m_loader = nullptr;
    }
}

/// How long the picker may stay unfocused before it closes itself. Zero or a
/// negative value disables the idle exit.
void ClipHistBrowser::openUiSettings() {
    CommonUi::UiSettingsDialog dialog(QStringLiteral("cliphist-gui"),
                                      QStringLiteral("ClipHist Settings"), this);
    dialog.exec();
}

void ClipHistBrowser::activateExisting() {
    m_pastePending = false;
    m_pasteTimer->stop();
    CommonUi::SingleInstance::activateWindow(this);
    m_search->setFocus();
    m_search->selectAll();
    reload();
}

void ClipHistBrowser::reload(bool preserveSelection) {
    m_restoreEntryId.clear();
    if (preserveSelection && m_listView && m_model) {
        const QModelIndex current = m_listView->currentIndex();
        std::optional<ClipEntry> entry;
        if (current.isValid()) entry = m_model->entryAt(current.row());
        if (entry) m_restoreEntryId = entry->entryId;
    }
    m_lastError.clear();
    m_previewTitle->setText("Preview");
    setPreviewTitleTone(false);
    m_previewStats->clear();

    // Cancelling is enough: batches from the old generation are dropped.
    m_loader->cancelAll();
    m_deferredEntries.clear();
    m_deferredOffset = 0;
    m_loadedHistoryCount = 0;
    m_moreEntriesRequested = false;
    m_loadingFinished = false;
    m_loadedIds.clear();
    m_model->clearEntries();
    loadPinsFromDisk();

    // The first screenful is fetched off the GUI thread: `cliphist list` blocks
    // on the history database and the window must not wait for it. The full
    // list streams in through m_loader meanwhile; m_loadedIds de-duplicates.
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("CLIPHIST_PREVIEW_WIDTH", "32768");
    CommonUi::ProcessRunner::runAsync(
        this, QStringLiteral("sh"),
        QStringList() << QStringLiteral("-c") << QStringLiteral("cliphist list | head -n 40"),
        2000,
        [this](const CommonUi::ProcessResult &result) {
            if (!result.started || result.timedOut || result.standardOutput.isEmpty()) {
                return;
            }
            const QByteArray &output = result.standardOutput;
            QList<ClipEntry> initialBatch;
            int consumed = 0;
            int newlineIndex = -1;
            while ((newlineIndex = output.indexOf('\n', consumed)) >= 0) {
                QByteArray line = output.mid(consumed, newlineIndex - consumed);
                consumed = newlineIndex + 1;
                if (line.endsWith('\r'))
                    line.chop(1);
                if (line.isEmpty())
                    continue;
                ClipEntry entry = clipEntryFromLine(line);
                if (m_loadedIds.contains(entry.entryId)) {
                    continue;
                }
                m_loadedIds.insert(entry.entryId);
                initialBatch.append(entry);
            }
            if (initialBatch.isEmpty()) {
                return;
            }
            const bool wasEmpty = m_model->rowCount() == 0;
            m_model->appendEntries(initialBatch);
            m_loadedHistoryCount += initialBatch.size();
            if (wasEmpty) selectFirst();
            if (!m_restoreEntryId.isEmpty()) {
                for (int row = 0; row < m_model->rowCount(); ++row) {
                    const std::optional<ClipEntry> entry = m_model->entryAt(row);
                    if (entry && entry->entryId == m_restoreEntryId) {
                        m_listView->setCurrentIndex(m_model->index(row, 0));
                        m_restoreEntryId.clear();
                        break;
                    }
                }
            }
        },
        env);

    selectFirst();

    const quint64 generation = m_loader->startGeneration();
    m_loader->submit(
        generation, ClipLoadRequest{},
        [](const ClipLoadRequest &, const ClipLoadQueue::CancelToken &cancelled,
           const ClipLoadQueue::Emit &report) { return loadClipboardHistory(cancelled, report); });
}

void ClipHistBrowser::onBatchLoaded(const QList<ClipEntry> &batch) {
    QList<ClipEntry> newItems;
    for (const ClipEntry &e : batch) {
        if (!m_loadedIds.contains(e.entryId)) {
            m_loadedIds.insert(e.entryId);
            newItems.append(e);
        }
    }
    if (newItems.isEmpty()) {
        return;
    }

    const bool wasEmpty = m_model->rowCount() == 0;
    const bool searching = !m_search->text().trimmed().isEmpty();
    if (searching) {
        appendDeferredPage(m_deferredEntries.size() - m_deferredOffset);
        m_model->appendEntries(newItems);
        m_loadedHistoryCount += newItems.size();
    } else {
        m_deferredEntries.append(newItems);
        if (m_loadedHistoryCount < kClipHistoryPageSize) {
            appendDeferredPage(kClipHistoryPageSize - m_loadedHistoryCount);
        } else if (m_moreEntriesRequested) {
            appendDeferredPage(kClipHistoryPageSize);
        }
    }

    if (wasEmpty && m_model->rowCount() > 0 && !m_listView->currentIndex().isValid()) {
        selectFirst();
    }
    if (!m_restoreEntryId.isEmpty()) {
        for (int row = 0; row < m_model->rowCount(); ++row) {
            const std::optional<ClipEntry> entry = m_model->entryAt(row);
            if (entry && entry->entryId == m_restoreEntryId) {
                m_listView->setCurrentIndex(m_model->index(row, 0));
                m_restoreEntryId.clear();
                break;
            }
        }
    }
    updatePinButtonState();
}

void ClipHistBrowser::onLoadingFinished() {
    if (!m_initialLoadDone) {
        m_initialLoadDone = true;
    }
    m_loadingFinished = true;
    m_moreEntriesRequested = false;
}

void ClipHistBrowser::onLoaderError(const QString &error) {
    m_lastError = error;
    if (m_model->rowCount() == 0) {
        showText(error + "\nTip: Press Ctrl+R or F5 to retry.");
        m_previewTitle->setText("Error Loading Clipboard History");
        setPreviewTitleTone(true);
    }
}

QString ClipHistBrowser::queryHistoryPath() {
    return CommonUi::JsonStore::cachePath(QStringLiteral("cliphist-gui"),
                                          QStringLiteral("query_history.json"));
}

QStringList ClipHistBrowser::loadQueryHistory() const {
    return queryHistory(queryHistoryPath()).load();
}

void ClipHistBrowser::rememberQuery(const QString &query) {
    CommonUi::RecentValues store = queryHistory(queryHistoryPath());
    if (!store.remember(query)) {
        return;
    }
    if (auto *searchBar = m_masterDetail ? m_masterDetail->searchBar() : nullptr) {
        searchBar->setHistoryEntries(store.load());
    }
}

void ClipHistBrowser::applyFilter() {
    const QString query = m_search->text().trimmed();
    if (!query.isEmpty()) {
        appendDeferredPage(m_deferredEntries.size() - m_deferredOffset);
        if (m_historyTimer) {
            m_historyTimer->start();
        }
    } else if (m_historyTimer) {
        m_historyTimer->stop();
    }
    m_model->setFilter(m_search->text());
    selectFirst();
    updatePinButtonState();
}

void ClipHistBrowser::appendDeferredPage(int limit) {
    const int available = m_deferredEntries.size() - m_deferredOffset;
    const int count = qMin(qMax(0, limit), available);
    if (count <= 0) {
        return;
    }
    m_model->appendEntries(m_deferredEntries.mid(m_deferredOffset, count));
    m_deferredOffset += count;
    m_loadedHistoryCount += count;
    m_moreEntriesRequested = false;
    if (m_deferredOffset == m_deferredEntries.size()) {
        m_deferredEntries.clear();
        m_deferredOffset = 0;
    }
}

void ClipHistBrowser::maybeLoadMoreFromScroll() {
    if (!m_listView || !m_model || m_model->pinnedOnly() || !m_search->text().trimmed().isEmpty()) {
        return;
    }
    const QScrollBar *scrollBar = m_listView->verticalScrollBar();
    if (scrollBar->maximum() - scrollBar->value() > 2) {
        return;
    }
    requestMoreEntries();
}

void ClipHistBrowser::requestMoreEntries() {
    if (!m_model || m_model->pinnedOnly() || !m_search->text().trimmed().isEmpty()) {
        return;
    }
    const int available = m_deferredEntries.size() - m_deferredOffset;
    if (available > 0) {
        appendDeferredPage(kClipHistoryPageSize);
    } else if (!m_loadingFinished) {
        m_moreEntriesRequested = true;
    }
}

void ClipHistBrowser::selectFirst() {
    if (m_model->rowCount() > 0) {
        m_listView->setCurrentIndex(m_model->index(0, 0));
    } else {
        m_listView->setCurrentIndex(QModelIndex());
        if (m_lastError.isEmpty()) {
            m_previewPane->clear();
        } else {
            showText(m_lastError + "\nTip: Press Ctrl+R or F5 to retry.");
            m_previewTitle->setText("Error Loading Clipboard History");
            setPreviewTitleTone(true);
        }
        updatePinButtonState();
    }
}


static int pasteDelayMs() {
    bool ok = false;
    const int value = qEnvironmentVariableIntValue("CLIPHIST_GUI_PASTE_DELAY_MS", &ok);
    return ok && value >= 0 ? value : 400;
}

/// Wait for the previous window to regain activation before injecting Ctrl+V;
/// a fixed sleep races slow focus transitions.
static int focusTimeoutMs() {
    bool ok = false;
    const int value = qEnvironmentVariableIntValue("CLIPHIST_GUI_FOCUS_TIMEOUT_MS", &ok);
    return ok && value >= 0 ? value : 1500;
}

namespace {
struct PasteInjector {
    QString program;
    QStringList arguments;
};

enum class PasteShortcut {
    CtrlV,
    CtrlShiftV,
};

QList<PasteInjector> pasteInjectors(PasteShortcut shortcut) {
    if (shortcut == PasteShortcut::CtrlShiftV) {
        return {
            {QStringLiteral("ydotool"), {"key", "--key-delay", "15", "29:1", "42:1", "47:1",
                                         "47:0", "42:0", "29:0"}},
            {QStringLiteral("wtype"), {"-M", "ctrl", "-M", "shift", "-k", "v", "-m", "shift", "-m", "ctrl"}},
        };
    }
    return {
        {QStringLiteral("ydotool"), {"key", "--key-delay", "15", "29:1", "47:1", "47:0", "29:0"}},
        {QStringLiteral("wtype"), {"-M", "ctrl", "-k", "v", "-m", "ctrl"}},
    };
}

void notifyPasteFailure(const QString &detail) {
    CommonUi::Notification::sendNotification(
        QStringLiteral("Clipboard History"),
        QStringLiteral("Copied to the clipboard, but the automatic paste failed "
                       "(%1). Press Ctrl+V to paste.")
            .arg(detail),
        QStringLiteral("dialog-warning"));
}
} // namespace

void ClipHistBrowser::selectCurrent(const QModelIndex &index) {
    doCopy(index, true);
}

void ClipHistBrowser::copyCurrentEntryFull() {
    doCopy(m_listView->currentIndex(), false);
}

void ClipHistBrowser::doCopy(const QModelIndex &index, bool pasteAndExit) {
    if (m_historyTimer) {
        m_historyTimer->stop();
    }
    if (m_search && !m_search->text().trimmed().isEmpty()) {
        rememberQuery(m_search->text());
    }
    const QModelIndex targetIdx = (index.isValid()) ? index : m_listView->currentIndex();
    std::optional<ClipEntry> entry;
    if (targetIdx.isValid()) entry = m_model->entryAt(targetIdx.row());
    if (!entry) {
        return;
    }
    const QString entryId = entry->entryId;
    const bool isBinary = entry->isBinary;
    const QString imageFormat = entry->imageFormat;

    const auto failPaste = [this](const QString &message) {
        qWarning().noquote() << "cliphist-gui: copy failed:" << message;
        showText(message + "\nThe clipboard was left unchanged. Press Ctrl+R or F5 to "
                           "refresh the list.");
        m_previewTitle->setText("Could not copy item");
        setPreviewTitleTone(true);
    };

    // The preview is an editable scratch buffer: if the user added text to the
    // current entry's preview, copy that text verbatim. The edit stays in the
    // preview only; cliphist history and the model entry are never replaced.
    if (m_previewEdited && targetIdx == m_listView->currentIndex() && !isBinary) {
        const QString edited = m_previewPane->textView()->toPlainText();
        QString copyError;
        if (!CommonUi::Clipboard::copyBytes(
                edited.toUtf8(), QString::fromLatin1(CommonUi::Clipboard::kTextPlainUtf8),
                &copyError)) {
            failPaste(copyError.isEmpty()
                          ? QStringLiteral("wl-copy failed.")
                          : QStringLiteral("wl-copy failed: %1").arg(copyError));
            return;
        }
        if (pasteAndExit) {
            hide();
            m_pastePending = true;
            m_pasteTimer->start(pasteDelayMs());
        } else {
            m_previewTitle->setText("Copied to clipboard");
            CommonUi::setTextStyle(
                m_previewTitle,
                {CommonUi::ColorRole::SuccessText, CommonUi::FontScale::Base, true});
            QTimer::singleShot(300, this, [this]() { reload(); });
        }
        return;
    }

    // Decode by id: the row may have been deduplicated or deleted since the
    // list was loaded, and decode then fails instead of returning an empty copy.
    // The subprocess runs asynchronously; the window keeps painting meanwhile.
    CommonUi::ProcessRunner::runAsync(
        this, QStringLiteral("cliphist"),
        QStringList() << QStringLiteral("decode") << entryId, 10000,
        [this, failPaste, entryId, isBinary, imageFormat,
         pasteAndExit](const CommonUi::ProcessResult &result) {
            QByteArray payload = result.standardOutput;
            if (!result.started || result.timedOut || result.exitCode != 0 || payload.isEmpty()) {
                const QString error = result.standardError.trimmed();
                // A pinned item can outlive its cliphist row; the pin JSON still
                // has its text.
                std::optional<QString> cachedText;
                if (!isBinary) {
                    cachedText = m_textCache.get(entryId);
                }
                if (cachedText && !cachedText->isEmpty()) {
                    payload = cachedText->toUtf8();
                } else {
                    failPaste(error.isEmpty()
                                  ? QString("cliphist decode failed for id %1.").arg(entryId)
                                  : QString("cliphist decode failed: %1").arg(error));
                    return;
                }
            }

            if (!isBinary) {
                payload = QByteArray::fromStdString(
                    ClipTextUtils::repairMalformedJson(payload.toStdString()));
            }

            // Always explicit: letting wl-copy infer the type makes some text payloads
            // look like application/octet-stream, which many applications refuse.
            const QString mimeType =
                isBinary ? QString("image/%1").arg(imageFormat)
                         : QString::fromLatin1(CommonUi::Clipboard::kTextPlainUtf8);
            QString copyError;
            if (!CommonUi::Clipboard::copyBytes(payload, mimeType, &copyError)) {
                failPaste(copyError.isEmpty() ? QString("wl-copy failed.")
                                              : QString("wl-copy failed: %1").arg(copyError));
                return;
            }

            if (pasteAndExit) {
                hide();
                m_pastePending = true;
                m_pasteTimer->start(pasteDelayMs());
            } else {
                m_previewTitle->setText("Copied to clipboard");
                CommonUi::setTextStyle(
                    m_previewTitle,
                    {CommonUi::ColorRole::SuccessText, CommonUi::FontScale::Base, true});
                // cliphist records clipboard changes asynchronously. Reload so
                // the newly copied entry appears at the top of the history list.
                QTimer::singleShot(300, this, [this]() { reload(); });
            }
        });
}

void ClipHistBrowser::pasteAndExit() {
    if (!m_pastePending) {
        return;
    }

    // Activation arrives asynchronously after the picker hides, so wait for it
    // instead of trusting the timer: injecting before it lands is what made
    // pasting fail intermittently. The timeout keeps a stuck compositor from
    // hanging the process. Polling is timer-driven, never a processEvents loop
    // with sleeps on the GUI thread.
    m_pasteFocusClock.start();
    pasteWhenFocused();
}

void ClipHistBrowser::pasteWhenFocused() {
    if (!m_pastePending) {
        return;
    }
    if (isActiveWindow() && m_pasteFocusClock.elapsed() < focusTimeoutMs()) {
        QTimer::singleShot(10, this, [this]() { pasteWhenFocused(); });
        return;
    }

    CommonUi::ProcessRunner::runAsync(
        this, QStringLiteral("kdotool"),
        {QStringLiteral("getactivewindow"), QStringLiteral("getwindowclassname")}, 1500,
        [this](const CommonUi::ProcessResult &result) {
            if (!m_pastePending) {
                return;
            }
            const QString windowClass = QString::fromUtf8(result.standardOutput).trimmed();
            m_pasteToFoot = result.succeeded() &&
                            QRegularExpression(
                                QStringLiteral("(^|[^a-z0-9])foot(client)?([^a-z0-9]|$)"),
                                QRegularExpression::CaseInsensitiveOption)
                                .match(windowClass).hasMatch();
            m_pasteToVSCode = false;
            m_pasteInjectorIndex = 0;
            m_pasteInjectorAttempt = 0;
            m_pasteError.clear();
            runNextInjector();
        });
}
void ClipHistBrowser::runNextInjector() {
    if (!m_pastePending) {
        return;
    }

    const PasteShortcut shortcut =
        (m_pasteToVSCode || m_pasteToFoot) ? PasteShortcut::CtrlShiftV
                                          : PasteShortcut::CtrlV;
    const QList<PasteInjector> injectors = pasteInjectors(shortcut);
    if (m_pasteInjectorIndex >= injectors.size()) {
        // The clipboard is set, so ask the user to press Ctrl+V rather than
        // failing silently.
        const QString detail =
            m_pasteError.isEmpty() ? QStringLiteral("no paste tool available") : m_pasteError;
        qWarning().noquote() << "cliphist-gui: automatic paste failed:" << detail;
        notifyPasteFailure(detail);
        finishPaste();
        return;
    }

    const PasteInjector injector = injectors.at(m_pasteInjectorIndex);
    CommonUi::ProcessRunner::runAsync(
        this, injector.program, injector.arguments, 2000,
        [this, injector](const CommonUi::ProcessResult &result) {
            if (!m_pastePending) {
                return;
            }
            if (result.succeeded()) {
                finishPaste();
                return;
            }
            m_pasteError = !result.standardError.trimmed().isEmpty()
                               ? result.standardError.trimmed()
                               : (result.timedOut ? QStringLiteral("timed out")
                                                  : QStringLiteral("exit code %1")
                                                        .arg(result.exitCode));
            qWarning().noquote() << "cliphist-gui: paste injection via" << injector.program
                                 << "failed:" << m_pasteError;
            // The input daemon can be busy during a focus switch and drop the
            // first command; one short retry absorbs most of those races. No
            // more than this: repeated failures mean a missing permission, not
            // a transient race.
            if (++m_pasteInjectorAttempt < 2) {
                QTimer::singleShot(120, this, [this]() { runNextInjector(); });
                return;
            }
            ++m_pasteInjectorIndex;
            m_pasteInjectorAttempt = 0;
            runNextInjector();
        });
}

void ClipHistBrowser::finishPaste() {
    if (!m_pastePending) {
        return;
    }
    // A new invocation arriving in the meantime clears m_pastePending, so the
    // exit stays cancellable without pumping the event loop here.
    if (qEnvironmentVariableIsEmpty("CLIPHIST_GUI_KEEP_OPEN_AFTER_PASTE")) {
        QApplication::quit();
    }
}

void ClipHistBrowser::downloadSong(const QModelIndex &index) {
    if (!index.isValid()) {
        return;
    }
    const QString url = index.data(ClipListModel::SongUrlRole).toString().trimmed();
    if (url.isEmpty()) {
        return;
    }

    CommonUi::Clipboard::copyText(
        url, QString::fromLatin1(CommonUi::Clipboard::kTextPlainUtf8),
        CommonUi::Clipboard::CopyMode::Synchronous);

    QString command =
        qEnvironmentVariable("CLIPHIST_GUI_SONG_DOWNLOADER_COMMAND").trimmed();
    if (command.isEmpty()) {
        command = QStringLiteral("song_downloader.sh");
    }

    QProcess::startDetached(QStringLiteral("sh"), {QStringLiteral("-c"), command});
}

bool ClipHistBrowser::eventFilter(QObject *obj, QEvent *event) {
    if (m_previewPane && obj == m_previewPane->textView() &&
        event->type() == QEvent::Resize) {
        const auto *resize = static_cast<QResizeEvent *>(event);
        if (resize->oldSize().width() != resize->size().width()) {
            QTimer::singleShot(0, this, &ClipHistBrowser::fitTextPreviewToContents);
        }
    }

    if (m_listView && obj == m_listView->viewport()) {
        if (event->type() == QEvent::MouseMove) {
            // The shared delegate sets the hand cursor for its action areas;
            // only the empty space below the rows needs resetting, because no
            // item delegate is asked about it.
            auto *mouseEvent = static_cast<QMouseEvent *>(event);
            if (!m_listView->indexAt(mouseEvent->position().toPoint()).isValid()) {
                m_listView->viewport()->setCursor(Qt::ArrowCursor);
            }
        } else if (event->type() == QEvent::Leave) {
            m_listView->viewport()->setCursor(Qt::ArrowCursor);
        }
    }

    if (m_listView && (obj == m_listView || obj == m_listView->viewport() ||
                       obj == m_listView->verticalScrollBar())) {
        bool scrollingDown = false;
        if (event->type() == QEvent::Wheel) {
            const auto *wheel = static_cast<QWheelEvent *>(event);
            scrollingDown = wheel->angleDelta().y() < 0 || wheel->pixelDelta().y() < 0;
        } else if (obj == m_listView->verticalScrollBar() &&
                   event->type() == QEvent::MouseButtonRelease) {
            scrollingDown = true;
        } else if (event->type() == QEvent::KeyPress) {
            const auto *key = static_cast<QKeyEvent *>(event);
            if (key->key() == Qt::Key_Space) {
                openFullscreenPreviewForCurrent();
                return true;
            }
            scrollingDown =
                key->key() == Qt::Key_Down || key->key() == Qt::Key_PageDown || key->key() == Qt::Key_End;
        }
        if (scrollingDown) {
            QTimer::singleShot(0, this, &ClipHistBrowser::maybeLoadMoreFromScroll);
        }
    }

    if ((obj == m_pinnedFilterButton || obj == m_caseSensitiveCheck || obj == m_regexCheck) &&
        event->type() == QEvent::KeyPress) {
        auto *keyEvent = static_cast<QKeyEvent *>(event);
        if (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter) {
            static_cast<QCheckBox *>(obj)->click();
            return true;
        }
        if (keyEvent->key() == Qt::Key_Down) {
            m_listView->setFocus();
            return true;
        }
    }
    if (obj == m_copyButton && event->type() == QEvent::KeyPress) {
        auto *keyEvent = static_cast<QKeyEvent *>(event);
        if (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter) {
            m_copyButton->click();
            return true;
        }
    }
    if (obj == m_pinButton && event->type() == QEvent::KeyPress) {
        auto *keyEvent = static_cast<QKeyEvent *>(event);
        if (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter) {
            m_pinButton->click();
            return true;
        }
    }
    if (obj == m_deleteButton && event->type() == QEvent::KeyPress) {
        auto *keyEvent = static_cast<QKeyEvent *>(event);
        if (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter) {
            m_deleteButton->click();
            return true;
        }
    }
    return QWidget::eventFilter(obj, event);
}

QString ClipHistBrowser::pinDir() const {
    if (!m_customPinDir.isEmpty()) {
        return m_customPinDir;
    }
    const QString custom = qEnvironmentVariable("CLIPHIST_GUI_PIN_DIR");
    if (!custom.isEmpty()) {
        return custom;
    }
    const QString xdgData = qEnvironmentVariable("XDG_DATA_HOME");
    if (!xdgData.isEmpty()) {
        return xdgData + "/cliphist-gui";
    }
    const QString dataLoc = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    if (!dataLoc.isEmpty()) {
        return dataLoc + "/cliphist-gui";
    }
    return QDir::homePath() + "/.local/share/cliphist-gui";
}

void ClipHistBrowser::setPinDirectory(const QString &dir) {
    m_customPinDir = dir;
    m_pinDir = dir;
    QDir().mkpath(m_pinDir);
    loadPinsFromDisk();
}

QString ClipHistBrowser::pinFilePath(const QString &entryId) const {
    const QString safeName = QString::fromUtf8(QUrl::toPercentEncoding(entryId));
    return pinDir() + "/" + safeName + ".json";
}

bool ClipHistBrowser::pinEntry(const ClipEntry &entry) {
    return setPinnedPersisted(entry, true);
}

bool ClipHistBrowser::unpinEntry(const QString &entryId) {
    std::optional<ClipEntry> entry;
    for (int row = 0; row < m_model->rowCount(); ++row) {
        const std::optional<ClipEntry> candidate = m_model->entryAt(row);
        if (candidate && candidate->entryId == entryId) {
            entry = candidate;
            break;
        }
    }
    // An entry that is no longer in the list can still have a pin file on disk;
    // keep its identity so the path and history stay stable.
    const ClipEntry detached = entry ? *entry
                                     : ClipEntry(entryId.toUtf8(), entryId, QString(), QString(),
                                                 false, QString(), false, QColor(), QString());
    return setPinnedPersisted(detached, false);
}

void ClipHistBrowser::reportPinFailure(const QString &action, const QString &detail) {
    const QString message = QStringLiteral("Could not %1 clipboard pin: %2").arg(action, detail);
    qWarning() << message;
    CommonUi::Notification::sendNotification(QStringLiteral("Clipboard pin not saved"), message,
                                             QStringLiteral("dialog-error"));
}

bool ClipHistBrowser::setPinnedPersisted(const ClipEntry &entry, bool pinned) {
    if (isPinned(entry.entryId) == pinned) {
        return true;
    }

    if (pinned) {
        const QString dir = pinDir();
        if (!QDir().mkpath(dir)) {
            reportPinFailure(QStringLiteral("save"), dir);
            return false;
        }
        QSaveFile file(pinFilePath(entry.entryId));
        if (!file.open(QIODevice::WriteOnly)) {
            reportPinFailure(QStringLiteral("save"), file.errorString());
            return false;
        }
        QJsonObject obj;
        obj["id"] = entry.entryId;
        obj["displayText"] = entry.displayText;
        obj["rawLineBase64"] = QString::fromLatin1(entry.rawLine.toBase64());
        obj["rawLine"] = QString::fromUtf8(entry.rawLine);
        obj["isBinary"] = entry.isBinary;
        obj["imageFormat"] = entry.imageFormat;
        if (auto cached = m_textCache.get(entry.entryId)) {
            obj["fullText"] = *cached;
        }
        // Used to order the pinned list: most recently pinned first.
        obj["pinnedAt"] = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
        const QByteArray payload = QJsonDocument(obj).toJson(QJsonDocument::Indented);
        if (file.write(payload) != payload.size()) {
            reportPinFailure(QStringLiteral("save"), file.errorString());
            file.cancelWriting();
            return false;
        }
        if (!file.commit()) {
            reportPinFailure(QStringLiteral("save"), file.errorString());
            return false;
        }
        m_pinnedIds.insert(entry.entryId);
        m_model->setEntryPinned(entry.entryId, true);
    } else {
        const QString filePath = pinFilePath(entry.entryId);
        // A pin that is already gone is the requested end state, not a failure.
        if (QFile::exists(filePath) && !QFile::remove(filePath)) {
            reportPinFailure(QStringLiteral("remove"), filePath);
            return false;
        }
        m_pinnedIds.remove(entry.entryId);
        m_model->setEntryPinned(entry.entryId, false);
    }
    updatePinButtonState();
    return true;
}

bool ClipHistBrowser::isPinned(const QString &entryId) const {
    return m_pinnedIds.contains(entryId);
}

void ClipHistBrowser::toggleCurrentPinned() {
    const QModelIndex cur = m_listView->currentIndex();
    std::optional<ClipEntry> entry;
    if (cur.isValid()) entry = m_model->entryAt(cur.row());
    if (!entry) {
        return;
    }
    const QString id = entry->entryId;
    const int row = cur.row();

    // applyOnFirstRedo=true: push() applies the pin so callers must not apply it first.
    const bool pinned = !isPinned(id);
    const QPointer<ClipHistBrowser> browser(this);
    const ClipEntry pinnedEntry = *entry;
    m_undoStack.push(new CommonUi::SnapshotUndoCommand<bool>(
        !pinned, pinned,
        [browser, pinnedEntry](bool nowPinned) {
            // The browser can outlive the window that owns the stack.
            if (browser) {
                browser->setPinnedPersisted(pinnedEntry, nowPinned);
            }
        },
        isPinned(id) ? QStringLiteral("Unpin clip") : QStringLiteral("Pin clip"), {}, true));

    if (m_model->rowCount() > 0) {
        int targetRow = -1;
        for (int i = 0; i < m_model->rowCount(); ++i) {
            const std::optional<ClipEntry> e = m_model->entryAt(i);
            if (e && e->entryId == id) {
                targetRow = i;
                break;
            }
        }
        if (targetRow >= 0) {
            m_listView->setCurrentIndex(m_model->index(targetRow, 0));
        } else {
            const int nextRow = std::clamp(row, 0, m_model->rowCount() - 1);
            m_listView->setCurrentIndex(m_model->index(nextRow, 0));
        }
    }
    updatePinButtonState();
}

void ClipHistBrowser::deleteCurrentEntry() {
    if (m_deleteButton) {
        m_deleteButton->reset();
    }
    const QModelIndex cur = m_listView ? m_listView->currentIndex() : QModelIndex();
    std::optional<ClipEntry> entry;
    if (cur.isValid() && m_model) entry = m_model->entryAt(cur.row());
    if (!entry) {
        return;
    }
    const QString entryId = entry->entryId;
    const int deletedRow = cur.row();

    // The row is removed from the model only once cliphist reports the delete:
    // the subprocess runs asynchronously, so the window stays responsive.
    deleteHistoryEntry(entryId, deletedRow);
}

void ClipHistBrowser::finishDelete(const QString &entryId, int deletedRow) {
    // Remove the pin together with the history entry so a deleted item cannot
    // reappear under "Pinned items" or after a reload.
    if (isPinned(entryId)) {
        const QString pinFile = pinFilePath(entryId);
        if (QFile::exists(pinFile) && !QFile::remove(pinFile)) {
            reportDeleteFailure(QStringLiteral("could not remove %1").arg(pinFile));
            // The history row is already gone, so keep the in-memory views in sync.
        }
        m_pinnedIds.remove(entryId);
    }

    m_thumbnailCache.remove(entryId);
    m_imageCache.remove(entryId);
    m_textCache.remove(entryId);
    m_binarySizeCache.remove(entryId);
    m_loadingIds.remove(entryId);
    m_loadedIds.remove(entryId);
    m_model->removeEntry(entryId);

    if (m_model->rowCount() == 0) {
        m_listView->setCurrentIndex(QModelIndex());
        updatePinButtonState();
        return;
    }

    const int nextRow = std::clamp(deletedRow, 0, m_model->rowCount() - 1);
    m_listView->setCurrentIndex(m_model->index(nextRow, 0));
    updatePinButtonState();
}

void ClipHistBrowser::deleteHistoryEntry(const QString &entryId, int deletedRow) {
    // cliphist delete reads list-formatted rows from stdin; the id alone is
    // enough to identify the row and avoids re-encoding the preview line.
    CommonUi::ProcessRunner::runAsync(
        this, QStringLiteral("cliphist"), QStringList() << QStringLiteral("delete"), 10000,
        [this, entryId, deletedRow](const CommonUi::ProcessResult &result) {
            if (!result.started) {
                reportDeleteFailure(
                    QStringLiteral("Failed to start cliphist: %1").arg(result.errorString));
                emit deleteFinished(entryId, false);
                return;
            }
            if (result.timedOut) {
                reportDeleteFailure(
                    QStringLiteral("cliphist delete timed out for id %1.").arg(entryId));
                emit deleteFinished(entryId, false);
                return;
            }
            if (result.exitCode != 0) {
                const QString error = result.standardError.trimmed();
                reportDeleteFailure(error.isEmpty()
                                        ? QStringLiteral("cliphist delete failed for id %1.")
                                              .arg(entryId)
                                        : error);
                emit deleteFinished(entryId, false);
                return;
            }
            finishDelete(entryId, deletedRow);
            emit deleteFinished(entryId, true);
        },
        QProcessEnvironment(), entryId.toUtf8() + '\n');
}

void ClipHistBrowser::reportDeleteFailure(const QString &detail) {
    const QString message = QStringLiteral("Could not delete clipboard entry: %1").arg(detail);
    qWarning().noquote() << message;
    CommonUi::Notification::sendNotification(QStringLiteral("Clipboard entry not deleted"), message,
                                             QStringLiteral("dialog-error"));
}

void ClipHistBrowser::onPinnedFilterToggled(bool checked) {
    m_model->setPinnedOnly(checked);
    selectFirst();
    updatePinButtonState();
}

void ClipHistBrowser::onCaseSensitiveToggled(bool checked) {
    m_masterDetail->flushFilter();
    if (!m_search->text().trimmed().isEmpty()) {
        appendDeferredPage(m_deferredEntries.size() - m_deferredOffset);
    }
    m_model->setCaseSensitive(checked);
    if (m_model->filterQuery() != m_search->text()) {
        m_model->setFilter(m_search->text());
    }
    selectFirst();
    updatePinButtonState();
}

void ClipHistBrowser::onRegexSearchToggled(bool checked) {
    m_masterDetail->flushFilter();
    if (!m_search->text().trimmed().isEmpty()) {
        appendDeferredPage(m_deferredEntries.size() - m_deferredOffset);
    }
    m_model->setRegexEnabled(checked);
    if (m_model->filterQuery() != m_search->text()) {
        m_model->setFilter(m_search->text());
    }
    selectFirst();
    updatePinButtonState();
}

void ClipHistBrowser::updatePinButtonState() {
    if (!m_pinButton)
        return;
    const QModelIndex cur = m_listView ? m_listView->currentIndex() : QModelIndex();
    std::optional<ClipEntry> entry;
    if (cur.isValid() && m_model) entry = m_model->entryAt(cur.row());
    if (!entry) {
        m_pinButton->setEnabled(false);
        m_pinButton->setChecked(false);
        m_pinButton->setText("Pin");
        if (m_deleteButton) {
            m_deleteButton->setEnabled(false);
            m_deleteButton->setText("Delete");
        }
        if (m_copyButton)
            m_copyButton->setEnabled(false);
        return;
    }
    m_pinButton->setEnabled(true);
    if (m_deleteButton)
        m_deleteButton->setEnabled(true);
    if (m_copyButton)
        m_copyButton->setEnabled(true);
    const bool pinned = isPinned(entry->entryId);
    m_pinButton->setChecked(pinned);
    m_pinButton->setText(pinned ? "Unpin" : "Pin");
}

void ClipHistBrowser::updatePreviewStats() {
    if (!m_previewStats) {
        return;
    }
    const QModelIndex cur = m_listView ? m_listView->currentIndex() : QModelIndex();
    std::optional<ClipEntry> entry;
    if (cur.isValid() && m_model) entry = m_model->entryAt(cur.row());
    if (!entry) {
        m_previewStats->clear();
        return;
    }

    if (entry->isBinary) {
        if (const std::optional<qint64> size =
                m_binarySizeCache.peek(entry->entryId)) {
            m_previewStats->setText(shortByteSize(*size));
        } else {
            m_previewStats->clear();
        }
        return;
    }

    QString text;
    if (auto cached = m_textCache.get(entry->entryId)) {
        text = *cached;
    } else if (entry->isColor) {
        // Colour previews are rendered from the (short) clip text itself,
        // which is never decoded asynchronously.
        text = entry->displayText;
    }
    if (text.isEmpty()) {
        m_previewStats->clear();
        return;
    }
    m_previewStats->setText(shortByteSize(text.toUtf8().size()));
}

void ClipHistBrowser::loadPinsFromDisk() {
    m_pinnedIds.clear();
    const QString dirPath = pinDir();
    QDir dir(dirPath);
    if (!dir.exists()) {
        return;
    }

    struct LoadedPin {
        ClipEntry entry;
        qint64 pinnedAtMs = 0;
    };

    const QStringList files = dir.entryList({"*.json"}, QDir::Files);
    QList<LoadedPin> loadedPins;
    for (const QString &fileName : files) {
        QFile file(dir.filePath(fileName));
        if (file.open(QIODevice::ReadOnly)) {
            const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
            file.close();
            if (doc.isObject()) {
                const QJsonObject obj = doc.object();
                const QString id = obj.value("id").toString();
                if (id.isEmpty()) {
                    continue;
                }
                m_pinnedIds.insert(id);

                QByteArray rawLine;
                if (obj.contains("rawLineBase64")) {
                    rawLine = QByteArray::fromBase64(obj.value("rawLineBase64").toString().toLatin1());
                } else {
                    rawLine = obj.value("rawLine").toString().toUtf8();
                }
                QString displayText = obj.value("displayText").toString();
                const bool isBinary = obj.value("isBinary").toBool();
                const QString imageFormat = obj.value("imageFormat").toString();
                QString fullText = obj.value("fullText").toString();
                // Repair pins written before the store wrapper; they hold "h\0t\0t\0p".
                if (!isBinary) {
                    displayText = CommonUi::Clipboard::normalizeString(displayText);
                    fullText = CommonUi::Clipboard::normalizeString(fullText);
                }
                if (!fullText.isEmpty()) {
                    m_textCache.insert(id, fullText);
                }

                ClipEntry entry(rawLine, id, displayText, displayText.toCaseFolded(), isBinary,
                                imageFormat, false, QColor(), fullText.toCaseFolded(), true, false,
                                QString(), fullText);

                // Older pins have no timestamp; use the file mtime.
                QDateTime pinnedAt =
                    QDateTime::fromString(obj.value("pinnedAt").toString(), Qt::ISODateWithMs);
                if (!pinnedAt.isValid()) {
                    pinnedAt = QFileInfo(dir.filePath(fileName)).lastModified();
                }
                loadedPins.append({entry, pinnedAt.isValid() ? pinnedAt.toMSecsSinceEpoch() : 0});
            }
        }
    }

    // entryList() returns filenames, not pin order, so sort explicitly.
    std::stable_sort(
        loadedPins.begin(), loadedPins.end(),
        [](const LoadedPin &a, const LoadedPin &b) { return a.pinnedAtMs > b.pinnedAtMs; });

    QList<ClipEntry> pinnedEntries;
    pinnedEntries.reserve(loadedPins.size());
    for (auto &pin : loadedPins) {
        pinnedEntries.append(std::move(pin.entry));
    }
    m_model->setPinnedEntries(pinnedEntries);
}
