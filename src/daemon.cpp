#include "daemon.h"

#include <QDebug>
#include <QGuiApplication>
#include <QRegion>
#include <QScreen>
#include <LayerShellQt/Window>

#include "hyprsocket.h"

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

    // Lightweight 80 ms watch used only when floating windows exist on the
    // active workspace, catching titlebar drags even if a compositor plugin
    // consumes the initial mouse-down event.
    m_watchTimer.setInterval(80);
    connect(&m_watchTimer, &QTimer::timeout, this, &DragSnapDaemon::pollDragSample);

    // Hide the Wayland layer surface after its fade-out animation finishes.
    m_hideDelay.setSingleShot(true);
    m_hideDelay.setInterval(130);
    connect(&m_hideDelay, &QTimer::timeout, this, [this] {
        if (!m_previewVisible && m_overlayWindow)
            m_overlayWindow->hide();
    });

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
                qInfo().noquote() << QStringLiteral("Winsnap: snapping %1 to %2 (%3x%4+%5+%6)")
                                         .arg(address, zone)
                                         .arg(rect.width)
                                         .arg(rect.height)
                                         .arg(rect.x)
                                         .arg(rect.y);
                m_undo.reload();
                m_undo.recordBeforeSnap(address, beforeDrag);
                m_hypr.snapWindow(address, rect, wasFloating, fullscreenMode);
                m_contextDebounce.start();
            });

    connect(&m_controller, &DragSnapController::unsnapRequested, this,
            [this](const QString &address, const SnapRect &rect, bool wasFloating, int fullscreenMode) {
                qInfo().noquote() << QStringLiteral("Winsnap: unsnapping %1 to floating (%2x%3+%4+%5)")
                                         .arg(address)
                                         .arg(rect.width)
                                         .arg(rect.height)
                                         .arg(rect.x)
                                         .arg(rect.y);
                m_hypr.snapWindow(address, rect, wasFloating, fullscreenMode);
                m_contextDebounce.start();
            });

    connect(&m_hypr, &HyprClient::commandFinished, this, [](bool ok, const QString &error) {
        if (!ok)
            qWarning().noquote() << QStringLiteral("Winsnap: snap dispatch failed:") << error;
    });

    connect(&m_events, &QLocalSocket::readyRead, this, [this] { handleEventBytes(m_events.readAll()); });
    connect(&m_events, &QLocalSocket::connected, this, [this] {
        m_eventBuffer.clear();
        m_hooksInstalled = HyprSocket::installMouseHooks(m_cmdSocket);
        refreshLayoutContext();
    });
    connect(&m_events, &QLocalSocket::disconnected, this, [this] {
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

    m_overlayWindow->setFlag(Qt::FramelessWindowHint, true);
    m_overlayWindow->setFlag(Qt::WindowTransparentForInput, true);
    // An empty mask sets an empty Wayland input region so pointer clicks and
    // drags pass straight through the preview overlay.
    m_overlayWindow->setMask(QRegion(0, 0, 0, 0));
    configureLayerShell(m_overlayWindow, {});
}

void DragSnapDaemon::configureLayerShell(QQuickWindow *window, const QString &monitorName) {
    if (!window)
        return;

    if (auto *layer = LayerShellQt::Window::get(window)) {
        layer->setLayer(LayerShellQt::Window::LayerOverlay);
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
    m_hooksInstalled = HyprSocket::installMouseHooks(m_cmdSocket);
    refreshLayoutContext();
    connectEventSocket();
}

void DragSnapDaemon::stop() {
    m_reconnect.stop();
    m_contextDebounce.stop();
    m_dragTimer.stop();
    m_watchTimer.stop();
    m_hideDelay.stop();
    m_events.disconnect(this);
    m_events.abort();
    m_controller.cancel();
    if (m_hooksInstalled) {
        HyprSocket::removeMouseHooks(m_cmdSocket);
        m_hooksInstalled = false;
    }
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
    if (line == "custom>>winsnap_down" || line == "custom>>winsnap_super_down") {
        m_mouseDown = true;
        const DragSample sample = HyprSocket::queryDragSample(m_cmdSocket, m_lastSnapshot.hyprbarsEnabled);
        m_controller.onMouseDown(sample);
        if (sample.ok && sample.hasWindow && sample.window.fullscreen < 2) {
            if (!m_dragTimer.isActive())
                m_dragTimer.start();
        }
        return;
    }

    if (line == "custom>>winsnap_up" || line == "custom>>winsnap_super_up") {
        m_mouseDown = false;
        m_dragTimer.stop();
        const DragSample sample = HyprSocket::queryDragSample(m_cmdSocket, m_lastSnapshot.hyprbarsEnabled);
        m_controller.onMouseUp(sample);
        updateWatchTimer();
        return;
    }

    if (line.startsWith("configreloaded>>")) {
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
        if (w.mapped && !w.hidden && w.fullscreen < 2 && w.workspaceId == snap.activeWorkspaceId) {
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
    if (m_dragTimer.isActive()) {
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
    m_hideDelay.stop();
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

    if (!m_overlayWindow->isVisible()) {
        m_overlayWindow->setMask(QRegion(0, 0, 0, 0));
        m_overlayWindow->show();
    }
}

void DragSnapDaemon::hideOverlay() {
    if (!m_previewVisible)
        return;
    m_previewVisible = false;
    emit previewChanged();
    m_hideDelay.start();
}
