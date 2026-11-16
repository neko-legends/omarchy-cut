#pragma once

#include <QImage>
#include <QMutex>
#include <QObject>
#include <atomic>
#include <memory>

#include <Mlt.h>

class Project;

// Plays the project's tractor through MLT's sdl2_audio consumer, which keeps
// the clock with the sound card, and takes each frame it shows as an image
// for the Qt Quick scene to draw. Shotcut draws through its own OpenGL video
// widget instead; that is the piece that goes blank on Wayland with NVIDIA,
// so here the picture is a plain texture in the window's own scene graph.
class Player : public QObject {
    Q_OBJECT
    Q_PROPERTY(int position READ position NOTIFY positionChanged)
    Q_PROPERTY(bool playing READ playing NOTIFY playingChanged)
    Q_PROPERTY(double speed READ speed NOTIFY playingChanged)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)

public:
    explicit Player(Project *project, QObject *parent = nullptr);
    ~Player() override;

    int position() const { return m_position; }
    bool playing() const { return m_speed != 0; }
    double speed() const { return m_speed; }
    QString error() const { return m_error; }
    QImage frame() const;

    Q_INVOKABLE void play();
    Q_INVOKABLE void pause();
    Q_INVOKABLE void toggle();
    Q_INVOKABLE void seek(int position);
    Q_INVOKABLE void step(int frames);
    // J and L: each press doubles the speed in that direction, up to 8x.
    Q_INVOKABLE void shuttle(int direction);

signals:
    void positionChanged();
    void playingChanged();
    void frameChanged();
    void errorChanged();

private:
    static void onFrameShow(mlt_properties owner, Player *self, mlt_event_data data);
    void frameShown(const QImage &image, int position);
    void attach();
    void detach();
    void setSpeed(double speed);
    void refresh();
    void setError(const QString &error);

    Project *m_project;
    // The consumer scales its profile to the preview size, so it gets a copy;
    // sharing the project's would shrink the project itself.
    std::unique_ptr<Mlt::Profile> m_previewProfile;
    std::unique_ptr<Mlt::Consumer> m_consumer;
    std::unique_ptr<Mlt::Event> m_event;
    mutable QMutex m_frameLock;
    QImage m_frame;
    int m_position = 0;
    double m_speed = 0;
    QString m_error;
    std::atomic<int> m_queued{0};
    // Frames already in flight report positions from before a seek; they are
    // ignored until the consumer shows the frame that was asked for.
    std::atomic<int> m_seekTarget{-1};
};
