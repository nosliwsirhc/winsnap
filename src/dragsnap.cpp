#include "dragsnap.h"

#include <QtGlobal>

namespace {
constexpr int kIdleStillResetMs = 450;
constexpr int kPostSnapCooldownMs = 400;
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
    if (!sample.window.floating || sample.window.fullscreen != 0)
        return;
    m_hasBaseline = true;
    m_baselineWindow = sample.window;
    m_baselineCursor = sample.cursorPos;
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
            m_dragOriginWindow = m_baselineWindow;
            m_decoupledTicks = 0;
            m_stillMs = 0;
            m_lastWindowPos = winPos;
            m_lastCursorPos = sample.cursorPos;
            updatePreviewForSample(sample);
        } else {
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

    const int winDelta = qAbs(winPos.x() - m_lastWindowPos.x()) + qAbs(winPos.y() - m_lastWindowPos.y());
    const int curDx = sample.cursorPos.x() - m_lastCursorPos.x();
    const int curDy = sample.cursorPos.y() - m_lastCursorPos.y();
    const int curDelta = qAbs(curDx) + qAbs(curDy);

    // Hyprland's internal drag (titlebar drag or Super+mouse:272) consumes the
    // left-mouse release event before user keybinds fire, so we detect release
    // both via cursor-window decoupling (instant when moving the cursor after
    // letting go) and via a brief stillness dwell (when letting go with a
    // stationary hand).
    const MonitorInfo mon = monitorForCursor(sample.cursorPos, win.monitorId);
    const QRect usable = mon.usableArea();
    const bool pushingIntoTopBar = (curDx == 0 && curDy < 0 && sample.cursorPos.y() <= usable.top() + m_edgeMargin);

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
            resetDrag();
            m_hasBaseline = true;
            m_baselineWindow = win;
            m_baselineCursor = sample.cursorPos;
            m_lastWindowPos = winPos;
            m_lastCursorPos = sample.cursorPos;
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
    const QString address = m_dragOriginWindow.address;
    const QString zone = m_activeZone;
    const SnapRect rect = m_activeRect.value_or(SnapRect{});
    const WindowGeometry before{m_dragOriginWindow.x, m_dragOriginWindow.y, m_dragOriginWindow.width,
                                m_dragOriginWindow.height, m_dragOriginWindow.floating};
    const bool wasFloating = m_dragOriginWindow.floating;
    const int fullscreen = m_dragOriginWindow.fullscreen;

    resetDrag();

    if (shouldSnap) {
        // Ignore the snap animation itself so it isn't mistaken for a new drag.
        m_cooldownMs = kPostSnapCooldownMs;
        emit snapRequested(address, zone, rect, before, wasFloating, fullscreen);
    }
}

void DragSnapController::resetDrag() {
    m_dragging = false;
    m_hasBaseline = false;
    m_decoupledTicks = 0;
    m_stillMs = 0;
    clearPreview();
}
