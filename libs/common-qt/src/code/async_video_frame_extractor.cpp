#include "common-qt/async_video_frame_extractor.h"

#include <QProcess>

#include <cmath>
#include <utility>

namespace {

/// Positions to try, longest-lived first: the exact resume point, then a few
/// seconds and half a minute earlier. A seek at or past the last decodable
/// frame produces no image, and the earlier attempts still land on the scene
/// that was being watched when a file ends with a short tail chapter.
QList<double> seekCandidates(double seekSeconds) {
  QList<double> seeks;
  const auto add = [&seeks](double candidate) {
    const double clamped = candidate > 0.0 ? candidate : 0.0;
    for (const double known : std::as_const(seeks)) {
      if (std::abs(known - clamped) < 0.001) {
        return;
      }
    }
    seeks.append(clamped);
  };
  add(seekSeconds);
  for (const double backoff : {5.0, 30.0}) {
    if (seekSeconds > backoff) {
      add(seekSeconds - backoff);
    }
  }
  add(0.0);
  return seeks;
}

}
namespace CommonUi {

AsyncVideoFrameExtractor::AsyncVideoFrameExtractor(QObject *parent) : QObject(parent) {}

AsyncVideoFrameExtractor::~AsyncVideoFrameExtractor() {
  ++m_generation;
  // cancel() detaches a killed process and leaves it to deleteLater(), which
  // needs an event loop this destructor cannot count on: teardown at shutdown
  // has already stopped it.
  if (QProcess *process = m_process) {
    m_process = nullptr;
    process->disconnect(this);
    process->kill();
    process->waitForFinished(1000);
    delete process;
  }
}

void AsyncVideoFrameExtractor::extractFrame(const QString &filePath, double positionSeconds,
                                            int maxWidth) {
  cancel();
  const quint64 generation = ++m_generation;
  const double seek = std::isfinite(positionSeconds) ? qMax(0.0, positionSeconds) : 0.0;

  m_requestPath = filePath;
  m_requestPosition = positionSeconds;
  m_requestWidth = qMax(1, maxWidth);
  m_seeks = seekCandidates(seek);

  startSeek(generation, m_seeks.takeFirst());
}

void AsyncVideoFrameExtractor::startSeek(quint64 generation, double seekSeconds) {
  auto *process = new QProcess(this);
  m_process = process;
  connect(process, &QProcess::finished, this,
          [this, process, generation](int exitCode, QProcess::ExitStatus) {
            if (generation != m_generation) {
              process->deleteLater();
              return;
            }
            if (m_process == process) {
              m_process = nullptr;
            }
            const QImage image =
                exitCode == 0 ? QImage::fromData(process->readAllStandardOutput()) : QImage();
            process->deleteLater();
            if (image.isNull() && !m_seeks.isEmpty()) {
              startSeek(generation, m_seeks.takeFirst());
              return;
            }
            emit frameReady(m_requestPath, m_requestPosition, image);
          });
  connect(process, &QProcess::errorOccurred, this,
          [this, process, generation](QProcess::ProcessError error) {
            if (error != QProcess::FailedToStart) {
              return;
            }
            if (generation != m_generation) {
              process->deleteLater();
              return;
            }
            if (m_process == process) {
              m_process = nullptr;
            }
            process->deleteLater();
            emit frameReady(m_requestPath, m_requestPosition, QImage());
          });

  process->start(QStringLiteral("ffmpeg"),
                 {QStringLiteral("-nostdin"), QStringLiteral("-loglevel"), QStringLiteral("error"),
                  QStringLiteral("-ss"), QString::number(seekSeconds, 'f', 3),
                  QStringLiteral("-i"), m_requestPath, QStringLiteral("-frames:v"),
                  QStringLiteral("1"), QStringLiteral("-vf"),
                  QStringLiteral("scale='min(%1,iw)':-2").arg(m_requestWidth),
                  QStringLiteral("-f"), QStringLiteral("image2pipe"), QStringLiteral("-c:v"),
                  QStringLiteral("png"), QStringLiteral("pipe:1")});
}

void AsyncVideoFrameExtractor::cancel() {
  ++m_generation;
  m_seeks.clear();
  if (!m_process) {
    return;
  }

  QProcess *process = m_process;
  m_process = nullptr;
  process->setParent(nullptr);
  process->disconnect(this);
  connect(process, &QProcess::finished, process, &QObject::deleteLater);
  connect(process, &QProcess::errorOccurred, process, &QObject::deleteLater);
  process->kill();
}

}