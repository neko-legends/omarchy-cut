#pragma once

#include <QPointer>
#include <QQuickItem>

#include "player.h"

// Draws the player's current frame, fitted inside the item at the project's
// display aspect ratio, as an ordinary scene-graph texture.
class VideoOutput : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(QObject *source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(double aspect READ aspect WRITE setAspect NOTIFY aspectChanged)
    Q_PROPERTY(QRectF pictureRect READ pictureRect NOTIFY pictureRectChanged)

public:
    explicit VideoOutput(QQuickItem *parent = nullptr);

    QObject *source() const { return m_player; }
    void setSource(QObject *source);
    double aspect() const { return m_aspect; }
    void setAspect(double aspect);
    QRectF pictureRect() const;

signals:
    void sourceChanged();
    void aspectChanged();
    void pictureRectChanged();

protected:
    QSGNode *updatePaintNode(QSGNode *node, UpdatePaintNodeData *) override;
    void geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) override;

private:
    QPointer<Player> m_player;
    double m_aspect = 16.0 / 9.0;
};
