#pragma once

#include <QtQmlIntegration/qqmlintegration.h>

#include <QImage>
#include <QMutex>
#include <QPointer>
#include <QQuickPaintedItem>
#include <QString>

class NativeMediaHub;

/// Paints the latest decoded preview frame for one media player directly on
/// the scene graph. QML Image reloads a data: URL on every source change and
/// blanks while an asynchronous decode is pending, which showed black frames
/// and eventually throttled live browser video to a few frames per second.
/// Keeping the QImage in C++ and painting it maintains the previous frame
/// continuously until the next one is ready.
class NativeMediaPreview : public QQuickPaintedItem {
    Q_OBJECT
    QML_NAMED_ELEMENT(NativeMediaPreview)
    Q_PROPERTY(QObject *hub READ hub WRITE setHub NOTIFY hubChanged)
    Q_PROPERTY(QString playerId READ playerId WRITE setPlayerId NOTIFY playerIdChanged)
    Q_PROPERTY(bool hasImage READ hasImage NOTIFY hasImageChanged)
    /// When false, retain the first captured frame instead of following live updates.
    Q_PROPERTY(bool livePreview READ livePreview WRITE setLivePreview NOTIFY livePreviewChanged)
    Q_PROPERTY(qreal cornerRadius READ cornerRadius WRITE setCornerRadius NOTIFY cornerRadiusChanged)

public:
    explicit NativeMediaPreview(QQuickItem *parent = nullptr);

    void paint(QPainter *painter) override;

    QObject *hub() const;
    void setHub(QObject *hub);
    QString playerId() const;
    void setPlayerId(const QString &playerId);
    bool hasImage() const;
    bool livePreview() const;
    void setLivePreview(bool livePreview);
    qreal cornerRadius() const;
    void setCornerRadius(qreal cornerRadius);

signals:
    void hubChanged();
    void playerIdChanged();
    void hasImageChanged();
    void livePreviewChanged();
    void cornerRadiusChanged();

private:
    void refresh();
    void clearImage();

    QPointer<NativeMediaHub> m_hub;
    QString m_playerId;
    mutable QMutex m_imageMutex;
    QImage m_image;
    QImage m_backdrop;
    qint64 m_backdropImageKey = 0;
    qreal m_backdropTargetRatio = 0.0;
    bool m_livePreview = true;
    qreal m_cornerRadius = 0.0;
};
