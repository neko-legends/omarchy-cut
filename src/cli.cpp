// Commands that need no display, in the manner of Hype's src/cli.cpp, so
// agents and scripts can inspect and render projects.
#include "cli.h"

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <cstdio>

#include "exporter.h"
#include "project.h"

namespace {

void out(const QString &text) {
    std::fputs(text.toUtf8().constData(), stdout);
    std::fflush(stdout);
}
void err(const QString &text) {
    std::fputs((text + "\n").toUtf8().constData(), stderr);
}

int usage(int code) {
    (code ? err : out)(
        "Usage:\n"
        "  omarchy-cut [FILE]                     open the editor, optionally with a project or media file\n"
        "  omarchy-cut info FILE [--json]         describe an MLT project's profile, tracks and clips\n"
        "  omarchy-cut export FILE OUT [--json]   render a project or media file to MP4/MKV/MOV with melt\n"
        "  omarchy-cut skill install              install the agent skill to ~/.claude/skills/omarchy-cut\n"
        "  omarchy-cut --version\n");
    return code;
}

int fail(bool json, const QString &message) {
    if (json)
        out(QJsonDocument(QJsonObject{{"ok", false}, {"error", message}}).toJson(QJsonDocument::Compact) + "\n");
    err(message);
    return 1;
}

int info(const QString &path, bool json) {
    Project project;
    if (!project.open(path))
        return fail(json, project.lastError());
    QJsonArray tracks;
    QString text = QString("%1: %2x%3 at %4 fps, %5 frames (%6)\n")
                       .arg(QFileInfo(path).fileName())
                       .arg(project.width())
                       .arg(project.height())
                       .arg(project.fps())
                       .arg(project.length())
                       .arg(project.timecode(project.length()));
    for (const QVariant &value : project.tracks()) {
        const QVariantMap track = value.toMap();
        QJsonArray clips;
        text += QString("  %1%2%3\n")
                    .arg(track["name"].toString(), track["hidden"].toBool() ? " (hidden)" : "",
                         track["muted"].toBool() ? " (muted)" : "");
        for (const QVariant &clipValue : track["clips"].toList()) {
            const QVariantMap clip = clipValue.toMap();
            clips.append(QJsonObject::fromVariantMap(clip));
            text += QString("    %1  %2  %3\n")
                        .arg(project.timecode(clip["start"].toInt()),
                             project.timecode(clip["length"].toInt()), clip["name"].toString());
        }
        QJsonObject object = QJsonObject::fromVariantMap(track);
        object["clips"] = clips;
        tracks.append(object);
    }
    if (json)
        out(QJsonDocument(QJsonObject{{"ok", true},
                                      {"width", project.width()},
                                      {"height", project.height()},
                                      {"fps", project.fps()},
                                      {"length", project.length()},
                                      {"tracks", tracks}})
                .toJson(QJsonDocument::Compact) + "\n");
    else
        out(text);
    return 0;
}

int exportProject(const QString &path, const QString &output, bool json) {
    Project project;
    if (!project.open(path))
        return fail(json, project.lastError());
    Exporter exporter(&project);
    QEventLoop loop;
    int code = 0;
    QString message, written;
    QObject::connect(&exporter, &Exporter::finished, &loop, [&](const QString &file) { written = file; loop.quit(); });
    QObject::connect(&exporter, &Exporter::failed, &loop, [&](const QString &error) { message = error; code = 1; loop.quit(); });
    QObject::connect(&exporter, &Exporter::progressChanged, [&] {
        if (!json)
            err(QString("%1%").arg(qRound(exporter.progress() * 100)));
    });
    if (!exporter.start(output))
        return fail(json, message);
    loop.exec();
    if (code)
        return fail(json, message);
    if (json)
        out(QJsonDocument(QJsonObject{{"ok", true}, {"output", written}}).toJson(QJsonDocument::Compact) + "\n");
    else
        out(written + "\n");
    return 0;
}

int installSkill() {
    QFile source(":/skill/SKILL.md");
    if (!source.open(QIODevice::ReadOnly)) {
        err("The bundled skill is missing.");
        return 1;
    }
    const QString directory = QDir::homePath() + "/.claude/skills/omarchy-cut";
    QDir().mkpath(directory);
    QSaveFile target(directory + "/SKILL.md");
    if (!target.open(QIODevice::WriteOnly) || target.write(source.readAll()) < 0 || !target.commit()) {
        err(QString("%1 cannot be written: %2").arg(target.fileName(), target.errorString()));
        return 1;
    }
    out("Installed " + target.fileName() + "\n");
    return 0;
}

}  // namespace

bool Cli::isCommand(const QStringList &arguments) {
    if (arguments.size() < 2)
        return false;
    const QString command = arguments.at(1);
    return QStringList{"info", "export", "skill", "help", "--help", "-h", "--version"}.contains(command);
}

int Cli::run(const QStringList &arguments) {
    QStringList args = arguments.mid(1);
    const bool json = args.removeAll("--json") > 0;
    const QString command = args.value(0);
    if (command == "--version") {
        out(QCoreApplication::applicationVersion() + "\n");
        return 0;
    }
    if (command == "help" || command == "--help" || command == "-h")
        return usage(0);
    if (command == "info" && args.size() == 2)
        return info(args.at(1), json);
    if (command == "export" && args.size() == 3)
        return exportProject(args.at(1), args.at(2), json);
    if (command == "skill" && args.value(1) == "install")
        return installSkill();
    return usage(1);
}
