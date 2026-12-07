#include "cli.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>

#include "hyprclient.h"
#include "settingsstore.h"
#include "snaplayout.h"
#include "undostore.h"

namespace {

const char *kVersion = "0.1.0";

void printUsage(QTextStream &out) {
    out << "Winsnap " << kVersion << " — snap floating windows into screen zones on Hyprland\n\n"
        << "Usage:\n"
        << "  winsnap [open] [--demo]\n"
        << "  winsnap daemon\n"
        << "  winsnap service [status|start|stop|restart] [--json]\n"
        << "  winsnap snap <zone|restore> [--window <addr>] [--gap <px>] [--json]\n"
        << "  winsnap windows [--all] [--json]\n"
        << "  winsnap zones [--gap <px>] [--json]\n"
        << "  winsnap magnetic [on|off|toggle|status] [--gap <px>] [--json]\n"
        << "  winsnap --help | --version\n\n"
        << "Zones:\n"
        << "  left, right, top, bottom,\n"
        << "  top-left, top-right, bottom-left, bottom-right,\n"
        << "  left-third, center-third, right-third, left-two-thirds, right-two-thirds,\n"
        << "  center, maximize, restore\n";
}

MonitorInfo findMonitor(const HyprSnapshot &snap, int monitorId) {
    for (const MonitorInfo &m : snap.monitors) {
        if (m.id == monitorId)
            return m;
    }
    for (const MonitorInfo &m : snap.monitors) {
        if (m.focused)
            return m;
    }
    if (!snap.monitors.isEmpty())
        return snap.monitors.first();
    return MonitorInfo{};
}

const WindowInfo *findTargetWindow(const HyprSnapshot &snap, const QString &requestedAddress) {
    if (!requestedAddress.isEmpty()) {
        for (const WindowInfo &w : snap.windows) {
            if (w.address.compare(requestedAddress, Qt::CaseInsensitive) == 0)
                return &w;
        }
        return nullptr;
    }
    if (!snap.activeWindowAddress.isEmpty()) {
        for (const WindowInfo &w : snap.windows) {
            if (w.address == snap.activeWindowAddress
                && w.windowClass.compare(QStringLiteral("winsnap"), Qt::CaseInsensitive) != 0)
                return &w;
        }
    }
    const WindowInfo *best = nullptr;
    for (const WindowInfo &w : snap.windows) {
        if (!w.mapped || w.hidden || w.workspaceId != snap.activeWorkspaceId)
            continue;
        if (w.windowClass.compare(QStringLiteral("winsnap"), Qt::CaseInsensitive) == 0)
            continue;
        if (!best || w.focusHistoryId < best->focusHistoryId)
            best = &w;
    }
    return best;
}

bool parseOptionInt(const QStringList &args, const QString &flag, int *value, QString *error) {
    const int idx = args.indexOf(flag);
    if (idx < 0)
        return true;
    if (idx + 1 >= args.size()) {
        *error = QStringLiteral("Missing value for %1").arg(flag);
        return false;
    }
    bool ok = false;
    const int parsed = args[idx + 1].toInt(&ok);
    if (!ok || parsed < 0 || parsed > 200) {
        *error = QStringLiteral("Invalid integer for %1: %2").arg(flag, args[idx + 1]);
        return false;
    }
    *value = parsed;
    return true;
}

QString parseOptionString(const QStringList &args, const QString &flag, bool *ok, QString *error) {
    *ok = true;
    const int idx = args.indexOf(flag);
    if (idx < 0)
        return {};
    if (idx + 1 >= args.size()) {
        *ok = false;
        *error = QStringLiteral("Missing value for %1").arg(flag);
        return {};
    }
    return args[idx + 1];
}

QStringList positionalArgs(const QStringList &args) {
    QStringList pos;
    for (int i = 0; i < args.size(); ++i) {
        const QString &a = args[i];
        if (a == "--window" || a == "--gap") {
            ++i;
            continue;
        }
        if (a.startsWith('-'))
            continue;
        pos.append(a);
    }
    return pos;
}

} // namespace

