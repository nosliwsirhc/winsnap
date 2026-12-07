#include "hyprclient.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStandardPaths>

namespace {

const QString kBatchSnapshotQuery =
    QStringLiteral("j/monitors ; j/clients ; j/activeworkspace ; j/activewindow ; "
                   "j/getoption general:gaps_out ; j/getoption general:border_size ; "
                   "j/getoption plugin:hyprbars:enabled ; j/getoption plugin:hyprbars:bar_height ; "
                   "j/getoption general:snap:enabled ; j/getoption general:snap:window_gap ; "
                   "j/getoption general:snap:monitor_gap ; j/getoption general:snap:respect_gaps");

QString defaultEventSocket() {
    const QString sig = qEnvironmentVariable("HYPRLAND_INSTANCE_SIGNATURE");
    const QString runtime = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (sig.isEmpty() || runtime.isEmpty())
        return {};
    return runtime + "/hypr/" + sig + "/.socket2.sock";
}

// Extracts consecutive top-level JSON objects and arrays from hyprctl --batch
// output, skipping plain-text error lines such as "no such option".
QVector<QJsonDocument> extractJsonDocuments(const QByteArray &data) {
    QVector<QJsonDocument> docs;
    int i = 0;
    const int n = data.size();
    while (i < n) {
        while (i < n && data[i] != '{' && data[i] != '[')
            ++i;
        if (i >= n)
            break;

        const int start = i;
        int depth = 0;
        bool inString = false;
        bool escape = false;
        for (; i < n; ++i) {
            const char c = data[i];
            if (inString) {
                if (escape)
                    escape = false;
                else if (c == '\\')
                    escape = true;
                else if (c == '"')
                    inString = false;
                continue;
            }
            if (c == '"') {
                inString = true;
            } else if (c == '{' || c == '[') {
                ++depth;
            } else if (c == '}' || c == ']') {
                --depth;
                if (depth == 0) {
                    ++i;
                    break;
                }
            }
        }
        if (depth == 0) {
            QJsonParseError err;
            const QJsonDocument doc = QJsonDocument::fromJson(data.mid(start, i - start), &err);
            if (err.error == QJsonParseError::NoError && !doc.isNull())
                docs.append(doc);
        }
    }
    return docs;
}

bool readOptionBool(const QJsonObject &obj, bool fallback) {
    if (obj.contains("bool"))
        return obj.value("bool").toBool(fallback);
    if (obj.contains("int"))
        return obj.value("int").toInt(fallback ? 1 : 0) != 0;
    return fallback;
}

bool isRelevantEvent(const QByteArray &line) {
    return line.startsWith("openwindow>>") || line.startsWith("closewindow>>") || line.startsWith("movewindow>>")
           || line.startsWith("movewindowv2>>") || line.startsWith("activewindow>>")
           || line.startsWith("activewindowv2>>") || line.startsWith("workspace>>") || line.startsWith("workspacev2>>")
           || line.startsWith("changefloatingmode>>") || line.startsWith("fullscreen>>")
           || line.startsWith("windowtitle>>") || line.startsWith("windowtitlev2>>")
           || line.startsWith("configreloaded>>") || line.startsWith("monitoradded>>")
           || line.startsWith("monitorremoved>>");
}

bool outputLooksRejected(const QByteArray &out) {
    const QByteArray trimmed = out.trimmed().toLower();
    return trimmed.contains("unknown request") || trimmed.contains("invalid dispatcher");
}

} // namespace

