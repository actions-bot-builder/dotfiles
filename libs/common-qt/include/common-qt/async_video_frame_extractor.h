#pragma once

#include <QImage>
#include <QList>
#include <QObject>
#include <QString>

class QProcess;

namespace CommonUi {

/// Extracts video frames asynchronously with ffmpeg. New requests supersede old
/// ones. If seeking to the requested position finds no frame, it retries earlier
/// in the file before reporting failure.

class AsyncVideoFrameExtractor : public QObject {
  Q_OBJECT
public:
  explicit AsyncVideoFrameExtractor(QObject *parent = nullptr);
  ~AsyncVideoFrameExtractor() override;

  void extractFrame(const QString &filePath, double positionSeconds, int maxWidth = 480);
  void cancel();

signals:
  /// Emits a null image if ffmpeg could not start or extraction failed at every
  /// attempted position.
  void frameReady(const QString &filePath, double positionSeconds, const QImage &image);

private:
  void startSeek(quint64 generation, double seekSeconds);

  QProcess *m_process = nullptr;
  quint64 m_generation = 0;
  /// The request in flight: `m_requestPosition` is what `frameReady` echoes,
  /// `m_seeks` holds the positions still to try once an attempt yields nothing.
  QString m_requestPath;
  double m_requestPosition = 0.0;
  int m_requestWidth = 480;
  QList<double> m_seeks;
};

}
