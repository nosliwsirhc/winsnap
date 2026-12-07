#include "dragsnap.h"

#include <QtGlobal>

namespace {
constexpr int kIdleStillResetMs = 500;
constexpr int kPostSnapCooldownMs = 550;
constexpr int kSameZonePullAwayPx = 40;
constexpr int kReleaseDivergencePx = 5;

bool nearRect(const WindowInfo &w, const QRect &r, int tolerance) {
    return qAbs(w.x - r.x()) <= tolerance && qAbs(w.y - r.y()) <= tolerance && qAbs(w.width - r.width()) <= tolerance
           && qAbs(w.height - r.height()) <= tolerance;
}
} // namespace

DragSnapController::DragSnapController(QObject *parent) : QObject(parent) {}

void DragSnapController::setLayoutContext(const QVector<MonitorInfo> &monitors, const FrameMetrics &metrics) {
    m_monitors = monitors;
    m_metrics = metrics;
}

void DragSnapController::setHotzoneSizes(int edgeMargin, int cornerSize) {
    m_edgeMargin = qBound(8, edgeMargin, 64);
    m_cornerSize = qBound(48, cornerSize, 240);
}

void DragSnapController::onMouseDown(const DragSample &sample) {
    // A new left-mouse press proves any previous drag already ended.
    if (m_dragging)
        commitDrop();
    else
        resetDrag();
    m_cooldownMs = 0;
    if (!sample.ok || !sample.hasWindow)
        return;
    if (!sample.window.floating || sample.window.fullscreen != 0)
        return;
    m_hasBaseline = true;
    m_baselineWindow = sample.window;
    m_baselineCursor = sample.cursorPos;
    m_lastWindowPos = QPoint(sample.window.x, sample.window.y);
    m_lastCursorPos = sample.cursorPos;
}

bool DragSnapController::isReleasedByOffset(const QPoint &winPos, const QPoint &cursor) const {
    // While Hyprland is dragging the window, `cursor - m_grabOffset` tracks
    // `winPos` 1:1 unless hyprbars' keepTitlebarReachable() clamps the window
    // outward against a screen edge. Clamping at an edge can ONLY keep `winPos`
    // inward of `expectedWinPos`; moving the cursor inward past `winPos` while
    // `winPos` stays frozen is mathematically impossible while the button is held.
    const QPoint expectedWinPos = cursor - m_grabOffset;
    const int errX = expectedWinPos.x() - winPos.x();
    const int errY = expectedWinPos.y() - winPos.y();

    const bool clampedLeft = (m_activeZone == "left" || m_activeZone == "top-left" || m_activeZone == "bottom-left");
    const bool clampedRight =
        (m_activeZone == "right" || m_activeZone == "top-right" || m_activeZone == "bottom-right");
    const bool clampedTop =
        (m_activeZone == "maximize" || m_activeZone == "top" || m_activeZone == "top-left" || m_activeZone == "top-right");
    const bool clampedBottom =
        (m_activeZone == "bottom" || m_activeZone == "bottom-left" || m_activeZone == "bottom-right");

    const bool divergedX = clampedLeft ? (errX >= kReleaseDivergencePx)
                                       : (clampedRight ? (errX <= -kReleaseDivergencePx)
                                                       : (qAbs(errX) >= kReleaseDivergencePx));
    const bool divergedY = clampedTop ? (errY >= kReleaseDivergencePx)
                                      : (clampedBottom ? (errY <= -kReleaseDivergencePx)
                                                       : (qAbs(errY) >= kReleaseDivergencePx));
    return divergedX || divergedY;
}

