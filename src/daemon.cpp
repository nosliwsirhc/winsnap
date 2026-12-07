#include "daemon.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QSaveFile>
#include <QScreen>
#include <LayerShellQt/Window>

#include "hyprsocket.h"

namespace {

QString findHelperPlugin() {
    const QString appDir = QCoreApplication::applicationDirPath();
    const QStringList candidates = {
        appDir + QStringLiteral("/winsnap-hypr.so"),
        QDir::cleanPath(appDir + QStringLiteral("/../lib/winsnap/winsnap-hypr.so")),
        QDir::cleanPath(appDir + QStringLiteral("/../lib64/winsnap/winsnap-hypr.so")),
        QStringLiteral("/usr/lib/winsnap/winsnap-hypr.so"),
    };
    for (const QString &path : candidates) {
        if (QFileInfo::exists(path))
            return path;
    }
    return {};
}

} // namespace

DragSnapDaemon::DragSnapDaemon(QObject *parent)
    : QObject(parent), m_cmdSocket(HyprSocket::defaultCommandSocket()),
      m_eventSocket(HyprSocket::defaultEventSocket()), m_hypr(this, {}, QStringLiteral("")) {
    m_reconnect.setSingleShot(true);
    m_reconnect.setInterval(1500);
    connect(&m_reconnect, &QTimer::timeout, this, &DragSnapDaemon::connectEventSocket);

    m_contextDebounce.setSingleShot(true);
    m_contextDebounce.setInterval(120);
    connect(&m_contextDebounce, &QTimer::timeout, this, &DragSnapDaemon::refreshLayoutContext);

    // Fast 40 Hz tracking while a drag is actively in progress.
    m_dragTimer.setInterval(25);
    connect(&m_dragTimer, &QTimer::timeout, this, &DragSnapDaemon::pollDragSample);

    // Lightweight 50 ms watch used only when floating windows exist on the
    // active workspace, catching titlebar drags even if a compositor plugin
    // consumes the initial mouse-down event.
    m_watchTimer.setInterval(50);
    connect(&m_watchTimer, &QTimer::timeout, this, &DragSnapDaemon::pollDragSample);

    connect(&m_hypr, &HyprClient::snapshotReady, this, &DragSnapDaemon::applySnapshot);
    connect(&m_settings, &SettingsStore::changed, this, &DragSnapDaemon::syncControllerSettings);

    connect(&m_controller, &DragSnapController::previewUpdated, this,
            [this](bool visible, const QString &monitorName, const QRect &monitorBounds, const QString &zoneId,
                   const SnapRect &rect) {
                if (visible)
                    showOverlay(monitorName, monitorBounds, zoneId, rect);
                else
                    hideOverlay();
            });

    connect(&m_controller, &DragSnapController::snapRequested, this,
            [this](const QString &address, const QString &zone, const SnapRect &rect, const WindowGeometry &beforeDrag,
                   bool wasFloating, int fullscreenMode) {
                qInfo().noquote() << QStringLiteral("Winsnap: snapping %1 to %2 (%3x%4+%5+%6, wasFloating=%7)")
                                         .arg(address, zone)
                                         .arg(rect.width)
                                         .arg(rect.height)
                                         .arg(rect.x)
                                         .arg(rect.y)
                                         .arg(wasFloating ? QStringLiteral("true") : QStringLiteral("false"));
                m_undo.reload();
                m_undo.recordBeforeSnap(address, beforeDrag);
                auto applySnap = [this, address, rect, wasFloating, fullscreenMode] {
                    if (!HyprSocket::snapWindow(m_cmdSocket, address, rect, wasFloating, fullscreenMode))
                        m_hypr.snapWindow(address, rect, wasFloating, fullscreenMode);
                    m_contextDebounce.start();
                };
                if (!wasFloating) {
                    // Let Hyprland's dragEnd() finish returning before floating
                    // and placing the formerly tiled window.
                    QTimer::singleShot(15, this, applySnap);
                } else {
                    applySnap();
                }
            });

    connect(&m_hypr, &HyprClient::commandFinished, this, [](bool ok, const QString &error) {
        if (!ok)
            qWarning().noquote() << QStringLiteral("Winsnap: snap dispatch failed:") << error;
    });

    connect(&m_events, &QLocalSocket::readyRead, this, [this] { handleEventBytes(m_events.readAll()); });
    connect(&m_events, &QLocalSocket::connected, this, [this] {
        m_eventBuffer.clear();
        loadHelperPlugin();
        if (!m_pluginLoaded)
            m_hooksInstalled = HyprSocket::installMouseHooks(m_cmdSocket);
        refreshLayoutContext();
    });
    connect(&m_events, &QLocalSocket::disconnected, this, [this] {
        m_mouseDown = false;
        m_dragTimer.stop();
        m_watchTimer.stop();
        m_controller.cancel();
        if (!m_eventSocket.isEmpty())
            m_reconnect.start();
    });
    connect(&m_events, &QLocalSocket::errorOccurred, this, [this](QLocalSocket::LocalSocketError) {
        if (!m_eventSocket.isEmpty() && m_events.state() == QLocalSocket::UnconnectedState)
            m_reconnect.start();
    });
}

