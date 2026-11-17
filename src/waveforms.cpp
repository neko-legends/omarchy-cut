#include "waveforms.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPainter>
#include <QSaveFile>
#include <QStandardPaths>
#include <cmath>

Waveforms *Waveforms::s_instance = nullptr;

namespace {
// Read at 4 kHz mono: enough for peaks, cheap to decode.
const int kSampleRate = 4000;
const int kSamplesPerPeak = kSampleRate / Waveforms::kRate;
}  // namespace

Waveforms::Waveforms(const QString &cacheDirectory, QObject *parent)
    : QObject(parent),
      m_cache(cacheDirectory.isEmpty()
                  ? QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + "/peaks"
                  : cacheDirectory) {
    s_instance = this;
    QDir().mkpath(m_cache);
    m_ffmpeg = QStandardPaths::findExecutable("ffmpeg");
    if (m_ffmpeg.isEmpty())
        m_error = tr("ffmpeg is not installed, so clips show no waveforms.");
    m_process.setProcessChannelMode(QProcess::SeparateChannels);
    connect(&m_process, &QProcess::readyReadStandardOutput, this, [this] {
        m_buffer += m_process.readAllStandardOutput();
        const int samples = m_buffer.size() / 2;
        const int whole = samples / kSamplesPerPeak;
        const auto *data = reinterpret_cast<const qint16 *>(m_buffer.constData());
        for (int p = 0; p < whole; ++p) {
            int peak = 0;
            for (int i = 0; i < kSamplesPerPeak; ++i)
                peak = qMax(peak, std::abs(int(data[p * kSamplesPerPeak + i])));
            m_building.append(quint8(qMin(255, peak / 128)));
        }
        m_buffer.remove(0, whole * kSamplesPerPeak * 2);
    });
    connect(&m_process, &QProcess::finished, this, &Waveforms::finished);
    connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            m_failed.insert(m_current);
            m_current.clear();
            startNext();
        }
    });
}

Waveforms::~Waveforms() {
    if (m_process.state() != QProcess::NotRunning) {
        m_process.kill();
        m_process.waitForFinished(1000);
    }
    if (s_instance == this)
        s_instance = nullptr;
}

Waveforms *Waveforms::instance() { return s_instance; }

QString Waveforms::cachePath(const QString &path) const {
    const QFileInfo info(path);
    const QByteArray key = info.absoluteFilePath().toUtf8() + '|' + QByteArray::number(info.size()) + '|'
                           + QByteArray::number(info.lastModified().toMSecsSinceEpoch());
    return m_cache + "/" + QCryptographicHash::hash(key, QCryptographicHash::Sha1).toHex() + ".peaks";
}

QVector<quint8> Waveforms::peaks(const QString &path) const {
    QMutexLocker lock(&m_lock);
    return m_peaks.value(path);
}

void Waveforms::request(const QString &path) {
    if (path.isEmpty() || m_failed.contains(path) || m_queue.contains(path) || m_current == path)
        return;
    {
        QMutexLocker lock(&m_lock);
        if (m_peaks.contains(path))
            return;
    }
    if (!QFileInfo(path).isFile())
        return;
    QFile cached(cachePath(path));
    if (cached.open(QIODevice::ReadOnly)) {
        const QByteArray data = cached.readAll();
        QVector<quint8> peaks(data.size());
        std::copy(data.begin(), data.end(), peaks.begin());
        {
            QMutexLocker lock(&m_lock);
            m_peaks.insert(path, peaks);
        }
        emit ready(path);
        return;
    }
    m_queue.append(path);
    startNext();
}

void Waveforms::startNext() {
    if (m_process.state() != QProcess::NotRunning || m_queue.isEmpty())
        return;
    m_current = m_queue.takeFirst();
    m_buffer.clear();
    m_building.clear();
    if (m_ffmpeg.isEmpty()) {
        m_failed.insert(m_current);
        m_current.clear();
        m_queue.clear();
        return;
    }
    m_process.start(m_ffmpeg, {"-v", "error", "-nostdin", "-i", m_current, "-vn", "-ac", "1", "-ar",
                               QString::number(kSampleRate), "-f", "s16le", "-"});
}

void Waveforms::finished(int code, QProcess::ExitStatus status) {
    const QString path = m_current;
    m_current.clear();
    if (status == QProcess::NormalExit && code == 0 && !m_building.isEmpty()) {
        QSaveFile file(cachePath(path));
        if (file.open(QIODevice::WriteOnly)) {
            file.write(reinterpret_cast<const char *>(m_building.constData()), m_building.size());
            file.commit();
        }
        {
            QMutexLocker lock(&m_lock);
            m_peaks.insert(path, m_building);
        }
        emit ready(path);
    } else {
        // No sound in it, or not readable: draw nothing rather than retry.
        m_failed.insert(path);
    }
    m_building.clear();
    startNext();
}

WaveformItem::WaveformItem(QQuickItem *parent) : QQuickPaintedItem(parent) {
    setAntialiasing(false);
    connect(this, &WaveformItem::changed, this, [this] { update(); });
    if (auto *waveforms = Waveforms::instance())
        connect(waveforms, &Waveforms::ready, this, [this](const QString &path) {
            if (path == m_resource)
                emit changed();
        });
}

void WaveformItem::setResource(const QString &resource) {
    if (resource == m_resource)
        return;
    m_resource = resource;
    if (isComponentComplete())
        if (auto *waveforms = Waveforms::instance())
            waveforms->request(m_resource);
    emit changed();
}

void WaveformItem::componentComplete() {
    QQuickPaintedItem::componentComplete();
    if (auto *waveforms = Waveforms::instance())
        waveforms->request(m_resource);
}

bool WaveformItem::loaded() const {
    auto *waveforms = Waveforms::instance();
    return waveforms && !waveforms->peaks(m_resource).isEmpty();
}

void WaveformItem::paint(QPainter *painter) {
    auto *waveforms = Waveforms::instance();
    const QVector<quint8> data = waveforms ? waveforms->peaks(m_resource) : QVector<quint8>();
    const QVector<quint8> *peaks = &data;
    if (peaks->isEmpty() || m_to <= m_from || width() < 1)
        return;
    const int columns = int(width());
    const double middle = height() / 2;
    const double perColumn = (m_to - m_from) * Waveforms::kRate / columns;
    painter->setPen(Qt::NoPen);
    painter->setBrush(m_color);
    for (int x = 0; x < columns; ++x) {
        const int first = int(std::floor(m_from * Waveforms::kRate + x * perColumn));
        const int last = qMax(first, int(std::floor(m_from * Waveforms::kRate + (x + 1) * perColumn)) - 1);
        if (first >= peaks->size())
            break;
        int peak = 0;
        for (int i = qMax(0, first); i <= last && i < peaks->size(); ++i)
            peak = qMax(peak, int(peaks->at(i)));
        // A square-root scale shows quiet passages as well as loud ones.
        const double h = std::sqrt(peak / 255.0) * middle;
        painter->drawRect(QRectF(x, middle - h, 1, qMax(1.0, 2 * h)));
    }
}
