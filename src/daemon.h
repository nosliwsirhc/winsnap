#pragma once

#include <QByteArray>
#include <QLocalSocket>
#include <QObject>
#include <QQuickWindow>
#include <QRect>
#include <QString>
#include <QTimer>

#include "dragsnap.h"
#include "hyprclient.h"
#include "settingsstore.h"
#include "undostore.h"

// Background drag-to-edge Aero Snap service. Watches Hyprland's event socket
// for mouse drags on floating windows, displays a click-through Wayland
// layer-shell preview overlay over the target snap zone, and snaps the window
// cleanly on mouse release.
class DragSnapDaemon : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool previewVisible READ previewVisible NOTIFY previewChanged)
    Q_PROPERTY(int previewX READ previewX NOTIFY previewChanged)
    Q_PROPERTY(int previewY READ previewY NOTIFY previewChanged)
    Q_PROPERTY(int previewWidth READ previewWidth NOTIFY previewChanged)
    Q_PROPERTY(int previewHeight READ previewHeight NOTIFY previewChanged)
    Q_PROPERTY(int targetWidth READ targetWidth NOTIFY previewChanged)
    Q_PROPERTY(int targetHeight READ targetHeight NOTIFY previewChanged)
    Q_PROPERTY(QString previewZone READ previewZone NOTIFY previewChanged)

public:
    explicit DragSnapDaemon(QObject *parent = nullptr);
    ~DragSnapDaemon() override;

    void attachOverlayWindow(QQuickWindow *window);
    void start();
    void stop();

    bool previewVisible() const { return m_previewVisible; }
    int previewX() const { return m_previewRect.x(); }
    int previewY() const { return m_previewRect.y(); }
    int previewWidth() const { return m_previewRect.width(); }
    int previewHeight() const { return m_previewRect.height(); }
    int targetWidth() const { return m_targetWidth; }
    int targetHeight() const { return m_targetHeight; }
    QString previewZone() const { return m_previewZone; }

signals:
    void previewChanged();

private:
    void connectEventSocket();
    void handleEventBytes(const QByteArray &chunk);
    void handleEventLine(const QByteArray &line);
    void refreshLayoutContext();
    void applySnapshot(const HyprSnapshot &snap);
    void syncControllerSettings();
    void loadHelperPlugin();
    void unloadHelperPlugin();
    void pollDragSample();
    void updateWatchTimer();
    void showOverlay(const QString &monitorName, const QRect &monitorBounds, const QString &zoneId,
                     const SnapRect &rect);
    void hideOverlay();
    void configureLayerShell(QQuickWindow *window, const QString &monitorName);

    QString m_cmdSocket;
    QString m_eventSocket;
    HyprctlClient m_hypr;
    SettingsStore m_settings;
    UndoStore m_undo;
    DragSnapController m_controller;
    HyprSnapshot m_lastSnapshot;

    QLocalSocket m_events;
    QByteArray m_eventBuffer;
    QTimer m_reconnect;
    QTimer m_contextDebounce;
    QTimer m_dragTimer;
    QTimer m_watchTimer;

    QQuickWindow *m_overlayWindow = nullptr;
    QString m_overlayMonitor;
    QString m_pluginPath;
    bool m_pluginLoaded = false;
    bool m_hooksInstalled = false;
    bool m_mouseDown = false;
    bool m_hasFloatingOnWorkspace = false;

    bool m_previewVisible = false;
    QRect m_previewRect;
    int m_targetWidth = 0;
    int m_targetHeight = 0;
    QString m_previewZone;
};
