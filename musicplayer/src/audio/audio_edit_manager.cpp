#include "audio_edit_manager.h"
#include <common-qt/core.h>
#include <common-qt/media.h>
#include <common-qt/audio_format_info.h>
#include <common-qt/audio_metadata_io.h>
#include <common-qt/process_runner.h>
#include "../metadata/tag_reader.h"
#include <common-qt/snapshot_undo_command.h>
#include <common-qt/widgets.h>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QProcess>
#include <QFile>
#include <QFileInfo>
#include <QDir>

namespace {

bool writeMetadataSnapshot(const QString &sourcePath, const QString &outputPath) {
    bool readOk = false;
    CommonUi::AudioMetadata metadata =
        CommonUi::AudioMetadataIo::read(sourcePath, &readOk);
    if (!readOk) {
        return false;
    }
    metadata.stripInvalidatedAudioTags();
    if (metadata.isEmpty()) {
        return true;
    }
    const CommonUi::AudioMetadataWriteResult writeResult =
        CommonUi::AudioMetadataIo::write(outputPath, metadata, /*atomic=*/false,
                                         /*preserveMtime=*/false);
    if (!writeResult.ok || !writeResult.unsupportedFields.isEmpty()) {
        return false;
    }
    const CommonUi::AudioMetadataVerification verification =
        CommonUi::AudioMetadataIo::verify(outputPath, metadata);
    return verification.ok;
}

bool replaceFileAtomically(const QString &sourcePath, const QString &targetPath,
                           bool preserveMtime, QString *error = nullptr) {
    return CommonUi::AudioMetadataUtils::atomicRewriteFile(
        targetPath,
        [sourcePath](const QString &stagedPath, QString *mutationError) {
            QFile::remove(stagedPath);
            if (QFile::copy(sourcePath, stagedPath)) {
                return true;
            }
            if (mutationError) {
                *mutationError = QStringLiteral("Could not copy rendered audio into the staged file");
            }
            return false;
        },
        preserveMtime, error);
}

QStringList encodingArgsForEdit(const QString &inputPath, const QString &outputPath) {
    CommonUi::AudioEncodeOptions options;
    const CommonUi::AudioFormatInfo source = CommonUi::AudioFormat::probeFile(inputPath);
    const QString outputExt = QFileInfo(outputPath).suffix().toLower();
    if (source.isValid() && source.isFloat) {
        if (outputExt == QLatin1String("wav")) {
            options.floatOutput = true;
        } else if (outputExt == QLatin1String("flac")) {
            options.bitsPerSample = 24;
        }
    } else if (source.isValid() && source.bitsPerSample > 0) {
        options.bitsPerSample = source.bitsPerSample;
        if (outputExt == QLatin1String("flac") && source.bitsPerSample == 16) {
            options.bitsPerSample = 24;
        }
    }
    return CommonUi::AudioFormat::ffmpegCodecArgs(outputPath, options);
}

bool encodeFloatStage(const QString &stagePath, const QString &outputPath,
                      const QString &originalPath) {
    const QString ffmpeg = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
    if (ffmpeg.isEmpty()) {
        return false;
    }
    QStringList args = {QStringLiteral("-y"), QStringLiteral("-v"), QStringLiteral("error"),
                        QStringLiteral("-i"), stagePath, QStringLiteral("-map"),
                        QStringLiteral("0:a:0"), QStringLiteral("-vn")};
    args << encodingArgsForEdit(originalPath, outputPath);
    args << outputPath;
    const CommonUi::ProcessResult result = CommonUi::ProcessRunner::runSync(ffmpeg, args, 0);
    return result.succeeded() && QFileInfo(outputPath).isFile();
}

} // namespace

AudioEditManager* AudioEditManager::s_instance = nullptr;

AudioEditManager* AudioEditManager::instance() {
    // Parented to the application so the manager and its undo stack are freed
    // at shutdown instead of living in a leaked heap block. QPointer covers the
    // window between the application's destruction and process exit.
    static QPointer<AudioEditManager> manager;
    if (!manager) {
        manager = new AudioEditManager();
        if (auto *app = QCoreApplication::instance()) {
            manager->setParent(app);
        }
        s_instance = manager;
    }
    return manager;
}

