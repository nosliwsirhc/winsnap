#include "backend.h"

#include <QEventLoopLocker>
#include <QProcess>
#include <QTimer>
#include <algorithm>
#include <memory>

namespace {

bool isSelfWindow(const WindowInfo &w) {
    return w.windowClass.compare(QStringLiteral("winsnap"), Qt::CaseInsensitive) == 0;
}

bool isSpecialWorkspace(const WindowInfo &w) {
    return w.workspaceId < 1 || w.workspaceName.startsWith(QStringLiteral("special:"));
}

} // namespace

Backend::Backend(HyprClient *client, const QString &undoFilePath, QObject *parent, const QString &settingsFilePath)
    : QObject(parent), m_client(client ? client : new HyprctlClient(this)), m_externalClient(client != nullptr),
      m_settings(settingsFilePath, this), m_undo(undoFilePath) {
    if (m_settings.hasCustomGap()) {
        m_gap = m_settings.gap();
        m_gapInitialized = true;
    }

    for (const SnapZone &z : SnapLayout::zones()) {
        m_zones.append(QVariantMap{
            {"id", z.id},
            {"shortcut", z.shortcut},
            {"group", z.group},
            {"rx", z.rx},
            {"ry", z.ry},
            {"rw", z.rw},
            {"rh", z.rh},
        });
    }

    connect(m_client, &HyprClient::snapshotReady, this, [this](const HyprSnapshot &snap) {
        if (!m_demoMode)
            applySnapshot(snap);
    });
    connect(m_client, &HyprClient::hyprlandEvent, this, [this] {
        if (!m_demoMode)
            m_client->refresh();
    });
    connect(&m_settings, &SettingsStore::changed, this, [this] {
        if (m_demoMode)
            return;
        const int nextGap = m_settings.hasCustomGap() ? m_settings.gap() : qBound(0, m_snapshot.gapsOut, 48);
        if (nextGap != m_gap) {
            m_gap = nextGap;
            m_gapInitialized = true;
            emit settingsChanged();
            updatePreviewRect();
        }
    });
    connect(m_client, &HyprClient::commandFinished, this, [this](bool ok, const QString &error) {
        if (!ok) {
            if (error == QStringLiteral("hyprctl_missing"))
                setError(QStringLiteral("hyprctl_missing"));
            else
                setError(QStringLiteral("command_failed"), error);
        } else {
            clearError();
            if (!m_demoMode)
                QTimer::singleShot(40, this, &Backend::refresh);
        }
    });

    updatePreviewRect();
}

void Backend::refresh() {
    if (m_demoMode)
        return;
    m_client->refresh();
    if (!m_externalClient)
        queryDragServiceStatus();
}

void Backend::applySnapshot(const HyprSnapshot &snapshot) {
    m_snapshot = snapshot;
    if (!m_snapshot.available) {
        m_filteredWindows.clear();
        m_visibleWindows.clear();
        m_selectedIndex = -1;
        setError(m_snapshot.error == QStringLiteral("hyprctl_missing") ? QStringLiteral("hyprctl_missing")
                                                                       : QStringLiteral("hyprland_unavailable"),
                 m_snapshot.error == QStringLiteral("hyprctl_missing") || m_snapshot.error == QStringLiteral("hyprctl_unavailable")
                     ? QString()
                     : m_snapshot.error);
        emit stateChanged();
        emit selectionChanged();
        updatePreviewRect();
        return;
    }

    clearError();
    if (!m_demoMode)
        m_undo.reload();
    if (!m_gapInitialized) {
        m_gap = qBound(0, m_snapshot.gapsOut, 48);
        m_gapInitialized = true;
    }
    const bool settingsDifferent = (m_magneticSnap != m_snapshot.magneticSnapEnabled)
                                   || (m_magneticGap != m_snapshot.magneticWindowGap);
    m_magneticSnap = m_snapshot.magneticSnapEnabled;
    m_magneticGap = qBound(0, m_snapshot.magneticWindowGap, 48);

    rebuildVisibleWindows();
    if (settingsDifferent)
        emit settingsChanged();
}

