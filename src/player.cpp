#include "player.h"

#include <QMetaObject>
#include <QThread>
#include <cmath>

#include "project.h"

namespace {
// Preview frames fit this box; the export still renders at full size.
const int kPreviewBox = 1280;
}

Player::Player(Project *project, QObject *parent) : QObject(parent), m_project(project) {
    connect(project, &Project::aboutToReplaceTractor, this, &Player::detach);
    connect(project, &Project::tractorReplaced, this, &Player::attach);
    // An edit changes what the current frame looks like, so show it again.
    connect(project, &Project::timelineChanged, this, [this] {
        if (m_position >= m_project->length() && m_project->length() > 0)
            seek(m_project->length() - 1);
        else
            refresh();
    });
    // A live drag changes the picture only; show it without a seek.
    connect(project, &Project::previewChanged, this, &Player::refresh);
    attach();
}

Player::~Player() { detach(); }

QImage Player::frame() const {
    QMutexLocker lock(&m_frameLock);
    return m_frame;
}

void Player::setError(const QString &error) {
    if (error == m_error)
        return;
    m_error = error;
    emit errorChanged();
}

void Player::attach() {
    detach();
    Mlt::Tractor *tractor = m_project->tractor();
    if (!tractor) {
        {
            QMutexLocker lock(&m_frameLock);
            m_frame = {};
        }
        m_position = 0;
        emit frameChanged();
        emit positionChanged();
        return;
    }
    Mlt::Profile &profile = m_project->profile();
    m_previewProfile = std::make_unique<Mlt::Profile>();
    Mlt::Profile &preview = *m_previewProfile;
    preview.set_width(profile.width());
    preview.set_height(profile.height());
    preview.set_sample_aspect(profile.sample_aspect_num(), profile.sample_aspect_den());
    preview.set_display_aspect(profile.display_aspect_num(), profile.display_aspect_den());
    preview.set_frame_rate(profile.frame_rate_num(), profile.frame_rate_den());
    preview.set_progressive(profile.progressive());
    preview.set_colorspace(profile.colorspace());
    preview.set_explicit(1);
    m_consumer = std::make_unique<Mlt::Consumer>(preview, "sdl2_audio");
    if (!m_consumer->is_valid()) {
        m_consumer.reset();
        setError(tr("MLT's sdl2_audio output is missing, so nothing can play. Install the mlt and sdl2-compat packages."));
        return;
    }
    setError({});

    // Scale the preview down for speed, keeping the display aspect.
    const double aspect = m_project->displayAspect();
    int width = profile.width(), height = profile.height();
    if (width > kPreviewBox || height > kPreviewBox) {
        if (aspect >= 1) {
            width = kPreviewBox;
            height = qRound(kPreviewBox / aspect);
        } else {
            height = kPreviewBox;
            width = qRound(kPreviewBox * aspect);
        }
    }
    width += width % 2;
    height += height % 2;
    m_consumer->set("width", width);
    m_consumer->set("height", height);
    m_consumer->set("mlt_image_format", "rgba");
    m_consumer->set("progressive", 1);
    m_consumer->set("rescale", "bilinear");
    m_consumer->set("deinterlacer", "onefield");
    // One render thread that may drop frames to keep up with the audio clock,
    // as Shotcut's player does.
    m_consumer->set("real_time", 1);
    m_consumer->set("buffer", 25);
    m_consumer->set("prefill", 1);
    m_consumer->set("scrub_audio", 1);
    m_consumer->set("volume", 1.0);
    m_consumer->set("terminate_on_pause", 0);

    m_event.reset(m_consumer->listen("consumer-frame-show", this, reinterpret_cast<mlt_listener>(onFrameShow)));

    const int position = qBound(0, m_position, qMax(0, m_project->length() - 1));
    m_speed = 0;
    tractor->set_speed(0);
    tractor->seek(position);
    m_seekTarget = position;
    m_consumer->connect(*tractor);
    if (m_consumer->start() != 0) {
        m_event.reset();
        m_consumer.reset();
        setError(tr("The audio output could not start. Check that PipeWire is running."));
        return;
    }
    refresh();
    emit playingChanged();
}

