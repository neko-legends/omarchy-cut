#include "videooutput.h"

#include <QQuickWindow>
#include <QSGSimpleTextureNode>

VideoOutput::VideoOutput(QQuickItem *parent) : QQuickItem(parent) { setFlag(ItemHasContents, true); }

void VideoOutput::setSource(QObject *object) {
    auto *player = qobject_cast<Player *>(object);
    if (player == m_player)
        return;
    if (m_player)
        disconnect(m_player, nullptr, this, nullptr);
    m_player = player;
    if (m_player)
        connect(m_player, &Player::frameChanged, this, &QQuickItem::update);
    emit sourceChanged();
    update();
}

void VideoOutput::setAspect(double aspect) {
    if (aspect <= 0 || qFuzzyCompare(aspect, m_aspect))
        return;
    m_aspect = aspect;
    emit aspectChanged();
    emit pictureRectChanged();
    update();
}

QRectF VideoOutput::pictureRect() const {
    if (width() <= 0 || height() <= 0)
        return {};
    double w = width(), h = w / m_aspect;
    if (h > height()) {
        h = height();
        w = h * m_aspect;
    }
    return QRectF((width() - w) / 2, (height() - h) / 2, w, h);
}

void VideoOutput::geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) {
    QQuickItem::geometryChange(newGeometry, oldGeometry);
    emit pictureRectChanged();
    update();
}

QSGNode *VideoOutput::updatePaintNode(QSGNode *old, UpdatePaintNodeData *) {
    const QImage image = m_player ? m_player->frame() : QImage();
    if (image.isNull() || !window()) {
        delete old;
        return nullptr;
    }
    auto *node = static_cast<QSGSimpleTextureNode *>(old);
    if (!node) {
        node = new QSGSimpleTextureNode;
        node->setOwnsTexture(true);
        node->setFiltering(QSGTexture::Linear);
    }
    node->setTexture(window()->createTextureFromImage(image));
    node->setRect(pictureRect());
    return node;
}