HyprctlClient::HyprctlClient(QObject *parent, const QString &hyprctlPath, const QString &eventSocketPath)
    : HyprClient(parent), m_hyprctl(hyprctlPath.isEmpty() ? QStringLiteral("hyprctl") : hyprctlPath),
      m_eventSocketPath(eventSocketPath.isNull() ? defaultEventSocket() : eventSocketPath) {
    m_refreshTimeout.setSingleShot(true);
    m_refreshTimeout.setInterval(3000);
    connect(&m_refreshTimeout, &QTimer::timeout, &m_refreshProcess, &QProcess::kill);

    connect(&m_refreshProcess, &QProcess::finished, this, [this](int exitCode, QProcess::ExitStatus status) {
        m_refreshTimeout.stop();
        m_refreshRunning = false;
        const QByteArray stdoutData = m_refreshProcess.readAllStandardOutput();
        const QByteArray stderrData = m_refreshProcess.readAllStandardError();

        HyprSnapshot snapshot;
        if (status == QProcess::NormalExit && exitCode == 0 && !stdoutData.trimmed().isEmpty()) {
            snapshot = parseBatchOutput(stdoutData);
        } else {
            snapshot.available = false;
            const QString detail = QString::fromUtf8(stderrData).trimmed();
            snapshot.error = detail.isEmpty() ? QStringLiteral("hyprctl_unavailable") : detail;
        }
        emit snapshotReady(snapshot);

        if (m_refreshPending) {
            m_refreshPending = false;
            refresh();
        }
    });

    connect(&m_refreshProcess, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            m_refreshTimeout.stop();
            m_refreshRunning = false;
            HyprSnapshot snapshot;
            snapshot.available = false;
            snapshot.error = QStringLiteral("hyprctl_missing");
            emit snapshotReady(snapshot);
        }
    });

    m_eventDebounce.setSingleShot(true);
    m_eventDebounce.setInterval(60);
    connect(&m_eventDebounce, &QTimer::timeout, this, &HyprClient::hyprlandEvent);

    m_reconnect.setSingleShot(true);
    m_reconnect.setInterval(1500);
    connect(&m_reconnect, &QTimer::timeout, this, &HyprctlClient::connectEventSocket);

    connect(&m_events, &QLocalSocket::readyRead, this, [this] { handleEventBytes(m_events.readAll()); });
    connect(&m_events, &QLocalSocket::connected, this, [this] { m_eventBuffer.clear(); });
    connect(&m_events, &QLocalSocket::disconnected, this, [this] {
        if (!m_eventSocketPath.isEmpty())
            m_reconnect.start();
    });
    connect(&m_events, &QLocalSocket::errorOccurred, this, [this](QLocalSocket::LocalSocketError) {
        if (!m_eventSocketPath.isEmpty() && m_events.state() == QLocalSocket::UnconnectedState)
            m_reconnect.start();
    });

    if (!m_eventSocketPath.isEmpty())
        connectEventSocket();
}

HyprctlClient::~HyprctlClient() {
    m_refreshTimeout.stop();
    m_reconnect.stop();
    m_eventDebounce.stop();
    m_events.disconnect(this);
    m_events.abort();
    m_refreshProcess.disconnect(this);
    if (m_refreshProcess.state() != QProcess::NotRunning) {
        m_refreshProcess.kill();
        m_refreshProcess.waitForFinished(500);
    }
}

bool HyprctlClient::isValidAddress(const QString &address) {
    static const QRegularExpression re(QStringLiteral("^0x[0-9a-fA-F]+$"));
    return re.match(address).hasMatch();
}

int HyprctlClient::parseCssFirstInt(const QString &css, int fallback) {
    const QStringList parts = css.trimmed().split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
    if (parts.isEmpty())
        return fallback;
    bool ok = false;
    const int value = parts.first().toInt(&ok);
    return ok ? qMax(0, value) : fallback;
}

