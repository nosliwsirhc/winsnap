#pragma once

#include <QRect>
#include <QString>
#include <QVector>
#include <optional>

struct MonitorInfo {
    int id = 0;
    QString name;
    int x = 0;
    int y = 0;
    int pixelWidth = 1920;
    int pixelHeight = 1080;
    double scale = 1.0;
    int transform = 0;
    int reservedLeft = 0;
    int reservedTop = 0;
    int reservedRight = 0;
    int reservedBottom = 0;
    int activeWorkspaceId = 1;
    bool focused = false;

    QRect logicalBounds() const;
    QRect usableArea() const;
};

struct WindowInfo {
    QString address;
    QString title;
    QString windowClass;
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    int monitorId = 0;
    int workspaceId = 1;
    QString workspaceName;
    bool floating = false;
    int fullscreen = 0;
    bool mapped = true;
    bool hidden = false;
    bool hasTitlebar = false;
    int focusHistoryId = 0;
};

struct FrameMetrics {
    int gap = 10;
    int borderSize = 2;
    int titlebarHeight = 30;
};

struct SnapZone {
    QString id;
    QString shortcut;
    QString group;
    double rx = 0.0;
    double ry = 0.0;
    double rw = 1.0;
    double rh = 1.0;
};

struct SnapRect {
    // Exact client-area geometry passed to Hyprland's move and resize dispatchers.
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    // Visual frame including borders and titlebar, used for previews and tests.
    QRect outerRect;
};

namespace SnapLayout {

QVector<SnapZone> zones();
QString canonicalZoneId(const QString &input);
std::optional<SnapZone> findZone(const QString &id);
std::optional<SnapRect> compute(const QString &zoneId, const QRect &usableArea, const FrameMetrics &metrics,
                                bool hasTitlebar);
QString zoneAtPoint(double nx, double ny);
// Returns the snap zone triggered when dragging a floating window to the
// monitor's edges or corners, or an empty string when inside the safe center.
QString dragEdgeZone(const QPoint &cursor, const QRect &usableArea, int edgeMargin = 24, int cornerSize = 110);

} // namespace SnapLayout