void AudioEditManager::addEdit(const QString& originalFile, const QString& actionName, qint64 startMs, qint64 endMs) {
    // Render off-thread; push the undo command after completion to keep the UI responsive.
    struct EditState {
        QString tempFile;
        QStringList actions;
    };

    const EditState before{getActiveFilePath(originalFile), getActionsForFile(originalFile)};
    EditState after{QString(), before.actions};
    after.actions.append(actionName);

    QPointer<AudioEditManager> self(this);
    CommonUi::AsyncTask<QString>::run(
        this,
        [originalFile, beforeTemp = before.tempFile, actionName, startMs,
         endMs](const auto&) {
            return generateTempFile(originalFile, beforeTemp, actionName, startMs, endMs);
        },
        [self, originalFile, before, after,
         actionName](QString rendered) {
            if (!self) {
                return;
            }
            if (rendered.isEmpty()) {
                return;
            }
            EditState final = after;
            final.tempFile = rendered;
            // The after-state is already known, so the command only applies it
            // (no second render on redo).
            self->m_undoStack.push(new CommonUi::SnapshotUndoCommand<EditState>(
                before, final,
                [self, originalFile](const EditState& state) {
                    if (self) {
                        self->setActiveState(originalFile, state.tempFile, state.actions);
                    }
                },
                actionName, {}, /*applyOnFirstRedo=*/true));
        });
}

bool AudioEditManager::applyGainToFile(const QString& filePath, double dbGain) {
    if (filePath.isEmpty() || !QFile::exists(filePath)) {
        return false;
    }
    if (qFuzzyIsNull(dbGain)) {
        return true;
    }

    QFileInfo fi(filePath);
    QString ext = fi.suffix().toLower();
    if (ext.isEmpty()) ext = QStringLiteral("mp3");

    QString outPath = QDir::tempPath() + QStringLiteral("/musicplayer_gain_") +
                      QString::number(QDateTime::currentMSecsSinceEpoch()) + QStringLiteral("_") +
                      QString::number(QRandomGenerator::global()->generate()) + QStringLiteral(".") + ext;

    QStringList args;
    args << QStringLiteral("-y");
    args << QStringLiteral("-i") << filePath;
    args << QStringLiteral("-filter_complex")
         << QStringLiteral("[0:a]volume=%1dB[a]").arg(QString::number(dbGain, 'f', 2));
    args << QStringLiteral("-map") << QStringLiteral("[a]");
    args << QStringLiteral("-map") << QStringLiteral("0:v?");
    args << QStringLiteral("-c:v") << QStringLiteral("copy");

    args << encodingArgsForEdit(filePath, outPath);

    args << QStringLiteral("-map_metadata") << QStringLiteral("0");
    args << outPath;

    QProcess proc;
    proc.start(QStringLiteral("ffmpeg"), args);
    if (!proc.waitForFinished(120000) || proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
        QFile::remove(outPath);
        return false;
    }

    if (!writeMetadataSnapshot(filePath, outPath)) {
        QFile::remove(outPath);
        return false;
    }

    if (!replaceFileAtomically(outPath, filePath, /*preserveMtime=*/true)) {
        QFile::remove(outPath);
        return false;
    }
    QFile::remove(outPath);
    CommonUi::WaveformBar::clearCache(filePath);
    return true;
}

bool AudioEditManager::applyGain(const QString& filePath, double dbGain) {
    if (!applyGainToFile(filePath, dbGain)) {
        return false;
    }
    finishGain(filePath);
    return true;
}

void AudioEditManager::applyGainAsync(const QString& filePath, double dbGain) {
    if (filePath.isEmpty() || !QFile::exists(filePath)) {
        emit gainApplied(filePath, false);
        return;
    }
    if (qFuzzyIsNull(dbGain)) {
        emit gainApplied(filePath, true);
        return;
    }

    QPointer<AudioEditManager> self(this);
    CommonUi::AsyncTask<bool>::run(
        this,
        [filePath, dbGain](const auto&) { return applyGainToFile(filePath, dbGain); },
        [self, filePath](bool ok) {
            if (!self) {
                return;
            }
            if (ok) {
                self->finishGain(filePath);
            }
            emit self->gainApplied(filePath, ok);
        });
}

void AudioEditManager::finishGain(const QString& filePath) {
    if (!m_activeStates.contains(filePath)) {
        return;
    }
    const QString oldTemp = m_activeStates[filePath].tempFile;
    if (oldTemp != filePath) {
        QFile::remove(oldTemp);
    }
    m_activeStates.remove(filePath);
    emit unsavedEditsChanged(filePath, false);
    emit activeFileChanged(filePath, filePath);
}

void AudioEditManager::setActiveState(const QString& originalFile, const QString& tempFile, const QStringList& actions) {
    if (tempFile == originalFile && actions.isEmpty()) {
        m_activeStates.remove(originalFile);
        emit unsavedEditsChanged(originalFile, false);
    } else {
        m_activeStates[originalFile] = {tempFile, actions};
        emit unsavedEditsChanged(originalFile, true);
    }
    emit activeFileChanged(originalFile, tempFile);
}

QString AudioEditManager::getActiveFilePath(const QString& originalFile) const {
    if (m_activeStates.contains(originalFile)) {
        return m_activeStates[originalFile].tempFile;
    }
    return originalFile;
}

bool AudioEditManager::hasUnsavedChanges(const QString& originalFile) const {
    return m_activeStates.contains(originalFile) && m_activeStates[originalFile].tempFile != originalFile;
}