void DragSnapController::onSample(const DragSample &sample, int elapsedMs) {
    // Compositor-driven drags (CDragStateController) are owned exclusively by
    // onDragMove / onDragEnd so 25 ms polling cannot race with or cancel them
    // (for example while a dragged tiled window still reports floating=false).
    if (m_dragging && m_dragDrivenByCompositor)
        return;

    const int dt = qMax(1, elapsedMs);

    if (m_cooldownMs > 0) {
        m_cooldownMs = qMax(0, m_cooldownMs - dt);
        if (sample.ok && sample.hasWindow) {
            m_hasBaseline = true;
            m_baselineWindow = sample.window;
            m_baselineCursor = sample.cursorPos;
            m_lastWindowPos = QPoint(sample.window.x, sample.window.y);
            m_lastCursorPos = sample.cursorPos;
        }
        return;
    }

    if (!sample.ok || !sample.hasWindow) {
        if (m_dragging)
            cancel();
        m_hasBaseline = false;
        return;
    }

    const WindowInfo &win = sample.window;
    if (!win.floating || win.fullscreen != 0) {
        if (m_dragging)
            cancel();
        m_hasBaseline = false;
        return;
    }

    const QPoint winPos(win.x, win.y);

    if (!m_dragging) {
        if (!m_hasBaseline || m_baselineWindow.address != win.address) {
            m_hasBaseline = true;
            m_baselineWindow = win;
            m_baselineCursor = sample.cursorPos;
            m_lastWindowPos = winPos;
            m_lastCursorPos = sample.cursorPos;
            return;
        }

        // Ignore window resizes: dragging changes position while keeping size constant.
        if (win.width != m_baselineWindow.width || win.height != m_baselineWindow.height) {
            m_baselineWindow = win;
            m_baselineCursor = sample.cursorPos;
            m_lastWindowPos = winPos;
            m_lastCursorPos = sample.cursorPos;
            return;
        }

        const int movedX = qAbs(win.x - m_baselineWindow.x);
        const int movedY = qAbs(win.y - m_baselineWindow.y);
        const int cursorDx = qAbs(sample.cursorPos.x() - m_baselineCursor.x());
        const int cursorDy = qAbs(sample.cursorPos.y() - m_baselineCursor.y());
        if ((movedX >= 4 || movedY >= 4) && (cursorDx >= 2 || cursorDy >= 2)) {
            m_dragging = true;
            m_dragMovedFar = (movedX + movedY) >= kSameZonePullAwayPx;
            m_dragOriginWindow = m_baselineWindow;
            m_grabOffset = sample.cursorPos - winPos;
            m_idleStillMs = 0;
            m_lastWindowPos = winPos;
            m_lastCursorPos = sample.cursorPos;
            updatePreviewForSample(sample);
        } else {
            m_lastWindowPos = winPos;
            m_lastCursorPos = sample.cursorPos;
        }
        return;
    }

    // Active drag: cancel if focus switched or the user resized the window.
    if (win.address != m_dragOriginWindow.address || win.width != m_dragOriginWindow.width
        || win.height != m_dragOriginWindow.height) {
        cancel();
        return;
    }

    const int distFromOrigin = qAbs(win.x - m_dragOriginWindow.x) + qAbs(win.y - m_dragOriginWindow.y);
    if (distFromOrigin >= kSameZonePullAwayPx)
        m_dragMovedFar = true;

    const int winDelta = qAbs(winPos.x() - m_lastWindowPos.x()) + qAbs(winPos.y() - m_lastWindowPos.y());
    const int curDelta = qAbs(sample.cursorPos.x() - m_lastCursorPos.x())
                         + qAbs(sample.cursorPos.y() - m_lastCursorPos.y());

    // Keep the grab offset calibrated while moving freely in open space.
    if (winDelta > 0 && m_activeZone.isEmpty())
        m_grabOffset = sample.cursorPos - winPos;

    // When the Hyprland event plugin is loaded, winsnap_btn_up delivers exact
    // hardware button release in <1 ms, so heuristic offset divergence is off.
    if (!m_exactReleaseEvents && winDelta == 0 && isReleasedByOffset(winPos, sample.cursorPos)) {
        commitDrop();
        return;
    }

    // Outside any snap zone, stop tracking once the drag settles in open space.
    if (m_activeZone.isEmpty() && winDelta == 0 && curDelta <= 1) {
        m_idleStillMs += dt;
        if (m_idleStillMs >= kIdleStillResetMs) {
            resetDrag();
            m_hasBaseline = true;
            m_baselineWindow = win;
            m_baselineCursor = sample.cursorPos;
            m_lastWindowPos = winPos;
            m_lastCursorPos = sample.cursorPos;
            return;
        }
    } else {
        m_idleStillMs = 0;
    }

    m_lastWindowPos = winPos;
    m_lastCursorPos = sample.cursorPos;
    updatePreviewForSample(sample);
}

void DragSnapController::onDragMove(const DragSample &sample, bool draggingTiled) {
    if (!sample.ok || !sample.hasWindow || sample.window.fullscreen != 0)
        return;

    const WindowInfo &win = sample.window;
    const QPoint winPos(win.x, win.y);

    if (!m_dragging || m_dragOriginWindow.address != win.address) {
        m_cooldownMs = 0;
        m_dragging = true;
        m_dragMovedFar = true;
        m_dragDrivenByCompositor = true;
        m_draggedTiled = draggingTiled || !win.floating;
        m_dragOriginWindow = win;
        if (m_draggedTiled)
            m_dragOriginWindow.floating = false;
        m_grabOffset = sample.cursorPos - winPos;
        m_idleStillMs = 0;
    } else {
        m_dragDrivenByCompositor = true;
        if (draggingTiled || !win.floating) {
            m_draggedTiled = true;
            m_dragOriginWindow.floating = false;
        }
    }

    m_lastWindowPos = winPos;
    m_lastCursorPos = sample.cursorPos;
    updatePreviewForSample(sample);
}