void Backend::loadDemoSnapshot() {
    m_demoMode = true;
    HyprSnapshot demo;
    demo.available = true;
    demo.activeWorkspaceId = 1;
    demo.gapsOut = 10;
    demo.borderSize = 2;
    demo.titlebarHeight = 30;
    demo.hyprbarsEnabled = true;
    demo.magneticSnapEnabled = true;
    demo.magneticWindowGap = 10;
    demo.magneticMonitorGap = 10;
    demo.magneticRespectGaps = true;

    MonitorInfo mon;
    mon.id = 0;
    mon.name = QStringLiteral("eDP-1");
    mon.pixelWidth = 3456;
    mon.pixelHeight = 2234;
    mon.scale = 2.0;
    mon.reservedTop = 32;
    mon.activeWorkspaceId = 1;
    mon.focused = true;
    demo.monitors.append(mon);

    WindowInfo w1;
    w1.address = QStringLiteral("0x1001");
    w1.title = QStringLiteral("Terminal — ~/Work");
    w1.windowClass = QStringLiteral("foot");
    w1.x = 12;
    w1.y = 74;
    w1.width = 845;
    w1.height = 1031;
    w1.monitorId = 0;
    w1.workspaceId = 1;
    w1.workspaceName = QStringLiteral("1");
    w1.floating = true;
    w1.hasTitlebar = true;
    w1.focusHistoryId = 1;

    WindowInfo w2;
    w2.address = QStringLiteral("0x1002");
    w2.title = QStringLiteral("Project Notes");
    w2.windowClass = QStringLiteral("plain");
    w2.x = 871;
    w2.y = 74;
    w2.width = 845;
    w2.height = 505;
    w2.monitorId = 0;
    w2.workspaceId = 1;
    w2.workspaceName = QStringLiteral("1");
    w2.floating = true;
    w2.hasTitlebar = true;
    w2.focusHistoryId = 2;

    WindowInfo w3;
    w3.address = QStringLiteral("0x1003");
    w3.title = QStringLiteral("Files — Documents");
    w3.windowClass = QStringLiteral("folio");
    w3.x = 871;
    w3.y = 621;
    w3.width = 845;
    w3.height = 484;
    w3.monitorId = 0;
    w3.workspaceId = 1;
    w3.workspaceName = QStringLiteral("1");
    w3.floating = true;
    w3.hasTitlebar = true;
    w3.focusHistoryId = 3;

    demo.windows = {w1, w2, w3};
    m_dragServiceRunning = true;
    applySnapshot(demo);
    emit settingsChanged();
}

void Backend::rebuildVisibleWindows() {
    m_filteredWindows.clear();
    for (const WindowInfo &w : m_snapshot.windows) {
        if (!w.mapped || w.hidden || isSelfWindow(w) || isSpecialWorkspace(w))
            continue;
        if (!m_allWorkspaces && w.workspaceId != m_snapshot.activeWorkspaceId)
            continue;
        m_filteredWindows.append(w);
    }

    // Most recently focused window first so opening Winsnap and hitting a zone
    // shortcut immediately acts on the window the user just left.
    std::sort(m_filteredWindows.begin(), m_filteredWindows.end(), [](const WindowInfo &a, const WindowInfo &b) {
        if (a.focusHistoryId != b.focusHistoryId)
            return a.focusHistoryId < b.focusHistoryId;
        return a.address < b.address;
    });

    m_visibleWindows.clear();
    for (const WindowInfo &w : m_filteredWindows) {
        const MonitorInfo mon = monitorForWindow(&w);
        const QRect usable = mon.usableArea();
        const int tb = w.hasTitlebar ? m_snapshot.titlebarHeight : 0;
        const int border = m_snapshot.borderSize;
        const double outerX = w.x - border;
        const double outerY = w.y - border - tb;
        const double outerW = w.width + 2 * border;
        const double outerH = w.height + 2 * border + tb;
        const double relX = qBound(0.0, (outerX - usable.x()) / qMax(1, usable.width()), 1.0);
        const double relY = qBound(0.0, (outerY - usable.y()) / qMax(1, usable.height()), 1.0);
        const double relW = qBound(0.05, outerW / qMax(1, usable.width()), 1.0 - relX);
        const double relH = qBound(0.05, outerH / qMax(1, usable.height()), 1.0 - relY);

        m_visibleWindows.append(QVariantMap{
            {"address", w.address},
            {"title", w.title.isEmpty() ? w.windowClass : w.title},
            {"windowClass", w.windowClass},
            {"x", w.x},
            {"y", w.y},
            {"width", w.width},
            {"height", w.height},
            {"workspaceId", w.workspaceId},
            {"workspaceName", w.workspaceName},
            {"floating", w.floating},
            {"fullscreen", w.fullscreen},
            {"hasTitlebar", w.hasTitlebar},
            {"monitorId", w.monitorId},
            {"monitorName", mon.name},
            {"relX", relX},
            {"relY", relY},
            {"relW", relW},
            {"relH", relH},
        });
    }

    int nextIndex = -1;
    if (!m_selectedAddress.isEmpty()) {
        for (int i = 0; i < m_filteredWindows.size(); ++i) {
            if (m_filteredWindows[i].address == m_selectedAddress) {
                nextIndex = i;
                break;
            }
        }
    }
    if (nextIndex < 0 && !m_filteredWindows.isEmpty())
        nextIndex = 0;

    m_selectedIndex = nextIndex;
    m_selectedAddress = nextIndex >= 0 ? m_filteredWindows[nextIndex].address : QString();

    emit stateChanged();
    emit selectionChanged();
    updatePreviewRect();
}

