#include "exporter.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QThread>

#include "project.h"

Exporter::Exporter(Project *project, QObject *parent) : QObject(parent), m_project(project) {
    m_process.setProcessChannelMode(QProcess::SeparateChannels);
    connect(&m_process, &QProcess::readyReadStandardError, this, &Exporter::readProgress);
    connect(&m_process, &QProcess::finished, this, &Exporter::done);
    connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            emit failed(tr("melt could not start: %1").arg(m_process.errorString()));
            emit runningChanged();
        }
    });
}

Exporter::~Exporter() {
    if (running()) {
        m_cancelled = true;
        m_process.kill();
        m_process.waitForFinished(2000);
        QFile::remove(m_partial);
    }
}

QStringList Exporter::arguments(const QString &projectFile, const QString &partial, const QString &suffix) {
    const QString threads = QString::number(qMax(1, QThread::idealThreadCount()));
    const QString format = suffix == "mkv" ? "matroska" : suffix == "mov" ? "mov" : "mp4";
    QStringList args{projectFile, "-progress", "-consumer", "avformat:" + partial,
                     "f=" + format, "vcodec=libx264", "preset=medium", "crf=18", "pix_fmt=yuv420p",
                     "acodec=aac", "ab=192k", "threads=0", "real_time=-" + threads};
    if (format != "matroska")
        args << "movflags=+faststart";
    return args;
}

bool Exporter::start(const QString &target) {
    if (running())
        return false;
    if (!m_project->hasTimeline()) {
        emit failed(tr("There is nothing to export yet."));
        return false;
    }
    const QString melt = QStandardPaths::findExecutable("melt");
    if (melt.isEmpty()) {
        emit failed(tr("melt is not installed, so the project cannot be exported. Install the mlt package."));
        return false;
    }
    QFileInfo info(target);
    QString suffix = info.suffix().toLower();
    if (suffix != "mp4" && suffix != "mkv" && suffix != "mov") {
        info = QFileInfo(target + ".mp4");
        suffix = "mp4";
    }
    const QString output = info.absoluteFilePath();
    if (m_project->mediaPaths().contains(output)) {
        emit failed(tr("%1 is used in the project, so the export will not overwrite it.").arg(info.fileName()));
        return false;
    }
    if (!QFileInfo(info.absolutePath()).isWritable()) {
        emit failed(tr("%1 is not writable.").arg(info.absolutePath()));
        return false;
    }

    // melt reads the project as saved now, paths relative to the project.
    const QString cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    QDir().mkpath(cache);
    m_projectFile = std::make_unique<QTemporaryFile>(cache + "/export-XXXXXX.mlt");
    if (!m_projectFile->open()) {
        emit failed(tr("The project could not be prepared for export: %1").arg(m_projectFile->errorString()));
        return false;
    }
    m_projectFile->write(m_project->toXml().toUtf8());
    m_projectFile->flush();

    m_output = output;
    m_partial = info.absolutePath() + "/." + info.completeBaseName() + ".partial." + suffix;
    m_log.clear();
    m_cancelled = false;
    m_progress = 0;
    emit progressChanged();
    m_process.start(melt, arguments(m_projectFile->fileName(), m_partial, suffix));
    emit runningChanged();
    return true;
}

void Exporter::cancel() {
    if (!running())
        return;
    m_cancelled = true;
    m_process.terminate();
    if (!m_process.waitForFinished(2000))
        m_process.kill();
}

void Exporter::readProgress() {
    const QString text = QString::fromUtf8(m_process.readAllStandardError());
    m_log = (m_log + text).right(4000);
    static const QRegularExpression percentage(R"(percentage:\s*(\d+))");
    auto it = percentage.globalMatch(text);
    int last = -1;
    while (it.hasNext())
        last = it.next().captured(1).toInt();
    if (last >= 0 && last / 100.0 != m_progress) {
        m_progress = last / 100.0;
        emit progressChanged();
    }
}

void Exporter::done(int code, QProcess::ExitStatus status) {
    m_projectFile.reset();
    const bool ok = !m_cancelled && status == QProcess::NormalExit && code == 0 && QFileInfo(m_partial).size() > 0;
    if (ok) {
        QFile::remove(m_output);
        if (QFile::rename(m_partial, m_output)) {
            m_progress = 1;
            emit progressChanged();
            emit runningChanged();
            emit finished(m_output);
            return;
        }
    }
    QFile::remove(m_partial);
    emit runningChanged();
    if (m_cancelled)
        return;
    const QString tail = m_log.trimmed().split('\n').filter(QRegularExpression("\\S")).mid(-3).join('\n');
    emit failed(ok ? tr("%1 could not be written.").arg(m_output)
                   : tr("melt stopped with an error.") + (tail.isEmpty() ? QString() : "\n" + tail));
}