namespace Cli {

bool isCliInvocation(int argc, char *argv[]) {
    if (argc <= 1)
        return false;
    const QString first = QString::fromLocal8Bit(argv[1]);
    if (first == "open" || first == "daemon" || first == "--demo")
        return false;
    return true;
}

int run(const QStringList &arguments, HyprClient &client, const QString &undoFilePath, QTextStream &out,
        QTextStream &err, const QString &settingsFilePath) {
    if (arguments.isEmpty() || arguments.contains("--help") || arguments.contains("-h") || arguments.first() == "help") {
        printUsage(out);
        return 0;
    }
    if (arguments.contains("--version") || arguments.contains("-v")) {
        out << "winsnap " << kVersion << "\n";
        return 0;
    }

    const bool json = arguments.contains("--json");
    const QString cmd = arguments.first();
    const QStringList rest = arguments.mid(1);

    if (cmd == "service") {
        const QStringList pos = positionalArgs(rest);
        const QString action = pos.isEmpty() ? QStringLiteral("status") : pos.first().toLower();
        QStringList sysArgs = {QStringLiteral("--user")};
        if (action == "status") {
            sysArgs << QStringLiteral("is-active") << QStringLiteral("winsnap.service");
        } else if (action == "start") {
            sysArgs << QStringLiteral("enable") << QStringLiteral("--now") << QStringLiteral("winsnap.service");
        } else if (action == "stop") {
            sysArgs << QStringLiteral("disable") << QStringLiteral("--now") << QStringLiteral("winsnap.service");
        } else if (action == "restart") {
            sysArgs << QStringLiteral("restart") << QStringLiteral("winsnap.service");
        } else {
            err << "winsnap: unknown service action '" << action << "' (use status, start, stop, or restart)\n";
            return 1;
        }

        QProcess proc;
        proc.start(QStringLiteral("systemctl"), sysArgs);
        if (!proc.waitForStarted(2000) || !proc.waitForFinished(5000)) {
            err << "winsnap: systemctl failed to run\n";
            return 1;
        }
        const QString stdoutText = QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
        const QString stderrText = QString::fromUtf8(proc.readAllStandardError()).trimmed();

        if (action == "status") {
            const bool active = proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0;
            if (json) {
                out << QJsonDocument(QJsonObject{{"service", "winsnap.service"}, {"active", active},
                                                 {"state", stdoutText.isEmpty() ? QStringLiteral("inactive") : stdoutText}})
                           .toJson(QJsonDocument::Indented);
            } else {
                out << "winsnap.service: " << (stdoutText.isEmpty() ? QStringLiteral("inactive") : stdoutText) << "\n";
            }
            return 0;
        }

        if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
            err << "winsnap: " << (stderrText.isEmpty() ? QStringLiteral("systemctl failed") : stderrText) << "\n";
            return 1;
        }
        if (json) {
            out << QJsonDocument(QJsonObject{{"service", "winsnap.service"}, {"action", action}, {"ok", true}})
                       .toJson(QJsonDocument::Indented);
        } else {
            out << "winsnap.service: " << action << " ok\n";
        }
        return 0;
    }

    const HyprSnapshot snap = client.fetchSnapshotSync();
    if (!snap.available) {
        err << "winsnap: Hyprland is not available (" << (snap.error.isEmpty() ? QStringLiteral("hyprctl failed") : snap.error)
            << ")\n";
        return 1;
    }