HyprSnapshot HyprctlClient::parseBatchOutput(const QByteArray &output) {
    HyprSnapshot snap;
    const QVector<QJsonDocument> docs = extractJsonDocuments(output);
    if (docs.size() < 2 || !docs[0].isArray() || !docs[1].isArray()) {
        snap.available = false;
        snap.error = QStringLiteral("hyprctl_invalid_output");
        return snap;
    }

    snap.available = true;

    // 1. Monitors
    for (const QJsonValue &val : docs[0].array()) {
        const QJsonObject obj = val.toObject();
        MonitorInfo m;
        m.id = obj.value("id").toInt();
        m.name = obj.value("name").toString();
        m.x = obj.value("x").toInt();
        m.y = obj.value("y").toInt();
        m.pixelWidth = obj.value("width").toInt(1920);
        m.pixelHeight = obj.value("height").toInt(1080);
        m.scale = obj.value("scale").toDouble(1.0);
        m.transform = obj.value("transform").toInt(0);
        m.focused = obj.value("focused").toBool(false);
        m.activeWorkspaceId = obj.value("activeWorkspace").toObject().value("id").toInt(1);
        const QJsonArray res = obj.value("reserved").toArray();
        if (res.size() >= 4) {
            m.reservedLeft = res[0].toInt();
            m.reservedTop = res[1].toInt();
            m.reservedRight = res[2].toInt();
            m.reservedBottom = res[3].toInt();
        }
        snap.monitors.append(m);
    }

    // 2. Active workspace and active window
    if (docs.size() >= 3 && docs[2].isObject())
        snap.activeWorkspaceId = docs[2].object().value("id").toInt(1);
    if (docs.size() >= 4 && docs[3].isObject())
        snap.activeWindowAddress = docs[3].object().value("address").toString();

    // 3. Options (read before mapping windows so hyprbarsEnabled is known)
    for (int idx = 4; idx < docs.size(); ++idx) {
        if (!docs[idx].isObject())
            continue;
        const QJsonObject opt = docs[idx].object();
        const QString name = opt.value("option").toString();
        if (name == "general:gaps_out") {
            if (opt.contains("css"))
                snap.gapsOut = parseCssFirstInt(opt.value("css").toString(), snap.gapsOut);
            else if (opt.contains("custom"))
                snap.gapsOut = parseCssFirstInt(opt.value("custom").toString(), snap.gapsOut);
            else if (opt.contains("int"))
                snap.gapsOut = qMax(0, opt.value("int").toInt(snap.gapsOut));
        } else if (name == "general:border_size") {
            snap.borderSize = qMax(0, opt.value("int").toInt(snap.borderSize));
        } else if (name == "plugin:hyprbars:enabled") {
            snap.hyprbarsEnabled = readOptionBool(opt, snap.hyprbarsEnabled);
        } else if (name == "plugin:hyprbars:bar_height") {
            snap.titlebarHeight = qMax(0, opt.value("int").toInt(snap.titlebarHeight));
        } else if (name == "general:snap:enabled") {
            snap.magneticSnapEnabled = readOptionBool(opt, snap.magneticSnapEnabled);
        } else if (name == "general:snap:window_gap") {
            snap.magneticWindowGap = qMax(0, opt.value("int").toInt(snap.magneticWindowGap));
        } else if (name == "general:snap:monitor_gap") {
            snap.magneticMonitorGap = qMax(0, opt.value("int").toInt(snap.magneticMonitorGap));
        } else if (name == "general:snap:respect_gaps") {
            snap.magneticRespectGaps = readOptionBool(opt, snap.magneticRespectGaps);
        }
    }

    // 4. Clients
    for (const QJsonValue &val : docs[1].array()) {
        const QJsonObject obj = val.toObject();
        WindowInfo w;
        w.address = obj.value("address").toString();
        w.title = obj.value("title").toString();
        w.windowClass = obj.value("class").toString();
        const QJsonArray at = obj.value("at").toArray();
        const QJsonArray sz = obj.value("size").toArray();
        if (at.size() >= 2) {
            w.x = at[0].toInt();
            w.y = at[1].toInt();
        }
        if (sz.size() >= 2) {
            w.width = sz[0].toInt();
            w.height = sz[1].toInt();
        }
        w.monitorId = obj.value("monitor").toInt();
        const QJsonObject ws = obj.value("workspace").toObject();
        w.workspaceId = ws.value("id").toInt();
        w.workspaceName = ws.value("name").toString();
        w.floating = obj.value("floating").toBool();
        w.fullscreen = obj.value("fullscreen").toInt();
        w.mapped = obj.value("mapped").toBool(true);
        w.hidden = obj.value("hidden").toBool(false);
        w.focusHistoryId = obj.value("focusHistoryID").toInt();

        bool hasTitlebarTag = false;
        for (const QJsonValue &tagVal : obj.value("tags").toArray()) {
            const QString tag = tagVal.toString();
            if (tag == "omarchy-titlebar" || tag == "omarchy-titlebar*") {
                hasTitlebarTag = true;
                break;
            }
        }
        w.hasTitlebar = snap.hyprbarsEnabled && hasTitlebarTag;
        snap.windows.append(w);
    }

    return snap;
}

void HyprctlClient::refresh() {
    if (m_refreshRunning) {
        m_refreshPending = true;
        return;
    }
    m_refreshRunning = true;
    m_refreshTimeout.start();
    m_refreshProcess.start(m_hyprctl, {QStringLiteral("--batch"), kBatchSnapshotQuery});
}

QString HyprctlClient::buildSnapBatchLua(const QString &address, const SnapRect &rect, bool wasFloating,
                                         int fullscreenMode) const {
    QStringList cmds;
    const QString winArg = QStringLiteral("window = \"address:%1\"").arg(address);
    if (fullscreenMode == 1)
        cmds << QStringLiteral("dispatch hl.dsp.window.fullscreen({ mode = \"maximized\", action = \"unset\", %1 })")
                    .arg(winArg);
    else if (fullscreenMode >= 2)
        cmds << QStringLiteral("dispatch hl.dsp.window.fullscreen({ mode = \"fullscreen\", action = \"unset\", %1 })")
                    .arg(winArg);
    if (!wasFloating)
        cmds << QStringLiteral("dispatch hl.dsp.window.float({ action = \"on\", %1 })").arg(winArg);
    cmds << QStringLiteral("dispatch hl.dsp.window.resize({ x = %1, y = %2, relative = false, %3 })")
                .arg(rect.width)
                .arg(rect.height)
                .arg(winArg);
    cmds << QStringLiteral("dispatch hl.dsp.window.move({ x = %1, y = %2, relative = false, %3 })")
                .arg(rect.x)
                .arg(rect.y)
                .arg(winArg);
    return cmds.join(QStringLiteral(" ; "));
}

