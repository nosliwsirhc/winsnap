#include "hyprsocket.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QRegularExpression>

namespace {

QVector<QJsonDocument> extractJsonObjects(const QByteArray &data) {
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
            if (c == '"')
                inString = true;
            else if (c == '{' || c == '[')
                ++depth;
            else if (c == '}' || c == ']') {
                if (--depth == 0) {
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

} // namespace

namespace HyprSocket {

QString defaultCommandSocket() {
    const QString sig = qEnvironmentVariable("HYPRLAND_INSTANCE_SIGNATURE");
    const QString runtime = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (sig.isEmpty() || runtime.isEmpty())
        return {};
    return runtime + "/hypr/" + sig + "/.socket.sock";
}

QString defaultEventSocket() {
    const QString sig = qEnvironmentVariable("HYPRLAND_INSTANCE_SIGNATURE");
    const QString runtime = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (sig.isEmpty() || runtime.isEmpty())
        return {};
    return runtime + "/hypr/" + sig + "/.socket2.sock";
}

QByteArray request(const QString &socketPath, const QByteArray &command, int timeoutMs) {
    if (socketPath.isEmpty())
        return {};

    QLocalSocket sock;
    sock.connectToServer(socketPath);
    if (!sock.waitForConnected(timeoutMs))
        return {};

    sock.write(command);
    if (!sock.waitForBytesWritten(timeoutMs))
        return {};

    QByteArray response;
    while (sock.state() == QLocalSocket::ConnectedState) {
        if (sock.waitForReadyRead(timeoutMs))
            response.append(sock.readAll());
        else
            break;
    }
    response.append(sock.readAll());
    return response;
}

DragSample parseDragSample(const QByteArray &batchOutput, bool hyprbarsEnabled) {
    DragSample sample;
    const QVector<QJsonDocument> docs = extractJsonObjects(batchOutput);
    if (docs.size() < 2 || !docs[0].isObject() || !docs[1].isObject())
        return sample;

    sample.ok = true;
    const QJsonObject winObj = docs[0].object();
    const QJsonObject curObj = docs[1].object();

    sample.cursorPos = QPoint(curObj.value("x").toInt(), curObj.value("y").toInt());

    const QString addr = winObj.value("address").toString();
    if (!addr.isEmpty()) {
        sample.hasWindow = true;
        WindowInfo &w = sample.window;
        w.address = addr;
        w.title = winObj.value("title").toString();
        w.windowClass = winObj.value("class").toString();
        const QJsonArray at = winObj.value("at").toArray();
        const QJsonArray sz = winObj.value("size").toArray();
        if (at.size() >= 2) {
            w.x = at[0].toInt();
            w.y = at[1].toInt();
        }
        if (sz.size() >= 2) {
            w.width = sz[0].toInt();
            w.height = sz[1].toInt();
        }
        w.monitorId = winObj.value("monitor").toInt();
        const QJsonObject ws = winObj.value("workspace").toObject();
        w.workspaceId = ws.value("id").toInt();
        w.workspaceName = ws.value("name").toString();
        w.floating = winObj.value("floating").toBool();
        w.fullscreen = winObj.value("fullscreen").toInt();
        w.mapped = winObj.value("mapped").toBool(true);
        w.hidden = winObj.value("hidden").toBool(false);

        bool hasBarTag = false;
        for (const QJsonValue &t : winObj.value("tags").toArray()) {
            const QString tag = t.toString();
            if (tag == "omarchy-titlebar" || tag == "omarchy-titlebar*") {
                hasBarTag = true;
                break;
            }
        }
        w.hasTitlebar = hyprbarsEnabled && hasBarTag;
    }

    return sample;
}

DragSample queryDragSample(const QString &socketPath, bool hyprbarsEnabled) {
    const QByteArray raw = request(socketPath, QByteArrayLiteral("[[BATCH]]j/activewindow;j/cursorpos"));
    return parseDragSample(raw, hyprbarsEnabled);
}

bool installMouseHooks(const QString &socketPath) {
    // Registers lightweight in-memory, non-consuming left-mouse press/release
    // observers so the daemon reacts immediately to drags without modifying
    // Hyprland's config or interfering with Super+drag.
    const QByteArray lua = QByteArrayLiteral(
        "eval "
        "if _G.__winsnap_down then _G.__winsnap_down:remove() end; "
        "if _G.__winsnap_up then _G.__winsnap_up:remove() end; "
        "if _G.__winsnap_super_down then _G.__winsnap_super_down:remove(); _G.__winsnap_super_down = nil end; "
        "if _G.__winsnap_super_up then _G.__winsnap_super_up:remove(); _G.__winsnap_super_up = nil end; "
        "_G.__winsnap_down = hl.bind(\"mouse:272\", hl.dsp.event(\"winsnap_down\"), "
        "{ non_consuming = true, transparent = true }); "
        "_G.__winsnap_up = hl.bind(\"mouse:272\", hl.dsp.event(\"winsnap_up\"), "
        "{ release = true, non_consuming = true, transparent = true })");
    const QByteArray resp = request(socketPath, lua);
    return resp.trimmed() == "ok";
}

void removeMouseHooks(const QString &socketPath) {
    const QByteArray lua = QByteArrayLiteral(
        "eval "
        "if _G.__winsnap_down then _G.__winsnap_down:remove(); _G.__winsnap_down = nil end; "
        "if _G.__winsnap_up then _G.__winsnap_up:remove(); _G.__winsnap_up = nil end; "
        "if _G.__winsnap_super_down then _G.__winsnap_super_down:remove(); _G.__winsnap_super_down = nil end; "
        "if _G.__winsnap_super_up then _G.__winsnap_super_up:remove(); _G.__winsnap_super_up = nil end");
    request(socketPath, lua);
}

bool snapWindow(const QString &socketPath, const QString &address, const SnapRect &rect, bool wasFloating,
                int fullscreenMode) {
    static const QRegularExpression validAddr(QStringLiteral("^0x[0-9a-fA-F]+$"));
    if (!validAddr.match(address).hasMatch())
        return false;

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

    const QByteArray batch = QByteArrayLiteral("[[BATCH]]") + cmds.join(QStringLiteral(" ; ")).toUtf8();
    const QByteArray resp = request(socketPath, batch);
    const QByteArray lower = resp.trimmed().toLower();
    return lower.contains("ok") && !lower.contains("error") && !lower.contains("unknown")
           && !lower.contains("invalid") && !lower.contains("not found");
}

} // namespace HyprSocket