    if (cmd == "windows") {
        const bool all = rest.contains("--all");
        QJsonArray arr;
        for (const WindowInfo &w : snap.windows) {
            if (!w.mapped || w.hidden || w.workspaceId < 1)
                continue;
            if (!all && w.workspaceId != snap.activeWorkspaceId)
                continue;
            arr.append(QJsonObject{
                {"address", w.address},
                {"title", w.title},
                {"class", w.windowClass},
                {"workspace", w.workspaceId},
                {"monitor", w.monitorId},
                {"floating", w.floating},
                {"fullscreen", w.fullscreen},
                {"x", w.x},
                {"y", w.y},
                {"width", w.width},
                {"height", w.height},
            });
            if (!json) {
                out << w.address << "\t" << (w.floating ? "float" : "tiled") << "\t" << w.width << "x" << w.height
                    << "+" << w.x << "+" << w.y << "\t" << w.windowClass << "\t" << w.title << "\n";
            }
        }
        if (json)
            out << QJsonDocument(QJsonObject{{"workspace", snap.activeWorkspaceId}, {"windows", arr}})
                       .toJson(QJsonDocument::Indented);
        return 0;
    }

    if (cmd == "zones") {
        SettingsStore settings(settingsFilePath);
        int gap = settings.hasCustomGap() ? settings.gap() : snap.gapsOut;
        QString optErr;
        if (!parseOptionInt(rest, "--gap", &gap, &optErr)) {
            err << "winsnap: " << optErr << "\n";
            return 1;
        }
        const MonitorInfo mon = findMonitor(snap, -1);
        const QRect usable = mon.usableArea();
        const FrameMetrics metrics{gap, snap.borderSize, snap.titlebarHeight};
        QJsonArray arr;
        for (const SnapZone &z : SnapLayout::zones()) {
            const auto rect = SnapLayout::compute(z.id, usable, metrics, snap.hyprbarsEnabled);
            if (!rect)
                continue;
            arr.append(QJsonObject{
                {"id", z.id},
                {"shortcut", z.shortcut},
                {"group", z.group},
                {"x", rect->x},
                {"y", rect->y},
                {"width", rect->width},
                {"height", rect->height},
            });
            if (!json) {
                out << z.id << "\t" << rect->width << "x" << rect->height << "+" << rect->x << "+" << rect->y << "\n";
            }
        }
        if (json)
            out << QJsonDocument(QJsonObject{
                                     {"monitor", mon.name},
                                     {"usableWidth", usable.width()},
                                     {"usableHeight", usable.height()},
                                     {"gap", gap},
                                     {"zones", arr},
                                 })
                       .toJson(QJsonDocument::Indented);
        return 0;
    }

    if (cmd == "magnetic") {
        const QStringList pos = positionalArgs(rest);
        const QString action = pos.isEmpty() ? QStringLiteral("status") : pos.first().toLower();
        int gap = snap.magneticWindowGap;
        QString optErr;
        if (!parseOptionInt(rest, "--gap", &gap, &optErr)) {
            err << "winsnap: " << optErr << "\n";
            return 1;
        }

        bool enabled = snap.magneticSnapEnabled;
        if (action == "status") {
            // Read-only query.
        } else if (action == "on" || action == "off" || action == "toggle") {
            enabled = (action == "on") ? true : (action == "off" ? false : !snap.magneticSnapEnabled);
            QString cmdErr;
            if (!client.setMagneticSnapSync(enabled, gap, &cmdErr)) {
                err << "winsnap: " << cmdErr << "\n";
                return 1;
            }
        } else {
            err << "winsnap: unknown magnetic action '" << action << "' (use on, off, toggle, or status)\n";
            return 1;
        }

        if (json) {
            out << QJsonDocument(QJsonObject{
                                     {"enabled", enabled},
                                     {"gap", gap},
                                     {"respectGaps", action == "status" ? snap.magneticRespectGaps : true},
                                 })
                       .toJson(QJsonDocument::Indented);
        } else {
            out << "magnetic: " << (enabled ? "on" : "off") << " (gap " << gap << " px)\n";
        }
        return 0;
    }

