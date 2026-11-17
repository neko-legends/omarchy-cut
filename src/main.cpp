// omarchy-cut — a timeline video editor for Omarchy that opens and saves MLT
// (Shotcut) projects, and plays them in a window that behaves like any other.

#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QUrl>

#include "cli.h"
#include "exporter.h"
#include "player.h"
#include "portalfilepicker.h"
#include "project.h"
#include "theme.h"
#include "translator.h"
#include "videooutput.h"
#include "waveforms.h"

int main(int argc, char *argv[]) {
    QStringList arguments;
    for (int i = 0; i < argc; ++i)
        arguments << QString::fromLocal8Bit(argv[i]);

    if (Cli::isCommand(arguments)) {
        QCoreApplication app(argc, argv);
        app.setApplicationName("omarchy-cut");
        app.setApplicationVersion("0.1.0");
        return Cli::run(app.arguments());
    }

    QGuiApplication app(argc, argv);
    app.setApplicationName("omarchy-cut");
    app.setApplicationDisplayName("Omarchy Cut");
    app.setApplicationVersion("0.1.0");

    // Matches the window to omarchy-cut.desktop, so the compositor (Wayland
    // app_id) and the launcher pick up the installed icon.
    app.setDesktopFileName("omarchy-cut");
    app.setWindowIcon(QIcon::fromTheme("omarchy-cut"));

    QQuickStyle::setStyle("Material");

    // Installed before anything is translated, and every qsTr() binding is
    // re-evaluated when the Omarchy language changes.
    Translator translator;
    app.installTranslator(&translator);

    // After QGuiApplication, which sets the C library's locale from the
    // environment; MLT needs the C decimal point.
    Project::initializeMlt();

    Theme theme;
    Project project;
    Player player(&project);
    Exporter exporter(&project);
    PortalFilePicker picker;
    Waveforms waveforms;

    qmlRegisterType<VideoOutput>("OmarchyCut", 1, 0, "VideoOutput");
    qmlRegisterType<WaveformItem>("OmarchyCut", 1, 0, "Waveform");

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("project", &project);
    engine.rootContext()->setContextProperty("player", &player);
    engine.rootContext()->setContextProperty("exporter", &exporter);
    engine.rootContext()->setContextProperty("picker", &picker);
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;

    const QStringList files = app.arguments().mid(1);
    if (!files.isEmpty())
        project.open(files.first());

    const int code = app.exec();
    // Stop the audio thread before the timeline it reads goes away.
    QObject::disconnect(&project, nullptr, &player, nullptr);
    return code;
}
