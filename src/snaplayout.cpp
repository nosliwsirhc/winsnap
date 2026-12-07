#include "snaplayout.h"

#include <QtGlobal>
#include <cmath>

QRect MonitorInfo::logicalBounds() const {
    const double safeScale = scale > 0.0 ? scale : 1.0;
    int w = static_cast<int>(std::floor(pixelWidth / safeScale));
    int h = static_cast<int>(std::floor(pixelHeight / safeScale));
    // Odd transforms (90 and 270 degrees, including flipped variants) swap axes.
    if ((transform & 1) != 0)
        std::swap(w, h);
    return QRect(x, y, qMax(1, w), qMax(1, h));
}

QRect MonitorInfo::usableArea() const {
    const QRect bounds = logicalBounds();
    const int w = qMax(1, bounds.width() - reservedLeft - reservedRight);
    const int h = qMax(1, bounds.height() - reservedTop - reservedBottom);
    return QRect(bounds.x() + reservedLeft, bounds.y() + reservedTop, w, h);
}

namespace SnapLayout {

QVector<SnapZone> zones() {
    return {
        {"left", "H", "halves", 0.0, 0.0, 0.5, 1.0},
        {"right", "L", "halves", 0.5, 0.0, 0.5, 1.0},
        {"top", "K", "halves", 0.0, 0.0, 1.0, 0.5},
        {"bottom", "J", "halves", 0.0, 0.5, 1.0, 0.5},
        {"maximize", "M", "full", 0.0, 0.0, 1.0, 1.0},

        {"top-left", "1", "quarters", 0.0, 0.0, 0.5, 0.5},
        {"top-right", "2", "quarters", 0.5, 0.0, 0.5, 0.5},
        {"bottom-left", "3", "quarters", 0.0, 0.5, 0.5, 0.5},
        {"bottom-right", "4", "quarters", 0.5, 0.5, 0.5, 0.5},
        {"center", "C", "full", 0.16, 0.13, 0.68, 0.74},

        {"left-third", "5", "thirds", 0.0, 0.0, 1.0 / 3.0, 1.0},
        {"center-third", "6", "thirds", 1.0 / 3.0, 0.0, 1.0 / 3.0, 1.0},
        {"right-third", "7", "thirds", 2.0 / 3.0, 0.0, 1.0 / 3.0, 1.0},
        {"left-two-thirds", "8", "thirds", 0.0, 0.0, 2.0 / 3.0, 1.0},
        {"right-two-thirds", "9", "thirds", 1.0 / 3.0, 0.0, 2.0 / 3.0, 1.0},
    };
}

QString canonicalZoneId(const QString &input) {
    const QString key = input.trimmed().toLower().replace('_', '-');
    if (key == "l" || key == "left-half")
        return "left";
    if (key == "r" || key == "right-half")
        return "right";
    if (key == "t" || key == "top-half")
        return "top";
    if (key == "b" || key == "bottom-half")
        return "bottom";
    if (key == "tl")
        return "top-left";
    if (key == "tr")
        return "top-right";
    if (key == "bl")
        return "bottom-left";
    if (key == "br")
        return "bottom-right";
    if (key == "c")
        return "center";
    if (key == "m" || key == "max" || key == "full")
        return "maximize";
    return key;
}

std::optional<SnapZone> findZone(const QString &id) {
    const QString canonical = canonicalZoneId(id);
    for (const SnapZone &zone : zones()) {
        if (zone.id == canonical)
            return zone;
    }
    return std::nullopt;
}

namespace {

// Divides [origin, origin + span] into `count` equal slots separated by `gap`,
// returning the [start, length] covering slots [fromSlot, toSlot). The last
// slot absorbs integer division remainder so outer edges align cleanly.
QPair<int, int> gridSpan(int origin, int span, int gap, int count, int fromSlot, int toSlot) {
    const int available = qMax(count, span - gap * (count - 1));
    const int slot = available / count;
    const int start = origin + fromSlot * (slot + gap);
    const int end = (toSlot >= count) ? (origin + span) : (origin + toSlot * slot + (toSlot - 1) * gap);
    return {start, qMax(1, end - start)};
}

} // namespace

std::optional<SnapRect> compute(const QString &zoneId, const QRect &usableArea, const FrameMetrics &metrics,
                                bool hasTitlebar) {
    const QString canonical = canonicalZoneId(zoneId);
    if (!findZone(canonical).has_value() || !usableArea.isValid())
        return std::nullopt;

    const int gap = qMax(0, metrics.gap);
    const int innerX = usableArea.x() + gap;
    const int innerY = usableArea.y() + gap;
    const int innerW = qMax(120, usableArea.width() - 2 * gap);
    const int innerH = qMax(80, usableArea.height() - 2 * gap);

    int outerX = innerX;
    int outerY = innerY;
    int outerW = innerW;
    int outerH = innerH;

    auto setGrid = [&](int cols, int colFrom, int colTo, int rows, int rowFrom, int rowTo) {
        const auto [x, w] = gridSpan(innerX, innerW, gap, cols, colFrom, colTo);
        const auto [y, h] = gridSpan(innerY, innerH, gap, rows, rowFrom, rowTo);
        outerX = x;
        outerY = y;
        outerW = w;
        outerH = h;
    };

    if (canonical == "left") {
        setGrid(2, 0, 1, 1, 0, 1);
    } else if (canonical == "right") {
        setGrid(2, 1, 2, 1, 0, 1);
    } else if (canonical == "top") {
        setGrid(1, 0, 1, 2, 0, 1);
    } else if (canonical == "bottom") {
        setGrid(1, 0, 1, 2, 1, 2);
    } else if (canonical == "top-left") {
        setGrid(2, 0, 1, 2, 0, 1);
    } else if (canonical == "top-right") {
        setGrid(2, 1, 2, 2, 0, 1);
    } else if (canonical == "bottom-left") {
        setGrid(2, 0, 1, 2, 1, 2);
    } else if (canonical == "bottom-right") {
        setGrid(2, 1, 2, 2, 1, 2);
    } else if (canonical == "left-third") {
        setGrid(3, 0, 1, 1, 0, 1);
    } else if (canonical == "center-third") {
        setGrid(3, 1, 2, 1, 0, 1);
    } else if (canonical == "right-third") {
        setGrid(3, 2, 3, 1, 0, 1);
    } else if (canonical == "left-two-thirds") {
        setGrid(3, 0, 2, 1, 0, 1);
    } else if (canonical == "right-two-thirds") {
        setGrid(3, 1, 3, 1, 0, 1);
    } else if (canonical == "center") {
        // Match Omarchy's comfortable floating window proportions, clamped inside
        // the monitor's outer gap.
        outerW = qMin(innerW, qMin(1100, qRound(usableArea.width() * 0.68)));
        outerH = qMin(innerH, qMin(760, qRound(usableArea.height() * 0.74)));
        outerX = usableArea.x() + (usableArea.width() - outerW) / 2;
        outerY = usableArea.y() + (usableArea.height() - outerH) / 2;
    } else if (canonical == "maximize") {
        // Already fills the inner canvas.
    }

    // Hyprland's move/resize coordinates describe the client surface inside the
    // window border and below the optional hyprbars titlebar.
    const int border = qMax(0, metrics.borderSize);
    const int titlebar = hasTitlebar ? qMax(0, metrics.titlebarHeight) : 0;

    SnapRect rect;
    rect.outerRect = QRect(outerX, outerY, outerW, outerH);
    rect.x = outerX + border;
    rect.y = outerY + border + titlebar;
    rect.width = qMax(120, outerW - 2 * border);
    rect.height = qMax(80, outerH - 2 * border - titlebar);
    return rect;
}

QString zoneAtPoint(double nx, double ny) {
    const double x = qBound(0.0, nx, 1.0);
    const double y = qBound(0.0, ny, 1.0);
    const bool leftEdge = x < 0.28;
    const bool rightEdge = x > 0.72;
    const bool topEdge = y < 0.28;
    const bool bottomEdge = y > 0.72;

    if (leftEdge && topEdge)
        return "top-left";
    if (rightEdge && topEdge)
        return "top-right";
    if (leftEdge && bottomEdge)
        return "bottom-left";
    if (rightEdge && bottomEdge)
        return "bottom-right";
    if (leftEdge)
        return "left";
    if (rightEdge)
        return "right";
    if (topEdge)
        return "top";
    if (bottomEdge)
        return "bottom";
    return "center";
}

QString dragEdgeZone(const QPoint &cursor, const QRect &usableArea, int edgeMargin, int cornerSize) {
    if (!usableArea.isValid())
        return {};

    const int edge = qMax(4, edgeMargin);
    const int corner = qBound(edge, cornerSize, qMin(usableArea.width(), usableArea.height()) / 3);

    const bool nearLeft = cursor.x() <= usableArea.left() + edge;
    const bool nearRight = cursor.x() >= usableArea.right() - edge;
    const bool nearTop = cursor.y() <= usableArea.top() + edge;
    const bool nearBottom = cursor.y() >= usableArea.bottom() - edge;

    const bool inTopCornerBand = cursor.y() <= usableArea.top() + corner;
    const bool inBottomCornerBand = cursor.y() >= usableArea.bottom() - corner;
    const bool inLeftCornerBand = cursor.x() <= usableArea.left() + corner;
    const bool inRightCornerBand = cursor.x() >= usableArea.right() - corner;

    if ((nearLeft && inTopCornerBand) || (nearTop && inLeftCornerBand))
        return QStringLiteral("top-left");
    if ((nearRight && inTopCornerBand) || (nearTop && inRightCornerBand))
        return QStringLiteral("top-right");
    if ((nearLeft && inBottomCornerBand) || (nearBottom && inLeftCornerBand))
        return QStringLiteral("bottom-left");
    if ((nearRight && inBottomCornerBand) || (nearBottom && inRightCornerBand))
        return QStringLiteral("bottom-right");

    // Dragging straight to the top edge maximizes, matching Windows Aero Snap.
    if (nearTop)
        return QStringLiteral("maximize");
    if (nearLeft)
        return QStringLiteral("left");
    if (nearRight)
        return QStringLiteral("right");
    if (nearBottom)
        return QStringLiteral("bottom");

    return {};
}

} // namespace SnapLayout
