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

// Stateful drag-to-edge Aero Snap controller. Receives active-window/cursor
// samples and optional mouse press/release events, emits live preview updates
// while a floating window is dragged into an edge/corner hotzone, and requests
// a snap as soon as the drag is released.
class DragSnapController : public QObject {
    Q_OBJECT

public:
    explicit DragSnapController(QObject *parent = nullptr);

    void setLayoutContext(const QVector<MonitorInfo> &monitors, const FrameMetrics &metrics);
    void setHotzoneSizes(int edgeMargin, int cornerSize);
    void setDwellCommitMs(int ms) { m_dwellCommitMs = qBound(150, ms, 2000); }

    void onMouseDown(const DragSample &sample);
    void onSample(const DragSample &sample, int elapsedMs = 25);
    void onMouseUp(const DragSample &sample);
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
    void updatePreviewForSample(const DragSample &sample);
    void clearPreview();
    void commitDrop();
    void resetDrag();

    QVector<MonitorInfo> m_monitors;
    FrameMetrics m_metrics;
    int m_edgeMargin = 24;
    int m_cornerSize = 110;
    int m_dwellCommitMs = 320;

    bool m_hasBaseline = false;
    WindowInfo m_baselineWindow;
    QPoint m_baselineCursor;

    bool m_dragging = false;
    WindowInfo m_dragOriginWindow;
    QPoint m_lastWindowPos;
    QPoint m_lastCursorPos;
    int m_decoupledTicks = 0;
    int m_stillMs = 0;
    int m_cooldownMs = 0;

    bool m_previewVisible = false;
    QString m_activeMonitorName;
    QRect m_activeMonitorBounds;
    QString m_activeZone;
    std::optional<SnapRect> m_activeRect;
};