void Backend::setSelectedIndex(int index) {
    if (m_filteredWindows.isEmpty()) {
        if (m_selectedIndex != -1) {
            m_selectedIndex = -1;
            m_selectedAddress.clear();
            emit selectionChanged();
            updatePreviewRect();
        }
        return;
    }
    const int clamped = qBound(0, index, m_filteredWindows.size() - 1);
    if (clamped == m_selectedIndex)
        return;
    m_selectedIndex = clamped;
    m_selectedAddress = m_filteredWindows[clamped].address;
    emit selectionChanged();
    updatePreviewRect();
}

QVariantMap Backend::selectedWindow() const {
    if (m_selectedIndex < 0 || m_selectedIndex >= m_visibleWindows.size())
        return {};
    return m_visibleWindows[m_selectedIndex].toMap();
}

const WindowInfo *Backend::currentWindowInfo() const {
    if (m_selectedIndex < 0 || m_selectedIndex >= m_filteredWindows.size())
        return nullptr;
    return &m_filteredWindows[m_selectedIndex];
}

MonitorInfo Backend::monitorForWindow(const WindowInfo *win) const {
    if (win) {
        for (const MonitorInfo &m : m_snapshot.monitors) {
            if (m.id == win->monitorId)
                return m;
        }
    }
    for (const MonitorInfo &m : m_snapshot.monitors) {
        if (m.focused)
            return m;
    }
    if (!m_snapshot.monitors.isEmpty())
        return m_snapshot.monitors.first();

    MonitorInfo fallback;
    fallback.name = QStringLiteral("Display");
    return fallback;
}

void Backend::setPreviewZone(const QString &zoneId) {
    const QString canonical = SnapLayout::canonicalZoneId(zoneId);
    if (!SnapLayout::findZone(canonical).has_value() || canonical == m_previewZone)
        return;
    m_previewZone = canonical;
    updatePreviewRect();
}

void Backend::updatePreviewRect() {
    const WindowInfo *win = currentWindowInfo();
    const MonitorInfo mon = monitorForWindow(win);
    const QRect usable = mon.usableArea();
    const FrameMetrics metrics{m_gap, m_snapshot.borderSize, m_snapshot.titlebarHeight};
    const bool hasBar = win ? win->hasTitlebar : m_snapshot.hyprbarsEnabled;
    const auto rect = SnapLayout::compute(m_previewZone, usable, metrics, hasBar);
    if (!rect) {
        m_previewRect.clear();
        emit previewChanged();
        return;
    }

    const QRect outer = rect->outerRect;
    m_previewRect = QVariantMap{
        {"zoneId", m_previewZone},
        {"rx", qBound(0.0, double(outer.x() - usable.x()) / qMax(1, usable.width()), 1.0)},
        {"ry", qBound(0.0, double(outer.y() - usable.y()) / qMax(1, usable.height()), 1.0)},
        {"rw", qBound(0.05, double(outer.width()) / qMax(1, usable.width()), 1.0)},
        {"rh", qBound(0.05, double(outer.height()) / qMax(1, usable.height()), 1.0)},
        {"x", rect->x},
        {"y", rect->y},
        {"width", rect->width},
        {"height", rect->height},
    };
    emit previewChanged();
}

void Backend::setGap(int gap) {
    const int clamped = qBound(0, gap, 48);
    if (clamped == m_gap && m_gapInitialized)
        return;
    m_gap = clamped;
    m_gapInitialized = true;
    if (!m_demoMode)
        m_settings.setGap(m_gap);
    emit settingsChanged();
    updatePreviewRect();
}

void Backend::setAllWorkspaces(bool all) {
    if (all == m_allWorkspaces)
        return;
    m_allWorkspaces = all;
    rebuildVisibleWindows();
}

QString Backend::monitorName() const {
    return monitorForWindow(currentWindowInfo()).name;
}