    if (cmd == "snap") {
        const QStringList pos = positionalArgs(rest);
        if (pos.isEmpty()) {
            err << "winsnap: missing zone name (run 'winsnap --help' for zones)\n";
            return 1;
        }
        const QString rawZone = pos.first().toLower();
        bool addrOk = true;
        QString optErr;
        const QString requestedAddr = parseOptionString(rest, "--window", &addrOk, &optErr);
        if (!addrOk) {
            err << "winsnap: " << optErr << "\n";
            return 1;
        }
        SettingsStore settings(settingsFilePath);
        int gap = settings.hasCustomGap() ? settings.gap() : snap.gapsOut;
        if (!parseOptionInt(rest, "--gap", &gap, &optErr)) {
            err << "winsnap: " << optErr << "\n";
            return 1;
        }

        const WindowInfo *target = findTargetWindow(snap, requestedAddr);
        if (!target) {
            err << "winsnap: no matching window found\n";
            return 1;
        }

        UndoStore undo(undoFilePath);
        if (rawZone == "restore" || rawZone == "undo") {
            const auto prev = undo.peekUndo(target->address);
            if (!prev) {
                err << "winsnap: no saved geometry to restore for " << target->address << "\n";
                return 1;
            }
            SnapRect rect{prev->x, prev->y, prev->width, prev->height, QRect(prev->x, prev->y, prev->width, prev->height)};
            QString cmdErr;
            if (!client.snapWindowSync(target->address, rect, target->floating, target->fullscreen, &cmdErr)) {
                err << "winsnap: " << cmdErr << "\n";
                return 1;
            }
            const WindowGeometry current{target->x, target->y, target->width, target->height, target->floating};
            undo.popUndo(target->address, current);
            if (json) {
                out << QJsonDocument(QJsonObject{
                                         {"action", "restore"},
                                         {"window", target->address},
                                         {"x", rect.x},
                                         {"y", rect.y},
                                         {"width", rect.width},
                                         {"height", rect.height},
                                     })
                           .toJson(QJsonDocument::Indented);
            } else {
                out << "Restored " << target->address << " to " << rect.width << "x" << rect.height << "+" << rect.x
                    << "+" << rect.y << "\n";
            }
            return 0;
        }

        const QString canonical = SnapLayout::canonicalZoneId(rawZone);
        if (!SnapLayout::findZone(canonical).has_value()) {
            err << "winsnap: unknown zone '" << rawZone << "'\n";
            return 1;
        }

        const MonitorInfo mon = findMonitor(snap, target->monitorId);
        const FrameMetrics metrics{gap, snap.borderSize, snap.titlebarHeight};
        const auto rect = SnapLayout::compute(canonical, mon.usableArea(), metrics, target->hasTitlebar);
        if (!rect) {
            err << "winsnap: could not compute geometry for zone '" << canonical << "'\n";
            return 1;
        }

        QString cmdErr;
        if (!client.snapWindowSync(target->address, *rect, target->floating, target->fullscreen, &cmdErr)) {
            err << "winsnap: " << cmdErr << "\n";
            return 1;
        }
        undo.recordBeforeSnap(target->address,
                              WindowGeometry{target->x, target->y, target->width, target->height, target->floating});

        if (json) {
            out << QJsonDocument(QJsonObject{
                                     {"action", "snap"},
                                     {"zone", canonical},
                                     {"window", target->address},
                                     {"monitor", mon.name},
                                     {"x", rect->x},
                                     {"y", rect->y},
                                     {"width", rect->width},
                                     {"height", rect->height},
                                 })
                       .toJson(QJsonDocument::Indented);
        } else {
            out << "Snapped " << target->address << " to " << canonical << " (" << rect->width << "x" << rect->height
                << "+" << rect->x << "+" << rect->y << ")\n";
        }
        return 0;
    }

    err << "winsnap: unknown command '" << cmd << "' (run 'winsnap --help')\n";
    return 1;
}

} // namespace Cli