void DragSnapController::onDragEnd(const DragSample &sample) {
    if (m_dragging) {
        if (sample.ok && sample.hasWindow && sample.window.address == m_dragOriginWindow.address)
            updatePreviewForSample(sample);
        commitDrop();
    } else {
        resetDrag();
    }
}

void DragSnapController::onMouseUp(const DragSample &sample) {
    // When Hyprland's CDragStateController owns the drag, wait for onDragEnd
    // (m_events.ended) so Hyprland finishes dragEnd() before we float and snap.
    if (m_dragging && m_dragDrivenByCompositor)
        return;
    if (m_dragging) {
        if (sample.ok && sample.hasWindow && sample.window.address == m_dragOriginWindow.address)
            updatePreviewForSample(sample);
        commitDrop();
    } else {
        resetDrag();
    }
}

void DragSnapController::cancel() {
    resetDrag();
}

MonitorInfo DragSnapController::monitorForCursor(const QPoint &cursor, int fallbackMonitorId) const {
    for (const MonitorInfo &m : m_monitors) {
        if (m.logicalBounds().contains(cursor))
            return m;
    }
    for (const MonitorInfo &m : m_monitors) {
        if (m.id == fallbackMonitorId)
            return m;
    }
    for (const MonitorInfo &m : m_monitors) {
        if (m.focused)
            return m;
    }
    if (!m_monitors.isEmpty())
        return m_monitors.first();
    return MonitorInfo{};
}

void DragSnapController::updatePreviewForSample(const DragSample &sample) {
    const MonitorInfo mon = monitorForCursor(sample.cursorPos, sample.window.monitorId);
    const QRect usable = mon.usableArea();
    const QString zone = SnapLayout::dragEdgeZone(sample.cursorPos, usable, m_edgeMargin, m_cornerSize);

    if (zone.isEmpty()) {
        clearPreview();
        return;
    }

    const auto rect = SnapLayout::compute(zone, usable, m_metrics, sample.window.hasTitlebar);
    if (!rect) {
        clearPreview();
        return;
    }

    // Avoid re-snapping a window to the exact zone it is already sitting in
    // before the user has pulled it away.
    const QRect targetClient(rect->x, rect->y, rect->width, rect->height);
    if (!m_dragMovedFar && nearRect(m_dragOriginWindow, targetClient, 16)) {
        clearPreview();
        return;
    }

    const QRect bounds = mon.logicalBounds();
    const bool unchanged = m_previewVisible && m_activeZone == zone && m_activeMonitorName == mon.name
                           && m_activeMonitorBounds == bounds && m_activeRect.has_value()
                           && m_activeRect->outerRect == rect->outerRect;
    m_previewVisible = true;
    m_activeMonitorName = mon.name;
    m_activeMonitorBounds = bounds;
    m_activeZone = zone;
    m_activeRect = *rect;

    if (!unchanged)
        emit previewUpdated(true, mon.name, bounds, zone, *rect);
}

void DragSnapController::clearPreview() {
    if (!m_previewVisible)
        return;
    m_previewVisible = false;
    m_activeZone.clear();
    m_activeRect.reset();
    emit previewUpdated(false, {}, {}, {}, {});
}

void DragSnapController::commitDrop() {
    const bool shouldSnap = m_dragging && m_previewVisible && !m_activeZone.isEmpty() && m_activeRect.has_value();
    const WindowInfo origin = m_dragOriginWindow;
    const bool draggedTiled = m_draggedTiled;
    const QString zone = m_activeZone;
    const SnapRect rect = m_activeRect.value_or(SnapRect{});

    resetDrag();

    if (shouldSnap) {
        m_cooldownMs = kPostSnapCooldownMs;
        const bool wasFloating = origin.floating && !draggedTiled;
        const WindowGeometry before{origin.x, origin.y, origin.width, origin.height, wasFloating};
        emit snapRequested(origin.address, zone, rect, before, wasFloating, origin.fullscreen);
    }
}

void DragSnapController::resetDrag() {
    m_dragging = false;
    m_dragMovedFar = false;
    m_draggedTiled = false;
    m_dragDrivenByCompositor = false;
    m_hasBaseline = false;
    m_idleStillMs = 0;
    clearPreview();
}