bool AudioEditManager::hasAnyUnsavedChanges() const {
    for (auto it = m_activeStates.constBegin(); it != m_activeStates.constEnd(); ++it) {
        if (it.value().tempFile != it.key()) {
            return true;
        }
    }
    return false;
}

void AudioEditManager::discardChanges(const QString& originalFile) {
    if (!m_activeStates.contains(originalFile)) return;
    QString tempFile = m_activeStates[originalFile].tempFile;
    if (tempFile != originalFile) {
        QFile::remove(tempFile);
    }
    m_undoStack.clear();
    m_activeStates.remove(originalFile);
    emit unsavedEditsChanged(originalFile, false);
    emit activeFileChanged(originalFile, originalFile);
}

bool AudioEditManager::saveChanges(const QString& originalFile) {
    if (!m_activeStates.contains(originalFile)) return false;
    QString tempFile = m_activeStates[originalFile].tempFile;
    if (tempFile == originalFile) return false;

    const QString ext = QFileInfo(originalFile).suffix().toLower();
    const QString outputPath = QDir(QFileInfo(originalFile).absolutePath())
                                   .filePath(QStringLiteral(".musicplayer-commit-%1.%2")
                                                 .arg(QRandomGenerator::global()->generate64(), 0, 16)
                                                 .arg(ext.isEmpty() ? QStringLiteral("mp3") : ext));
    if (!encodeFloatStage(tempFile, outputPath, originalFile)) {
        QFile::remove(outputPath);
        return false;
    }
    if (!writeMetadataSnapshot(originalFile, outputPath)) {
        QFile::remove(outputPath);
        return false;
    }
    if (!replaceFileAtomically(outputPath, originalFile, /*preserveMtime=*/true)) {
        QFile::remove(outputPath);
        return false;
    }
    QFile::remove(outputPath);
    QFile::remove(tempFile);

    CommonUi::WaveformBar::clearCache(originalFile);

    m_activeStates.remove(originalFile);
    emit unsavedEditsChanged(originalFile, false);
    emit activeFileChanged(originalFile, originalFile);

    m_undoStack.clear();
    return true;
}

QStringList AudioEditManager::getModifiedFiles() const {
    QStringList files;
    for (auto it = m_activeStates.constBegin(); it != m_activeStates.constEnd(); ++it) {
        if (it.value().tempFile != it.key()) {
            files.append(it.key());
        }
    }
    return files;
}

QStringList AudioEditManager::getActionsForFile(const QString& originalFile) const {
    if (m_activeStates.contains(originalFile)) {
        return m_activeStates[originalFile].actions;
    }
    return {};
}

QString AudioEditManager::generateTempFile(const QString& originalFile, const QString& inFile, const QString& actionName, qint64 startMs, qint64 endMs) {
    const QString ext = QStringLiteral("wav");
    QString outPath = QDir::tempPath() + QStringLiteral("/musicplayer_edit_") +
                      QString::number(QDateTime::currentMSecsSinceEpoch()) + QStringLiteral("_") +
                      QString::number(QRandomGenerator::global()->generate()) + QStringLiteral(".") + ext;

    const QString norm = actionName.toLower().remove('_').remove(' ').remove('-');
    const bool isFadeIn = norm.contains(QStringLiteral("fadein"));
    const bool isFadeOut = norm.contains(QStringLiteral("fadeout"));

    if (isFadeIn || isFadeOut) {
        // Shared with MediaCli::applyAudioEdit so the reset of the track keeps
        // its level: the fade is gated to the selected range.
        const QString chain = CommonUi::MediaCli::audioRangeFilter(
            isFadeIn ? QStringLiteral("Fade In") : QStringLiteral("Fade Out"), startMs, endMs);
        const QString filter = QStringLiteral("[0:a]%1[a]").arg(chain);

        QStringList args;
        args << QStringLiteral("-y");
        args << QStringLiteral("-i") << inFile;
        args << QStringLiteral("-filter_complex") << filter;
        args << QStringLiteral("-map") << QStringLiteral("[a]");
        args << QStringLiteral("-c:a") << QStringLiteral("pcm_f32le");

        args << QStringLiteral("-map_metadata") << QStringLiteral("0");
        args << outPath;

        QProcess proc;
        proc.start(QStringLiteral("ffmpeg"), args);
        if (!proc.waitForFinished(120000) || proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
            QFile::remove(outPath);
            return {};
        }

        if (!writeMetadataSnapshot(originalFile, outPath)) {
            QFile::remove(outPath);
            return {};
        }

        return outPath;
    }

    if (!CommonUi::MediaCli::applyAudioEdit(inFile, outPath, actionName, startMs, endMs)) {
        QFile::remove(outPath);
        return {};
    }
    if (!writeMetadataSnapshot(originalFile, outPath)) {
        QFile::remove(outPath);
        return {};
    }
    return outPath;
}
