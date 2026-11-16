#pragma once

#include <QObject>
#include <QStringList>

// Open and save dialogs, behind an interface so tests can answer them. The
// purpose string comes back with the answer so the window knows which
// question it was.
class FilePicker : public QObject {
    Q_OBJECT

public:
    using QObject::QObject;
    // kind is "project", "media", "any" (opening) or "video" (exporting).
    Q_INVOKABLE virtual void openFiles(const QString &purpose, const QString &title, const QString &kind,
                                       bool multiple) = 0;
    Q_INVOKABLE virtual void saveFile(const QString &purpose, const QString &title, const QString &kind,
                                      const QString &suggestedPath) = 0;

signals:
    void picked(const QString &purpose, const QStringList &paths);
    void failed(const QString &message);
};
