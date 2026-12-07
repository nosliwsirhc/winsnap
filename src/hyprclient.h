#pragma once

#include <QByteArray>
#include <QEventLoopLocker>
#include <QLocalSocket>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QTimer>
#include <QVector>
#include <memory>

#include "snaplayout.h"

struct HyprSnapshot {
    QVector<MonitorInfo> monitors;
    QVector<WindowInfo> windows;
    int activeWorkspaceId = 1;
    QString activeWindowAddress;
    int gapsOut = 10;
    int borderSize = 2;
    int titlebarHeight = 30;
    bool hyprbarsEnabled = false;
    bool magneticSnapEnabled = false;
    int magneticWindowGap = 10;
    int magneticMonitorGap = 10;
    bool magneticRespectGaps = false;
    bool available = false;
    QString error;
};

// Abstraction over Hyprland IPC so Backend and CLI can be tested with a fake
// compositor and never depend on a live session.
class HyprClient : public QObject {
    Q_OBJECT

public:
    explicit HyprClient(QObject *parent = nullptr) : QObject(parent) {}
    ~HyprClient() override = default;

    virtual void refresh() = 0;
    virtual void snapWindow(const QString &address, const SnapRect &rect, bool wasFloating, int fullscreenMode) = 0;
    virtual void setMagneticSnap(bool enabled, int gap) = 0;
    virtual void focusWindow(const QString &address) = 0;

    // Blocking variants used only by headless CLI subcommands before any GUI
    // exists; never call from the GUI thread.
    virtual HyprSnapshot fetchSnapshotSync() = 0;
    virtual bool snapWindowSync(const QString &address, const SnapRect &rect, bool wasFloating, int fullscreenMode,
                                QString *error) = 0;
    virtual bool setMagneticSnapSync(bool enabled, int gap, QString *error) = 0;

signals:
    void snapshotReady(const HyprSnapshot &snapshot);
    void commandFinished(bool ok, const QString &error);
    void hyprlandEvent();
};

class HyprctlClient : public HyprClient {
    Q_OBJECT

public:
    explicit HyprctlClient(QObject *parent = nullptr, const QString &hyprctlPath = {},
                           const QString &eventSocketPath = {});
    ~HyprctlClient() override;

    void refresh() override;
    void snapWindow(const QString &address, const SnapRect &rect, bool wasFloating, int fullscreenMode) override;
    void setMagneticSnap(bool enabled, int gap) override;
    void focusWindow(const QString &address) override;

    HyprSnapshot fetchSnapshotSync() override;
    bool snapWindowSync(const QString &address, const SnapRect &rect, bool wasFloating, int fullscreenMode,
                        QString *error) override;
    bool setMagneticSnapSync(bool enabled, int gap, QString *error) override;

    static HyprSnapshot parseBatchOutput(const QByteArray &output);
    static int parseCssFirstInt(const QString &css, int fallback);
    static bool isValidAddress(const QString &address);

private:
    QString buildSnapBatchLua(const QString &address, const SnapRect &rect, bool wasFloating, int fullscreenMode) const;
    QString buildSnapBatchLegacy(const QString &address, const SnapRect &rect, bool wasFloating,
                                 int fullscreenMode) const;
    void runAsyncCommand(const QStringList &args, const QStringList &fallbackArgs = {});
    void connectEventSocket();
    void handleEventBytes(const QByteArray &chunk);

    QString m_hyprctl;
    QString m_eventSocketPath;
    bool m_refreshRunning = false;
    bool m_refreshPending = false;
    QProcess m_refreshProcess;
    QTimer m_refreshTimeout;
    QLocalSocket m_events;
    QTimer m_reconnect;
    QTimer m_eventDebounce;
    QByteArray m_eventBuffer;
};