int Backend::monitorWidth() const {
    return monitorForWindow(currentWindowInfo()).usableArea().width();
}

int Backend::monitorHeight() const {
    return monitorForWindow(currentWindowInfo()).usableArea().height();
}

bool Backend::canUndo() const {
    const WindowInfo *win = currentWindowInfo();
    return win && m_undo.canUndo(win->address);
}

bool Backend::canRedo() const {
    const WindowInfo *win = currentWindowInfo();
    return win && m_undo.canRedo(win->address);
}

void Backend::snap(const QString &zoneId) {
    const QString canonical = SnapLayout::canonicalZoneId(zoneId);
    if (!SnapLayout::findZone(canonical).has_value())
        return;

    m_previewZone = canonical;
    updatePreviewRect();

    const WindowInfo *win = currentWindowInfo();
    if (!win) {
        setStatus(QStringLiteral("no_window"));
        return;
    }

    const MonitorInfo mon = monitorForWindow(win);
    const FrameMetrics metrics{m_gap, m_snapshot.borderSize, m_snapshot.titlebarHeight};
    const auto rect = SnapLayout::compute(canonical, mon.usableArea(), metrics, win->hasTitlebar);
    if (!rect)
        return;

    if (!m_demoMode)
        m_undo.reload();
    m_undo.recordBeforeSnap(win->address, WindowGeometry{win->x, win->y, win->width, win->height, win->floating});

    if (m_demoMode) {
        for (WindowInfo &w : m_snapshot.windows) {
            if (w.address == win->address) {
                w.x = rect->x;
                w.y = rect->y;
                w.width = rect->width;
                w.height = rect->height;
                w.floating = true;
                w.fullscreen = 0;
                break;
            }
        }
        rebuildVisibleWindows();
        setStatus(QStringLiteral("snapped"), canonical);
        return;
    }

    m_client->snapWindow(win->address, *rect, win->floating, win->fullscreen);
    emit selectionChanged();
    setStatus(QStringLiteral("snapped"), canonical);
}

void Backend::snapPreviewZone() {
    snap(m_previewZone);
}

void Backend::snapAtPreviewPoint(double nx, double ny) {
    snap(SnapLayout::zoneAtPoint(nx, ny));
}

void Backend::hoverPreviewPoint(double nx, double ny) {
    setPreviewZone(SnapLayout::zoneAtPoint(nx, ny));
}

void Backend::undo() {
    const WindowInfo *win = currentWindowInfo();
    if (!win)
        return;
    if (!m_demoMode)
        m_undo.reload();
    const WindowGeometry current{win->x, win->y, win->width, win->height, win->floating};
    const auto prev = m_undo.popUndo(win->address, current);
    if (!prev)
        return;

    SnapRect rect;
    rect.x = prev->x;
    rect.y = prev->y;
    rect.width = prev->width;
    rect.height = prev->height;

    if (m_demoMode) {
        for (WindowInfo &w : m_snapshot.windows) {
            if (w.address == win->address) {
                w.x = rect.x;
                w.y = rect.y;
                w.width = rect.width;
                w.height = rect.height;
                break;
            }
        }
        rebuildVisibleWindows();
        setStatus(QStringLiteral("restored"));
        return;
    }

    m_client->snapWindow(win->address, rect, win->floating, win->fullscreen);
    emit selectionChanged();
    setStatus(QStringLiteral("restored"));
}

void Backend::redo() {
    const WindowInfo *win = currentWindowInfo();
    if (!win)
        return;
    if (!m_demoMode)
        m_undo.reload();
    const WindowGeometry current{win->x, win->y, win->width, win->height, win->floating};
    const auto next = m_undo.popRedo(win->address, current);
    if (!next)
        return;

    SnapRect rect;
    rect.x = next->x;
    rect.y = next->y;
    rect.width = next->width;
    rect.height = next->height;

    if (m_demoMode) {
        for (WindowInfo &w : m_snapshot.windows) {
            if (w.address == win->address) {
                w.x = rect.x;
                w.y = rect.y;
                w.width = rect.width;
                w.height = rect.height;
                break;
            }
        }
        rebuildVisibleWindows();
        setStatus(QStringLiteral("redone"));
        return;
    }

    m_client->snapWindow(win->address, rect, win->floating, win->fullscreen);
    emit selectionChanged();
    setStatus(QStringLiteral("redone"));
}

void Backend::selectNextWindow() {
    if (m_filteredWindows.isEmpty())
        return;
    setSelectedIndex((m_selectedIndex + 1) % m_filteredWindows.size());
}

