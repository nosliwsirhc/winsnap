// winsnap — snap floating windows into screen zones on Hyprland.

#include <QCoreApplication>
#include <QEventLoopLocker>
#include <QGuiApplication>
#include <QIcon>
#include <QKeySequence>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSocketNotifier>
#include <QTextStream>
#include <QTimer>
#include <QUrl>

#include <csignal>
#include <fcntl.h>
#include <unistd.h>

#include "backend.h"
#include "cli.h"
#include "daemon.h"
#include "hyprclient.h"
#include "theme.h"
#include "translator.h"

namespace {

int g_signalPipe[2] = {-1, -1};

void handleUnixSignal(int) {
    if (g_signalPipe[1] >= 0) {
        const char byte = 1;
        const ssize_t ignored = ::write(g_signalPipe[1], &byte, 1);
        Q_UNUSED(ignored);
    }
}

void installSignalShutdown(QCoreApplication &app) {
    if (::pipe2(g_signalPipe, O_NONBLOCK | O_CLOEXEC) != 0)
        return;
    std::signal(SIGINT, handleUnixSignal);
    std::signal(SIGTERM, handleUnixSignal);
    auto *notifier = new QSocketNotifier(g_signalPipe[0], QSocketNotifier::Read, &app);
    QObject::connect(notifier, &QSocketNotifier::activated, &app, [&app] {
        char buf[16];
        const ssize_t ignored = ::read(g_signalPipe[0], buf, sizeof(buf));
        Q_UNUSED(ignored);
        app.quit();
    });
}

} // namespace

int main(int argc, char *argv[]) {
    // Decide before constructing QGuiApplication so CLI commands, --help, and
    // --version work without a display server.
    if (Cli::isCliInvocation(argc, argv)) {
        qputenv("QT_QPA_PLATFORM", "offscreen");
        QCoreApplication cliApp(argc, argv);
        cliApp.setApplicationName("winsnap");
        cliApp.setApplicationVersion("0.1.0");
        HyprctlClient client;
        QTextStream out(stdout);
        QTextStream err(stderr);
        return Cli::run(cliApp.arguments().mid(1), client, {}, out, err);
    }

    QGuiApplication app(argc, argv);
    app.setApplicationName("winsnap");
    app.setApplicationVersion("0.1.0");

    // Background drag-to-edge Aero Snap service with Wayland layer-shell preview.
    if (argc > 1 && QString::fromLocal8Bit(argv[1]) == QStringLiteral("daemon")) {
        app.setQuitOnLastWindowClosed(false);
        // Keep the event loop refcount above zero while the overlay window is
        // hidden so transient QEventLoopLockers never quit the daemon.
        QEventLoopLocker keepDaemonAlive;
        QQuickStyle::setStyle("Material");
        installSignalShutdown(app);

        Translator translator;
        app.installTranslator(&translator);
        Theme theme;
        DragSnapDaemon daemon;

        QQmlApplicationEngine engine;
        QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("daemon", &daemon);
        engine.load(QUrl("qrc:/Overlay.qml"));
        if (engine.rootObjects().isEmpty())
            return 1;

        if (auto *overlay = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()))
            daemon.attachOverlayWindow(overlay);
        daemon.start();

        const int rc = app.exec();
        daemon.stop();
        return rc;
    }

    // Matches the window to winsnap.desktop, so the compositor (Wayland app_id)
    // and the launcher pick up the installed icon. The compiled-in copy covers
    // a run from build/, and needs qt6-svg's icon engine.
    app.setDesktopFileName("winsnap");
    app.setWindowIcon(QIcon::fromTheme("winsnap", QIcon(":/winsnap.svg")));

    QQuickStyle::setStyle("Material");

    // Installed before anything is translated, and every qsTr() binding is
    // re-evaluated when the Omarchy language changes.
    Translator translator;
    app.installTranslator(&translator);

    Theme theme;
    Backend backend;
    if (app.arguments().contains("--demo") || qEnvironmentVariableIntValue("WINSNAP_DEMO") == 1)
        backend.loadDemoSnapshot();
    else
        backend.refresh();

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    engine.rootContext()->setContextProperty("translator", &translator);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;

    // `omarchy agent look app` runs the app offscreen with these set, to see
    // the window without a display: size it to OMARCHY_LOOK_SIZE when given,
    // press the keys in OMARCHY_LOOK_KEYS through the window's Shortcuts,
    // save it once it has settled, and quit.
    if (const QString shot = qEnvironmentVariable("OMARCHY_LOOK_SCREENSHOT"); !shot.isEmpty()) {
        const QStringList size = qEnvironmentVariable("OMARCHY_LOOK_SIZE").split('x');
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()); window && size.size() == 2)
            window->resize(size[0].toInt(), size[1].toInt());
        const QStringList keys = qEnvironmentVariable("OMARCHY_LOOK_KEYS").split(' ', Qt::SkipEmptyParts);
        for (int i = 0; i < keys.size(); ++i) {
            QTimer::singleShot(800 + i * 300, &app, [&engine, key = QKeySequence(keys[i])] {
                for (QObject *shortcut : engine.rootObjects().constFirst()->findChildren<QObject *>()) {
                    if (qstrcmp(shortcut->metaObject()->className(), "QQuickShortcut") == 0
                        && shortcut->property("enabled").toBool()
                        && QKeySequence(shortcut->property("sequence").toString()) == key) {
                        QMetaObject::invokeMethod(shortcut, "activated");
                        break;
                    }
                }
            });
        }
        const int delay = qEnvironmentVariableIsSet("OMARCHY_LOOK_DELAY_MS") ? qEnvironmentVariableIntValue("OMARCHY_LOOK_DELAY_MS") : 1500;
        QTimer::singleShot(800 + keys.size() * 300 + delay, &app, [&engine, shot] {
            if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()))
                window->grabWindow().save(shot);
            QCoreApplication::quit();
        });
    }

    return app.exec();
}
