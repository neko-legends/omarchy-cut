#pragma once

#include <QHash>
#include <QMutex>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QQuickPaintedItem>
#include <QSet>
#include <QStringList>
#include <QVector>

// Audio peaks for every file on the timeline, read once with ffmpeg and kept
// on disk, so clips can show their waveform for lining up cuts with sound.
class Waveforms : public QObject {
    Q_OBJECT

public:
    // Peaks per second of media.
    static constexpr int kRate = 100;

    explicit Waveforms(const QString &cacheDirectory = {}, QObject *parent = nullptr);
    ~Waveforms() override;

    static Waveforms *instance();
    // Starts reading the file's peaks if they are not known yet. Main thread
    // only: it may start ffmpeg.
    void request(const QString &path);
    // Peaks 0-255 for the file, or empty while they are being read. Safe
    // from Qt Quick's render thread, which is where painting happens on a
    // real GPU; it never starts anything.
    QVector<quint8> peaks(const QString &path) const;
    QString error() const { return m_error; }

signals:
    void ready(const QString &path);

private:
    void startNext();
    void finished(int code, QProcess::ExitStatus status);
    QString cachePath(const QString &path) const;

    QString m_cache;
    QString m_ffmpeg;
    QString m_error;
    mutable QMutex m_lock;
    QHash<QString, QVector<quint8>> m_peaks;
    QStringList m_queue;
    QSet<QString> m_failed;
    QProcess m_process;
    QString m_current;
    QByteArray m_buffer;
    QVector<quint8> m_building;
    static Waveforms *s_instance;
};

// Draws the peaks of resource between two media times, filling the item.
class WaveformItem : public QQuickPaintedItem {
    Q_OBJECT
    Q_PROPERTY(QString resource MEMBER m_resource WRITE setResource NOTIFY changed)
    Q_PROPERTY(double from MEMBER m_from NOTIFY changed)
    Q_PROPERTY(double to MEMBER m_to NOTIFY changed)
    Q_PROPERTY(QColor color MEMBER m_color NOTIFY changed)
    Q_PROPERTY(bool loaded READ loaded NOTIFY changed)

public:
    explicit WaveformItem(QQuickItem *parent = nullptr);
    void paint(QPainter *painter) override;
    void setResource(const QString &resource);
    bool loaded() const;
    void componentComplete() override;

signals:
    void changed();

private:
    QString m_resource;
    double m_from = 0, m_to = 0;
    QColor m_color = QColor(255, 255, 255, 120);
};