DragSnapDaemon::~DragSnapDaemon() {
    stop();
}

void DragSnapDaemon::attachOverlayWindow(QQuickWindow *window) {
    m_overlayWindow = window;
    if (!m_overlayWindow)
        return;

    // Do NOT call setMask(QRegion()): on Qt Wayland, an empty QRegion clears
    // the mask and sets wl_surface.set_input_region(nullptr), which blocks all
    // pointer clicks on the entire screen. WindowTransparentForInput alone sets
    // an empty wl_region so pointer events pass straight through.
    m_overlayWindow->setFlag(Qt::FramelessWindowHint, true);
    m_overlayWindow->setFlag(Qt::WindowTransparentForInput, true);
    m_overlayWindow->setFlag(Qt::WindowDoesNotAcceptFocus, true);
    configureLayerShell(m_overlayWindow, {});
}

void DragSnapDaemon::configureLayerShell(QQuickWindow *window, const QString &monitorName) {
    if (!window)
        return;

    if (auto *layer = LayerShellQt::Window::get(window)) {
        layer->setLayer(LayerShellQt::Window::LayerTop);
        layer->setAnchors(LayerShellQt::Window::Anchors(LayerShellQt::Window::AnchorTop
                                                        | LayerShellQt::Window::AnchorBottom
                                                        | LayerShellQt::Window::AnchorLeft
                                                        | LayerShellQt::Window::AnchorRight));
        layer->setExclusiveZone(-1);
        layer->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityNone);
        layer->setActivateOnShow(false);
        layer->setScope(QStringLiteral("winsnap-overlay"));

        if (!monitorName.isEmpty()) {
            for (QScreen *screen : QGuiApplication::screens()) {
                if (screen->name() == monitorName) {
                    layer->setScreen(screen);
                    window->setScreen(screen);
                    break;
                }
            }
        }
    }
}

void DragSnapDaemon::start() {
    // Loading the helper plugin and initial layout snapshot happens once the
    // event socket connects (avoiding a duplicate load/refresh on startup).
    if (m_eventSocket.isEmpty()) {
        loadHelperPlugin();
        if (!m_pluginLoaded)
            m_hooksInstalled = HyprSocket::installMouseHooks(m_cmdSocket);
        refreshLayoutContext();
        return;
    }
    connectEventSocket();
}

void DragSnapDaemon::stop() {
    m_reconnect.stop();
    m_contextDebounce.stop();
    m_dragTimer.stop();
    m_watchTimer.stop();
    m_events.disconnect(this);
    m_events.abort();
    m_controller.cancel();
    if (m_hooksInstalled) {
        HyprSocket::removeMouseHooks(m_cmdSocket);
        m_hooksInstalled = false;
    }
    unloadHelperPlugin();
}

