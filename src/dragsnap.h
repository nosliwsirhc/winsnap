#pragma once

#include <QObject>
#include <QPoint>
#include <QRect>
#include <QString>
#include <QVector>
#include <optional>

#include "hyprsocket.h"
#include "snaplayout.h"
#include "undostore.h"

// Stateful drag-to-edge Aero Snap controller. Never mutates window geometry
// while Hyprland's drag is active (preventing drag fighting and snap-back);
// shows a live preview overlay when the pointer enters an edge or corner
// hotzone and commits the snap only once mouse release is mathematically
// confirmed (via mouse-up event or inward pointer divergence past the initial
// grab offset while window.at remains stationary).
class DragSnapController : public QObject {
    Q_OBJECT

public:
    explicit DragSnapController(QObject *parent = nullptr);

    void setLayoutContext(const QVector<MonitorInfo> &monitors, const FrameMetrics &metrics);
    void setHotzoneSizes(int edgeMargin, int cornerSize);
    void setExactReleaseEvents(bool exact) { m_exactReleaseEvents = exact; }

    void onMouseDown(const DragSample &sample);
    void onSample(const DragSample &sample, int elapsedMs = 25);
    void onMouseUp(const DragSample &sample);
    // Exact compositor-driven move-drag signals from winsnap-hypr.so, covering
    // both floating and tiled windows (including Super + Left Drag on tiles).
    void onDragMove(const DragSample &sample, bool draggingTiled);
    void onDragEnd(const DragSample &sample);
    void cancel();

    bool isDragging() const { return m_dragging; }
    QString activeZone() const { return m_activeZone; }

signals:
    void previewUpdated(bool visible, const QString &monitorName, const QRect &monitorBounds, const QString &zoneId,
                        const SnapRect &rect);
    void snapRequested(const QString &address, const QString &zoneId, const SnapRect &rect,
                       const WindowGeometry &beforeDrag, bool wasFloating, int fullscreenMode);

private:
    MonitorInfo monitorForCursor(const QPoint &cursor, int fallbackMonitorId) const;
    bool isReleasedByOffset(const QPoint &winPos, const QPoint &cursor) const;
    void updatePreviewForSample(const DragSample &sample);
    void clearPreview();
    void commitDrop();
    void resetDrag();

    QVector<MonitorInfo> m_monitors;
    FrameMetrics m_metrics;
    int m_edgeMargin = 24;
    int m_cornerSize = 110;
    bool m_exactReleaseEvents = false;

    bool m_hasBaseline = false;
    WindowInfo m_baselineWindow;
    QPoint m_baselineCursor;

    bool m_dragging = false;
    bool m_dragMovedFar = false;
    bool m_draggedTiled = false;
    bool m_dragDrivenByCompositor = false;
    WindowInfo m_dragOriginWindow;
    // Constant pointer-to-window grab offset recorded at drag start.
    QPoint m_grabOffset;
    QPoint m_lastWindowPos;
    QPoint m_lastCursorPos;
    int m_idleStillMs = 0;
    int m_cooldownMs = 0;

    bool m_previewVisible = false;
    QString m_activeMonitorName;
    QRect m_activeMonitorBounds;
    QString m_activeZone;
    std::optional<SnapRect> m_activeRect;
};
