#pragma once

#include <QObject>
#include <QProcess>
#include <QTemporaryFile>
#include <memory>

class Project;

// Renders the project with the melt command, the same renderer Shotcut's
// export runs, into H.264 and AAC. The file is written beside the target
// under a hidden name and renamed when melt finishes, so a cancelled or
// failed export never leaves a broken video where the real one should be.
class Exporter : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool running READ running NOTIFY runningChanged)
    Q_PROPERTY(double progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(QString output READ output NOTIFY runningChanged)

public:
    explicit Exporter(Project *project, QObject *parent = nullptr);
    ~Exporter() override;

    bool running() const { return m_process.state() != QProcess::NotRunning; }
    double progress() const { return m_progress; }
    QString output() const { return m_output; }

    Q_INVOKABLE bool start(const QString &output);
    Q_INVOKABLE void cancel();
    // The melt arguments for a project file and a partial output file.
    static QStringList arguments(const QString &projectFile, const QString &partial, const QString &suffix);

signals:
    void runningChanged();
    void progressChanged();
    void finished(const QString &output);
    void failed(const QString &message);

private:
    void readProgress();
    void done(int code, QProcess::ExitStatus status);

    Project *m_project;
    QProcess m_process;
    std::unique_ptr<QTemporaryFile> m_projectFile;
    QString m_output, m_partial, m_log;
    double m_progress = 0;
    bool m_cancelled = false;
};