QString HyprctlClient::buildSnapBatchLegacy(const QString &address, const SnapRect &rect, bool wasFloating,
                                            int fullscreenMode) const {
    QStringList cmds;
    const QString target = QStringLiteral("address:%1").arg(address);
    if (fullscreenMode != 0)
        cmds << QStringLiteral("dispatch fullscreenstate 0 0");
    if (!wasFloating)
        cmds << QStringLiteral("dispatch setfloating %1").arg(target);
    cmds << QStringLiteral("dispatch resizewindowpixel exact %1 %2,%3").arg(rect.width).arg(rect.height).arg(target);
    cmds << QStringLiteral("dispatch movewindowpixel exact %1 %2,%3").arg(rect.x).arg(rect.y).arg(target);
    return cmds.join(QStringLiteral(" ; "));
}

void HyprctlClient::runAsyncCommand(const QStringList &args, const QStringList &fallbackArgs) {
    auto *proc = new QProcess(this);
    auto locker = std::make_shared<QEventLoopLocker>();
    auto *timeout = new QTimer(proc);
    timeout->setSingleShot(true);
    timeout->setInterval(3000);
    connect(timeout, &QTimer::timeout, proc, &QProcess::kill);

    connect(proc, &QProcess::finished, this,
            [this, proc, timeout, locker, fallbackArgs](int exitCode, QProcess::ExitStatus status) {
                timeout->stop();
                const QByteArray out = proc->readAllStandardOutput();
                const QByteArray err = proc->readAllStandardError();
                proc->deleteLater();

                if (!fallbackArgs.isEmpty()
                    && (status != QProcess::NormalExit || exitCode != 0 || outputLooksRejected(out))) {
                    runAsyncCommand(fallbackArgs);
                    return;
                }
                const bool ok = status == QProcess::NormalExit && exitCode == 0 && !outputLooksRejected(out);
                const QString message =
                    ok ? QString() : QString::fromUtf8(err.trimmed().isEmpty() ? out.trimmed() : err.trimmed());
                emit commandFinished(ok, message);
            });

    connect(proc, &QProcess::errorOccurred, this, [this, proc, timeout, locker](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            timeout->stop();
            proc->deleteLater();
            emit commandFinished(false, QStringLiteral("hyprctl_missing"));
        }
    });

    timeout->start();
    proc->start(m_hyprctl, args);
}

void HyprctlClient::snapWindow(const QString &address, const SnapRect &rect, bool wasFloating, int fullscreenMode) {
    if (!isValidAddress(address)) {
        emit commandFinished(false, QStringLiteral("invalid_window_address"));
        return;
    }
    const QStringList primary = {QStringLiteral("--batch"),
                                 buildSnapBatchLua(address, rect, wasFloating, fullscreenMode)};
    const QStringList fallback = {QStringLiteral("--batch"),
                                  buildSnapBatchLegacy(address, rect, wasFloating, fullscreenMode)};
    runAsyncCommand(primary, fallback);
}

void HyprctlClient::setMagneticSnap(bool enabled, int gap) {
    const int safeGap = qBound(0, gap, 64);
    const QString lua =
        QStringLiteral("hl.config({ general = { snap = { enabled = %1, window_gap = %2, monitor_gap = %2, "
                       "respect_gaps = true } } })")
            .arg(enabled ? QStringLiteral("true") : QStringLiteral("false"))
            .arg(safeGap);
    const QString legacy =
        QStringLiteral("keyword general:snap:enabled %1 ; keyword general:snap:window_gap %2 ; "
                       "keyword general:snap:monitor_gap %2 ; keyword general:snap:respect_gaps 1")
            .arg(enabled ? 1 : 0)
            .arg(safeGap);
    runAsyncCommand({QStringLiteral("eval"), lua}, {QStringLiteral("--batch"), legacy});
}

void HyprctlClient::focusWindow(const QString &address) {
    if (!isValidAddress(address))
        return;
    const QString lua = QStringLiteral("hl.dsp.focus({ window = \"address:%1\" })").arg(address);
    const QString legacy = QStringLiteral("address:%1").arg(address);
    runAsyncCommand({QStringLiteral("dispatch"), lua}, {QStringLiteral("dispatch"), QStringLiteral("focuswindow"), legacy});
}