void Backend::selectPreviousWindow() {
    if (m_filteredWindows.isEmpty())
        return;
    setSelectedIndex((m_selectedIndex - 1 + m_filteredWindows.size()) % m_filteredWindows.size());
}

void Backend::adjustGap(int delta) {
    setGap(m_gap + delta);
}

void Backend::toggleMagneticSnap() {
    setMagneticSnapEnabled(!m_magneticSnap);
}

void Backend::setMagneticSnapEnabled(bool enabled) {
    if (m_magneticSnap == enabled && m_snapshot.available)
        return;
    m_magneticSnap = enabled;
    emit settingsChanged();
    setStatus(enabled ? QStringLiteral("magnetic_on") : QStringLiteral("magnetic_off"));
    if (!m_demoMode)
        m_client->setMagneticSnap(enabled, m_magneticGap);
}

void Backend::adjustMagneticGap(int delta) {
    const int next = qBound(2, m_magneticGap + delta, 48);
    if (next == m_magneticGap)
        return;
    m_magneticGap = next;
    emit settingsChanged();
    if (!m_demoMode)
        m_client->setMagneticSnap(m_magneticSnap, m_magneticGap);
}

void Backend::toggleDragService() {
    setDragServiceEnabled(!m_dragServiceRunning);
}

void Backend::setDragServiceEnabled(bool enabled) {
    if (m_demoMode || m_externalClient) {
        if (m_dragServiceRunning == enabled)
            return;
        m_dragServiceRunning = enabled;
        emit settingsChanged();
        setStatus(enabled ? QStringLiteral("service_on") : QStringLiteral("service_off"));
        return;
    }

    auto *proc = new QProcess(this);
    auto locker = std::make_shared<QEventLoopLocker>();
    connect(proc, &QProcess::finished, this, [this, proc, locker, enabled](int exitCode, QProcess::ExitStatus status) {
        const QString err = QString::fromUtf8(proc->readAllStandardError()).trimmed();
        proc->deleteLater();
        if (status == QProcess::NormalExit && exitCode == 0) {
            clearError();
            m_dragServiceRunning = enabled;
            emit settingsChanged();
            setStatus(enabled ? QStringLiteral("service_on") : QStringLiteral("service_off"));
        } else {
            setError(QStringLiteral("service_failed"), err);
            queryDragServiceStatus();
        }
    });
    connect(proc, &QProcess::errorOccurred, this, [this, proc, locker](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            proc->deleteLater();
            setError(QStringLiteral("service_failed"), QStringLiteral("systemctl"));
        }
    });

    proc->start(QStringLiteral("systemctl"),
                {QStringLiteral("--user"), enabled ? QStringLiteral("enable") : QStringLiteral("disable"),
                 QStringLiteral("--now"), QStringLiteral("winsnap.service")});
}

void Backend::queryDragServiceStatus() {
    if (m_serviceCheckRunning)
        return;
    m_serviceCheckRunning = true;
    auto *proc = new QProcess(this);
    connect(proc, &QProcess::finished, this, [this, proc](int exitCode, QProcess::ExitStatus status) {
        m_serviceCheckRunning = false;
        proc->deleteLater();
        const bool active = status == QProcess::NormalExit && exitCode == 0;
        if (active != m_dragServiceRunning) {
            m_dragServiceRunning = active;
            emit settingsChanged();
        }
    });
    connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            m_serviceCheckRunning = false;
            proc->deleteLater();
        }
    });
    proc->start(QStringLiteral("systemctl"), {QStringLiteral("--user"), QStringLiteral("is-active"),
                                              QStringLiteral("--quiet"), QStringLiteral("winsnap.service")});
}

void Backend::toggleAllWorkspaces() {
    setAllWorkspaces(!m_allWorkspaces);
}

void Backend::focusSelectedWindow() {
    const WindowInfo *win = currentWindowInfo();
    if (win && !m_demoMode)
        m_client->focusWindow(win->address);
}

void Backend::setStatus(const QString &key, const QString &zone) {
    m_statusKey = key;
    m_statusZone = zone;
    emit statusChanged();
}

void Backend::setError(const QString &key, const QString &detail) {
    m_errorKey = key;
    m_errorDetail = detail;
    emit statusChanged();
}

void Backend::clearError() {
    if (m_errorKey.isEmpty() && m_errorDetail.isEmpty())
        return;
    m_errorKey.clear();
    m_errorDetail.clear();
    emit statusChanged();
}
