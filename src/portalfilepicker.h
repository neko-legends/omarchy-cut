#pragma once

#include <QDBusArgument>
#include <QDBusContext>
#include <QHash>
#include <QVariantMap>

#include "filepicker.h"

// Asks xdg-desktop-portal's FileChooser, which Omarchy routes to its own
// file dialog, instead of drawing a Qt one.
class PortalFilePicker : public FilePicker, protected QDBusContext {
    Q_OBJECT

public:
    explicit PortalFilePicker(QObject *parent = nullptr);

    void openFiles(const QString &purpose, const QString &title, const QString &kind, bool multiple) override;
    void saveFile(const QString &purpose, const QString &title, const QString &kind,
                  const QString &suggestedPath) override;

private slots:
    void handleResponse(uint response, const QVariantMap &results);

private:
    void request(const QString &method, const QString &purpose, const QString &title, QVariantMap options,
                 const QString &kind);
    void listen(const QString &handle, const QString &purpose);

    QHash<QString, QString> m_pending;
    int m_counter = 0;
};