HyprSnapshot HyprctlClient::fetchSnapshotSync() {
    QProcess proc;
    proc.start(m_hyprctl, {QStringLiteral("--batch"), kBatchSnapshotQuery});
    if (!proc.waitForStarted(2000) || !proc.waitForFinished(3000)) {
        HyprSnapshot snap;
        snap.available = false;
        snap.error = QStringLiteral("hyprctl_unavailable");
        return snap;
    }
    if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
        HyprSnapshot snap;
        snap.available = false;
        snap.error = QString::fromUtf8(proc.readAllStandardError()).trimmed();
        if (snap.error.isEmpty())
            snap.error = QStringLiteral("hyprctl_failed");
        return snap;
    }
    return parseBatchOutput(proc.readAllStandardOutput());
}

bool HyprctlClient::snapWindowSync(const QString &address, const SnapRect &rect, bool wasFloating, int fullscreenMode,
                                   QString *error) {
    if (!isValidAddress(address)) {
        if (error)
            *error = QStringLiteral("Invalid window address");
        return false;
    }

    auto runOnce = [&](const QStringList &args, QByteArray *out, QByteArray *err) {
        QProcess proc;
        proc.start(m_hyprctl, args);
        if (!proc.waitForStarted(2000) || !proc.waitForFinished(3000))
            return false;
        *out = proc.readAllStandardOutput();
        *err = proc.readAllStandardError();
        return proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0 && !outputLooksRejected(*out);
    };

    QByteArray out, err;
    if (runOnce({QStringLiteral("--batch"), buildSnapBatchLua(address, rect, wasFloating, fullscreenMode)}, &out, &err))
        return true;
    if (runOnce({QStringLiteral("--batch"), buildSnapBatchLegacy(address, rect, wasFloating, fullscreenMode)}, &out, &err))
        return true;

    if (error) {
        const QString msg = QString::fromUtf8(err.trimmed().isEmpty() ? out.trimmed() : err.trimmed());
        *error = msg.isEmpty() ? QStringLiteral("Failed to snap window") : msg;
    }
    return false;
}

bool HyprctlClient::setMagneticSnapSync(bool enabled, int gap, QString *error) {
    const int safeGap = qBound(0, gap, 64);
    const QString lua =
        QStringLiteral("hl.config({ general = { snap = { enabled = %1, window_gap = %2, monitor_gap = %2, "
                       "respect_gaps = true } } })")
            .arg(enabled ? QStringLiteral("true") : QStringLiteral("false"))
            .arg(safeGap);
    const QString legacy =
        QStringLiteral("keyword general:snap:enabled %1 ; keyword general:snap:window_gap %2 ; "
                       "keyword general:snap:monitor_gap %2 ; keyword general:snap:respect_gaps 1")
            .arg(enabled ? 1 : 0)
            .arg(safeGap);

    auto runOnce = [&](const QStringList &args, QByteArray *out, QByteArray *err) {
        QProcess proc;
        proc.start(m_hyprctl, args);
        if (!proc.waitForStarted(2000) || !proc.waitForFinished(3000))
            return false;
        *out = proc.readAllStandardOutput();
        *err = proc.readAllStandardError();
        return proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0 && !outputLooksRejected(*out);
    };

    QByteArray out, err;
    if (runOnce({QStringLiteral("eval"), lua}, &out, &err))
        return true;
    if (runOnce({QStringLiteral("--batch"), legacy}, &out, &err))
        return true;

    if (error) {
        const QString msg = QString::fromUtf8(err.trimmed().isEmpty() ? out.trimmed() : err.trimmed());
        *error = msg.isEmpty() ? QStringLiteral("Failed to update Hyprland magnetic snap") : msg;
    }
    return false;
}

void HyprctlClient::connectEventSocket() {
    if (m_eventSocketPath.isEmpty())
        return;
    if (m_events.state() == QLocalSocket::ConnectedState || m_events.state() == QLocalSocket::ConnectingState)
        return;
    m_events.connectToServer(m_eventSocketPath);
}

void HyprctlClient::handleEventBytes(const QByteArray &chunk) {
    m_eventBuffer.append(chunk);
    bool trigger = false;
    while (true) {
        const int nl = m_eventBuffer.indexOf('\n');
        if (nl < 0)
            break;
        const QByteArray line = m_eventBuffer.left(nl).trimmed();
        m_eventBuffer.remove(0, nl + 1);
        if (isRelevantEvent(line))
            trigger = true;
    }
    if (trigger)
        m_eventDebounce.start();
}