void DragSnapDaemon::loadHelperPlugin() {
    const QString sourcePath = findHelperPlugin();
    if (sourcePath.isEmpty() || m_cmdSocket.isEmpty()) {
        m_pluginLoaded = false;
        m_controller.setExactReleaseEvents(false);
        return;
    }

    // Stage a content-hashed copy in XDG_RUNTIME_DIR so glibc's dlopen cache
    // loads updated builds immediately without requiring a compositor restart.
    QString loadPath = sourcePath;
    QString stagedFileName;
    QFile srcFile(sourcePath);
    const QString runtimeDir = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (!runtimeDir.isEmpty() && srcFile.open(QIODevice::ReadOnly)) {
        const QByteArray bytes = srcFile.readAll();
        const QString hash = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex().left(12));
        stagedFileName = QStringLiteral("winsnap-hypr-") + hash + QStringLiteral(".so");
        const QString staged = runtimeDir + QLatin1Char('/') + stagedFileName;
        if (!QFileInfo::exists(staged)) {
            QSaveFile out(staged);
            out.setDirectWriteFallback(false);
            if (out.open(QIODevice::WriteOnly) && out.write(bytes) == bytes.size() && out.commit())
                QFile::setPermissions(staged, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        }
        if (QFileInfo::exists(staged))
            loadPath = staged;
    }

    if (m_pluginLoaded && !m_pluginPath.isEmpty() && m_pluginPath != loadPath)
        unloadHelperPlugin();

    if (!runtimeDir.isEmpty() && !stagedFileName.isEmpty()) {
        QDir rtDir(runtimeDir);
        for (const QString &entry : rtDir.entryList({QStringLiteral("winsnap-hypr-*.so")}, QDir::Files)) {
            if (entry != stagedFileName)
                rtDir.remove(entry);
        }
    }

    m_pluginPath = loadPath;
    const QByteArray resp = HyprSocket::request(m_cmdSocket, QByteArrayLiteral("plugin load ") + m_pluginPath.toUtf8());
    const QByteArray trimmed = resp.trimmed().toLower();
    m_pluginLoaded = trimmed == "ok" || trimmed.contains("already loaded") || trimmed.contains("cannot load a plugin twice");
    m_controller.setExactReleaseEvents(m_pluginLoaded);
    if (m_pluginLoaded) {
        if (trimmed == "ok")
            qInfo().noquote() << QStringLiteral("Winsnap: loaded Hyprland pointer plugin %1").arg(m_pluginPath);
        if (m_hooksInstalled) {
            HyprSocket::removeMouseHooks(m_cmdSocket);
            m_hooksInstalled = false;
        }
    } else {
        qWarning().noquote() << QStringLiteral("Winsnap: helper plugin unavailable (%1); using fallback release detection")
                                    .arg(QString::fromUtf8(resp.trimmed()));
    }
}

void DragSnapDaemon::unloadHelperPlugin() {
    if (!m_pluginLoaded || m_pluginPath.isEmpty() || m_cmdSocket.isEmpty())
        return;
    HyprSocket::request(m_cmdSocket, QByteArrayLiteral("plugin unload ") + m_pluginPath.toUtf8());
    m_pluginLoaded = false;
    m_controller.setExactReleaseEvents(false);
}

void DragSnapDaemon::connectEventSocket() {
    if (m_eventSocket.isEmpty())
        return;
    if (m_events.state() == QLocalSocket::ConnectedState || m_events.state() == QLocalSocket::ConnectingState)
        return;
    m_events.connectToServer(m_eventSocket);
}

void DragSnapDaemon::handleEventBytes(const QByteArray &chunk) {
    m_eventBuffer.append(chunk);
    while (true) {
        const int nl = m_eventBuffer.indexOf('\n');
        if (nl < 0)
            break;
        const QByteArray line = m_eventBuffer.left(nl).trimmed();
        m_eventBuffer.remove(0, nl + 1);
        if (!line.isEmpty())
            handleEventLine(line);
    }
}

void DragSnapDaemon::handleEventLine(const QByteArray &line) {
    if (line.startsWith("custom>>winsnap_drag_move,")) {
        // Compositor owns this drag; stop fallback polling timers so they
        // never race with onDragMove / onDragEnd.
        m_dragTimer.stop();
        m_watchTimer.stop();
        const bool draggingTiled = line.endsWith(",1");
        const DragSample sample = HyprSocket::queryDragSample(m_cmdSocket, m_lastSnapshot.hyprbarsEnabled);
        m_controller.onDragMove(sample, draggingTiled);
        return;
    }

    if (line == "custom>>winsnap_drag_end") {
        m_mouseDown = false;
        m_dragTimer.stop();
        const DragSample sample = HyprSocket::queryDragSample(m_cmdSocket, m_lastSnapshot.hyprbarsEnabled);
        m_controller.onDragEnd(sample);
        updateWatchTimer();
        return;
    }

    if (line == "custom>>winsnap_btn_down" || (!m_pluginLoaded && line == "custom>>winsnap_down")) {
        m_mouseDown = true;
        const DragSample sample = HyprSocket::queryDragSample(m_cmdSocket, m_lastSnapshot.hyprbarsEnabled);
        m_controller.onMouseDown(sample);
        // Only poll for floating windows (e.g. hyprbars titlebar drags); tiled
        // drags are pushed directly by CDragStateController via winsnap_drag_move.
        if (sample.ok && sample.hasWindow && sample.window.floating && sample.window.fullscreen == 0) {
            if (!m_dragTimer.isActive())
                m_dragTimer.start();
        }
        return;
    }

    if (line == "custom>>winsnap_btn_up" || (!m_pluginLoaded && line == "custom>>winsnap_up")) {
        m_mouseDown = false;
        m_dragTimer.stop();
        const DragSample sample = HyprSocket::queryDragSample(m_cmdSocket, m_lastSnapshot.hyprbarsEnabled);
        m_controller.onMouseUp(sample);
        updateWatchTimer();
        return;
    }

    if (line.startsWith("configreloaded>>")) {
        loadHelperPlugin();
        if (!m_pluginLoaded)
            m_hooksInstalled = HyprSocket::installMouseHooks(m_cmdSocket);
        m_contextDebounce.start();
        return;
    }

    if (line.startsWith("workspace>>") || line.startsWith("workspacev2>>")) {
        if (m_controller.isDragging())
            m_controller.cancel();
        m_contextDebounce.start();
        return;
    }

    if (line.startsWith("openwindow>>") || line.startsWith("closewindow>>") || line.startsWith("changefloatingmode>>")
        || line.startsWith("fullscreen>>") || line.startsWith("monitoradded>>") || line.startsWith("monitorremoved>>")
        || line.startsWith("activewindow>>") || line.startsWith("activewindowv2>>")) {
        m_contextDebounce.start();
    }
}