void Player::detach() {
    if (!m_consumer)
        return;
    m_event.reset();
    m_consumer->stop();
    m_consumer->purge();
    m_consumer.reset();
    m_queued = 0;
    if (m_speed != 0) {
        m_speed = 0;
        emit playingChanged();
    }
}

// Runs on MLT's consumer thread for every frame it shows.
void Player::onFrameShow(mlt_properties, Player *self, mlt_event_data data) {
    mlt_frame frame = mlt_event_data_to_frame(data);
    if (!frame)
        return;
    Mlt::Frame shown(frame);
    const int position = shown.get_position();
    QImage image;
    // When the window falls behind, skip the copy but still report time.
    if (self->m_queued < 2) {
        mlt_image_format format = mlt_image_rgba;
        int width = self->m_consumer ? self->m_consumer->get_int("width") : 0;
        int height = self->m_consumer ? self->m_consumer->get_int("height") : 0;
        const uint8_t *pixels = shown.get_image(format, width, height);
        if (pixels && width > 0 && height > 0 && format == mlt_image_rgba)
            image = QImage(pixels, width, height, QImage::Format_RGBA8888).copy();
    }
    ++self->m_queued;
    QMetaObject::invokeMethod(self, [self, image, position] { self->frameShown(image, position); },
                              Qt::QueuedConnection);
}

void Player::frameShown(const QImage &image, int position) {
    --m_queued;
    if (!m_consumer)
        return;
    const int target = m_seekTarget;
    if (target >= 0) {
        // Frames rendered before the seek are still arriving; wait for ours.
        const bool reached = m_speed >= 0 ? position >= target && position <= target + 2
                                          : position <= target && position >= target - 2;
        if (!reached)
            return;
        m_seekTarget = -1;
    }
    if (!image.isNull()) {
        QMutexLocker lock(&m_frameLock);
        m_frame = image;
    }
    if (!image.isNull())
        emit frameChanged();
    if (position != m_position) {
        m_position = position;
        emit positionChanged();
    }
    // Stop at either end instead of holding the last frame "playing".
    const int last = m_project->length() - 1;
    if ((m_speed > 0 && position >= last) || (m_speed < 0 && position <= 0))
        pause();
}

void Player::refresh() {
    if (m_consumer)
        m_consumer->set("refresh", 1);
}

void Player::setSpeed(double speed) {
    Mlt::Tractor *tractor = m_project->tractor();
    if (!tractor || !m_consumer)
        return;
    if (m_consumer->is_stopped())
        m_consumer->start();
    tractor->set_speed(speed);
    if (speed == 0) {
        // Drop frames rendered ahead and hold the one on screen.
        tractor->seek(m_position);
        m_consumer->purge();
    }
    refresh();
    if (speed != m_speed) {
        m_speed = speed;
        emit playingChanged();
    }
}

void Player::play() {
    if (!m_project->tractor())
        return;
    if (m_position >= m_project->length() - 1)
        seek(0);
    setSpeed(1);
}

void Player::pause() { setSpeed(0); }

void Player::toggle() {
    if (playing())
        pause();
    else
        play();
}

void Player::seek(int position) {
    Mlt::Tractor *tractor = m_project->tractor();
    if (!tractor)
        return;
    position = qBound(0, position, qMax(0, m_project->length() - 1));
    tractor->seek(position);
    m_seekTarget = position;
    if (m_consumer) {
        m_consumer->purge();
        refresh();
    }
    // The playhead moves now; the picture follows when the frame is ready.
    if (position != m_position) {
        m_position = position;
        emit positionChanged();
    }
}

void Player::step(int frames) {
    if (playing())
        pause();
    seek(m_position + frames);
}

void Player::shuttle(int direction) {
    if (direction == 0) {
        pause();
        return;
    }
    double speed = m_speed;
    if (direction > 0)
        speed = speed < 1 ? 1 : qMin(8.0, speed * 2);
    else
        speed = speed > -1 ? -1 : qMax(-8.0, speed * 2);
    if (speed > 0 && m_position >= m_project->length() - 1)
        seek(0);
    setSpeed(speed);
}
