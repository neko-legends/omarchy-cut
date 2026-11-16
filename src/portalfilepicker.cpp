#include "portalfilepicker.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QFileInfo>
#include <QUrl>

namespace {

// The portal's filter type, a(sa(us)): a name and (kind, pattern) rules,
// where kind 0 is a glob and 1 a MIME type.
struct Rule {
    uint kind;
    QString pattern;
};
struct Filter {
    QString name;
    QList<Rule> rules;
};
using Filters = QList<Filter>;

QDBusArgument &operator<<(QDBusArgument &argument, const Rule &rule) {
    argument.beginStructure();
    argument << rule.kind << rule.pattern;
    argument.endStructure();
    return argument;
}
const QDBusArgument &operator>>(const QDBusArgument &argument, Rule &rule) {
    argument.beginStructure();
    argument >> rule.kind >> rule.pattern;
    argument.endStructure();
    return argument;
}
QDBusArgument &operator<<(QDBusArgument &argument, const Filter &filter) {
    argument.beginStructure();
    argument << filter.name << filter.rules;
    argument.endStructure();
    return argument;
}
const QDBusArgument &operator>>(const QDBusArgument &argument, Filter &filter) {
    argument.beginStructure();
    argument >> filter.name >> filter.rules;
    argument.endStructure();
    return argument;
}

}  // namespace

Q_DECLARE_METATYPE(Rule)
Q_DECLARE_METATYPE(Filter)
Q_DECLARE_METATYPE(Filters)

namespace {

Filters filtersFor(const QString &kind) {
    const Filter project{QObject::tr("MLT projects"), {{0, "*.mlt"}, {0, "*.MLT"}}};
    const Filter media{QObject::tr("Video, audio, and images"), {{1, "video/*"}, {1, "audio/*"}, {1, "image/*"}}};
    const Filter video{QObject::tr("Video"), {{0, "*.mp4"}, {0, "*.mkv"}, {0, "*.mov"}}};
    const Filter all{QObject::tr("All files"), {{0, "*"}}};
    if (kind == "project")
        return {project, all};
    if (kind == "media")
        return {media, all};
    if (kind == "video")
        return {video};
    return {{QObject::tr("Projects and media"), project.rules + media.rules}, project, media, all};
}

}  // namespace

PortalFilePicker::PortalFilePicker(QObject *parent) : FilePicker(parent) {
    qDBusRegisterMetaType<Rule>();
    qDBusRegisterMetaType<QList<Rule>>();
    qDBusRegisterMetaType<Filter>();
    qDBusRegisterMetaType<Filters>();
}

void PortalFilePicker::openFiles(const QString &purpose, const QString &title, const QString &kind, bool multiple) {
    request("OpenFile", purpose, title, {{"multiple", multiple}}, kind);
}

void PortalFilePicker::saveFile(const QString &purpose, const QString &title, const QString &kind,
                                const QString &suggestedPath) {
    QVariantMap options;
    const QFileInfo info(suggestedPath);
    if (!info.fileName().isEmpty())
        options["current_name"] = info.fileName();
    if (!suggestedPath.isEmpty() && QFileInfo(info.absolutePath()).isDir())
        options["current_folder"] = QByteArray(info.absolutePath().toUtf8() + '\0');
    request("SaveFile", purpose, title, options, kind);
}

void PortalFilePicker::listen(const QString &handle, const QString &purpose) {
    m_pending.insert(handle, purpose);
    QDBusConnection::sessionBus().connect("org.freedesktop.portal.Desktop", handle, "org.freedesktop.portal.Request",
                                          "Response", this, SLOT(handleResponse(uint, QVariantMap)));
}

void PortalFilePicker::request(const QString &method, const QString &purpose, const QString &title,
                               QVariantMap options, const QString &kind) {
    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        emit failed(tr("The file dialog needs a D-Bus session, and there is none."));
        return;
    }
    // Subscribe before calling, at the path the portal will use, so a quick
    // answer is not missed.
    const QString token = QString("omarchycut%1_%2").arg(QCoreApplication::applicationPid()).arg(++m_counter);
    QString sender = bus.baseService().mid(1);
    sender.replace('.', '_');
    const QString expected = "/org/freedesktop/portal/desktop/request/" + sender + "/" + token;
    listen(expected, purpose);

    options["handle_token"] = token;
    options["modal"] = true;
    options["filters"] = QVariant::fromValue(filtersFor(kind));
    auto message = QDBusMessage::createMethodCall("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
                                                  "org.freedesktop.portal.FileChooser", method);
    message << QString() << title << options;
    auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(message), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher, expected, purpose] {
        watcher->deleteLater();
        QDBusPendingReply<QDBusObjectPath> reply = *watcher;
        if (reply.isError()) {
            m_pending.remove(expected);
            emit failed(tr("The file dialog is unavailable (%1). Check that xdg-desktop-portal is running.")
                            .arg(reply.error().message()));
            return;
        }
        // Older portals pick their own path.
        const QString handle = reply.value().path();
        if (handle != expected && m_pending.contains(expected)) {
            m_pending.remove(expected);
            listen(handle, purpose);
        }
    });
}

void PortalFilePicker::handleResponse(uint response, const QVariantMap &results) {
    const QString handle = message().path();
    if (!m_pending.contains(handle))
        return;
    const QString purpose = m_pending.take(handle);
    QDBusConnection::sessionBus().disconnect("org.freedesktop.portal.Desktop", handle,
                                             "org.freedesktop.portal.Request", "Response", this,
                                             SLOT(handleResponse(uint, QVariantMap)));
    if (response != 0)
        return;  // Cancelled.
    QStringList paths;
    for (const QString &uri : results.value("uris").toStringList()) {
        const QUrl url(uri);
        if (url.isLocalFile())
            paths << url.toLocalFile();
    }
    if (!paths.isEmpty())
        emit picked(purpose, paths);
}
