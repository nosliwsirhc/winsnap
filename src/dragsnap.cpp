#include "dragsnap.h"

#include <QtGlobal>

namespace {
constexpr int kIdleStillResetMs = 450;
constexpr int kPostSnapCooldownMs = 550;
constexpr int kUnsnapDragThresholdPx = 40;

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
    resetDrag();
    m_cooldownMs = 0;
    if (!sample.ok || !sample.hasWindow)
        return;
    if (sample.window.fullscreen >= 2)
        return;
    m_hasBaseline = true;
    m_baselineWindow = sample.window;
    m_baselineCursor = sample.cursorPos;
    m_lastWindow = sample.window;
    m_lastWindowPos = QPoint(sample.window.x, sample.window.y);
    m_lastCursorPos = sample.cursorPos;
}

void DragSnapController::onSample(const DragSample &sample, int elapsedMs) {
    const int dt = qMax(1, elapsedMs);

    if (m_cooldownMs > 0) {
        m_cooldownMs = qMax(0, m_cooldownMs - dt);
        if (sample.ok && sample.hasWindow) {
            m_hasBaseline = true;
            m_baselineWindow = sample.window;
            m_baselineCursor = sample.cursorPos;
            m_lastWindow = sample.window;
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
    if (win.fullscreen >= 2) {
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
            m_lastWindow = win;
            m_lastWindowPos = winPos;
            m_lastCursorPos = sample.cursorPos;
            return;
        }

        // Ignore window resizes: dragging changes position while keeping size constant.
        if (win.width != m_baselineWindow.width || win.height != m_baselineWindow.height) {
            m_baselineWindow = win;
            m_baselineCursor = sample.cursorPos;
            m_lastWindow = win;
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
            m_dragMovedFar = (movedX + movedY) >= kUnsnapDragThresholdPx;
            m_dragOriginWindow = m_baselineWindow;
            m_lastWindow = win;
            m_decoupledTicks = 0;
            m_stillMs = 0;
            m_lastWindowPos = winPos;
            m_lastCursorPos = sample.cursorPos;
            updatePreviewForSample(sample);
        } else {
            m_lastWindow = win;
            m_lastWindowPos = winPos;
            m_lastCursorPos = sample.cursorPos;
        }
        return;
    }

    // Active drag: cancel if focus switched or the window was resized.
    if (win.address != m_dragOriginWindow.address || win.width != m_dragOriginWindow.width
        || win.height != m_dragOriginWindow.height) {
        cancel();
        return;
    }

    const int distFromOrigin = qAbs(win.x - m_dragOriginWindow.x) + qAbs(win.y - m_dragOriginWindow.y);
    if (distFromOrigin >= kUnsnapDragThresholdPx)
        m_dragMovedFar = true;

    const int winDelta = qAbs(winPos.x() - m_lastWindowPos.x()) + qAbs(winPos.y() - m_lastWindowPos.y());
    const int curDx = sample.cursorPos.x() - m_lastCursorPos.x();
    const int curDy = sample.cursorPos.y() - m_lastCursorPos.y();
    const int curDelta = qAbs(curDx) + qAbs(curDy);

    const MonitorInfo mon = monitorForCursor(sample.cursorPos, win.monitorId);
    const QRect usable = mon.usableArea();
    const bool pushingIntoTopBar = (curDx == 0 && curDy < 0 && sample.cursorPos.y() <= usable.top() + m_edgeMargin);

    m_lastWindow = win;

    // Hyprland's internal drag consumes mouse-up before user keybinds fire, so
    // detect release via cursor-window decoupling (instant when moving cursor
    // after letting go) and stillness dwell (when letting go without wiggling).
    if (winDelta == 0 && curDelta >= 3 && !pushingIntoTopBar) {
        if (++m_decoupledTicks >= 2) {
            commitDrop();
            return;
        }
    } else {
        m_decoupledTicks = 0;
    }

    if (winDelta == 0 && curDelta <= 1) {
        m_stillMs += dt;
        if (!m_activeZone.isEmpty() && m_stillMs >= m_dwellCommitMs) {
            commitDrop();
            return;
        }
        if (m_activeZone.isEmpty() && m_stillMs >= kIdleStillResetMs) {
            commitDrop();
            return;
        }
    } else {
        m_stillMs = 0;
    }

    m_lastWindowPos = winPos;
    m_lastCursorPos = sample.cursorPos;
    updatePreviewForSample(sample);
}

void DragSnapController::onMouseUp(const DragSample &sample) {
    if (m_dragging) {
        if (sample.ok && sample.hasWindow && sample.window.address == m_dragOriginWindow.address) {
            m_lastWindow = sample.window;
            m_lastCursorPos = sample.cursorPos;
            updatePreviewForSample(sample);
        }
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

void DragSnapController::maybeUnsnapOnDrop(const WindowInfo &win, const QPoint &cursor) {
    if (!m_dragMovedFar)
        return;

    const MonitorInfo mon = monitorForCursor(cursor, win.monitorId);
    const QRect usable = mon.usableArea();

    // Case 1: a genuinely Hyprland-tiled window dragged into open space floats
    // at a comfortable size where it was dropped.
    if (!win.floating) {
        const int fw = qMin(1100, static_cast<int>(usable.width() * 0.64));
        const int fh = qMin(760, static_cast<int>(usable.height() * 0.68));
        const int fx = qBound(usable.left() + 10, cursor.x() - fw / 2, qMax(usable.left() + 10, usable.right() - fw - 10));
        const int fy = qBound(usable.top() + 36, cursor.y() - 24, qMax(usable.top() + 36, usable.bottom() - fh - 10));
        SnapRect rect{fx, fy, fw, fh, QRect(fx, fy, fw, fh)};
        m_cooldownMs = kPostSnapCooldownMs;
        emit unsnapRequested(win.address, rect, false, win.fullscreen);
        return;
    }

    // Case 2: a window previously snapped into a zone dragged away into open
    // space restores its pre-snap floating size right where it was dropped.
    const auto it = m_snapped.constFind(win.address);
    if (it == m_snapped.constEnd())
        return;

    const SnappedMemory mem = it.value();
    m_snapped.remove(win.address);
    if (!mem.originalFloatingSize.isValid())
        return;
    if (qAbs(win.width - mem.originalFloatingSize.width()) <= 16
        && qAbs(win.height - mem.originalFloatingSize.height()) <= 16)
        return;

    const int fw = mem.originalFloatingSize.width();
    const int fh = mem.originalFloatingSize.height();
    const int fx = qBound(usable.left() + 10, win.x + (win.width - fw) / 2,
                          qMax(usable.left() + 10, usable.right() - fw - 10));
    const int fy = qBound(usable.top() + 36, win.y, qMax(usable.top() + 36, usable.bottom() - fh - 10));
    SnapRect rect{fx, fy, fw, fh, QRect(fx, fy, fw, fh)};
    m_cooldownMs = kPostSnapCooldownMs;
    emit unsnapRequested(win.address, rect, true, win.fullscreen);
}

void DragSnapController::commitDrop() {
    const bool shouldSnap = m_dragging && m_previewVisible && !m_activeZone.isEmpty() && m_activeRect.has_value();
    const WindowInfo origin = m_dragOriginWindow;
    const WindowInfo latest = m_lastWindow;
    const QPoint dropCursor = m_lastCursorPos;
    const QString zone = m_activeZone;
    const SnapRect rect = m_activeRect.value_or(SnapRect{});
    const bool movedFar = m_dragMovedFar;

    resetDrag();

    if (shouldSnap) {
        // Keep the original pre-snap floating size even when moving directly
        // from one snapped zone into another.
        QSize originalSize(origin.width, origin.height);
        if (const auto it = m_snapped.constFind(origin.address); it != m_snapped.constEnd())
            originalSize = it->originalFloatingSize;

        m_snapped.insert(origin.address,
                         SnappedMemory{zone, QRect(rect.x, rect.y, rect.width, rect.height), originalSize});

        m_cooldownMs = kPostSnapCooldownMs;
        const WindowGeometry before{origin.x, origin.y, origin.width, origin.height, origin.floating};
        emit snapRequested(origin.address, zone, rect, before, origin.floating, origin.fullscreen);
    } else if (movedFar) {
        m_dragMovedFar = true;
        maybeUnsnapOnDrop(latest, dropCursor);
        m_dragMovedFar = false;
    }
}

void DragSnapController::resetDrag() {
    m_dragging = false;
    m_dragMovedFar = false;
    m_hasBaseline = false;
    m_decoupledTicks = 0;
    m_stillMs = 0;
    clearPreview();
}