void DragSnapDaemon::refreshLayoutContext() {
    m_hypr.refresh();
}

void DragSnapDaemon::applySnapshot(const HyprSnapshot &snap) {
    m_lastSnapshot = snap;
    if (!snap.available)
        return;

    m_hasFloatingOnWorkspace = false;
    for (const WindowInfo &w : snap.windows) {
        if (w.mapped && !w.hidden && w.floating && w.fullscreen == 0 && w.workspaceId == snap.activeWorkspaceId) {
            m_hasFloatingOnWorkspace = true;
            break;
        }
    }

    syncControllerSettings();
    updateWatchTimer();
}

void DragSnapDaemon::syncControllerSettings() {
    const int effectiveGap = m_settings.hasCustomGap() ? m_settings.gap() : m_lastSnapshot.gapsOut;
    const FrameMetrics metrics{effectiveGap, m_lastSnapshot.borderSize, m_lastSnapshot.titlebarHeight};
    m_controller.setLayoutContext(m_lastSnapshot.monitors, metrics);
    m_controller.setHotzoneSizes(m_settings.edgeMargin(), m_settings.cornerSize());
}

void DragSnapDaemon::updateWatchTimer() {
    // When the Hyprland pointer plugin is loaded, winsnap_btn_down wakes us
    // immediately on every press so we can sleep at 0% CPU while idle.
    if (m_pluginLoaded || m_dragTimer.isActive()) {
        m_watchTimer.stop();
        return;
    }
    if (m_hasFloatingOnWorkspace) {
        if (!m_watchTimer.isActive())
            m_watchTimer.start();
    } else {
        m_watchTimer.stop();
    }
}

void DragSnapDaemon::pollDragSample() {
    const int interval = m_dragTimer.isActive() ? m_dragTimer.interval() : m_watchTimer.interval();
    const DragSample sample = HyprSocket::queryDragSample(m_cmdSocket, m_lastSnapshot.hyprbarsEnabled);
    m_controller.onSample(sample, interval);

    if (m_controller.isDragging()) {
        m_watchTimer.stop();
        if (!m_dragTimer.isActive())
            m_dragTimer.start();
    } else if (!m_mouseDown && m_dragTimer.isActive()) {
        m_dragTimer.stop();
        updateWatchTimer();
    }
}

void DragSnapDaemon::showOverlay(const QString &monitorName, const QRect &monitorBounds, const QString &zoneId,
                                 const SnapRect &rect) {
    m_previewVisible = true;
    m_previewZone = zoneId;
    m_targetWidth = rect.width;
    m_targetHeight = rect.height;
    // Convert global layout coordinates into monitor-local coordinates for the
    // layer-shell surface anchored to that monitor.
    m_previewRect = QRect(rect.outerRect.x() - monitorBounds.x(), rect.outerRect.y() - monitorBounds.y(),
                          rect.outerRect.width(), rect.outerRect.height());
    emit previewChanged();

    if (!m_overlayWindow)
        return;

    if (m_overlayMonitor != monitorName) {
        m_overlayMonitor = monitorName;
        if (m_overlayWindow->isVisible())
            m_overlayWindow->hide();
        configureLayerShell(m_overlayWindow, monitorName);
    }

    if (!m_overlayWindow->isVisible())
        m_overlayWindow->show();
}

void DragSnapDaemon::hideOverlay() {
    if (!m_previewVisible && (!m_overlayWindow || !m_overlayWindow->isVisible()))
        return;
    m_previewVisible = false;
    emit previewChanged();
    if (m_overlayWindow && m_overlayWindow->isVisible())
        m_overlayWindow->hide();
}
