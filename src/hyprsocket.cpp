#include "hyprsocket.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>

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
    // Registers in-memory, non-consuming hooks so dragging a tiled or maximized
    // window with Super + Left Drag seamlessly switches it to floating mode
    // right before Hyprland's native drag dispatcher begins, while plain
    // mouse:272 hooks notify the daemon on press/release.
    const QByteArray lua = QByteArrayLiteral(
        "eval "
        "if _G.__winsnap_down then _G.__winsnap_down:remove() end; "
        "if _G.__winsnap_up then _G.__winsnap_up:remove() end; "
        "if _G.__winsnap_super_down then _G.__winsnap_super_down:remove() end; "
        "if _G.__winsnap_super_up then _G.__winsnap_super_up:remove() end; "
        "_G.__winsnap_down = hl.bind(\"mouse:272\", hl.dsp.event(\"winsnap_down\"), "
        "{ non_consuming = true, transparent = true }); "
        "_G.__winsnap_up = hl.bind(\"mouse:272\", hl.dsp.event(\"winsnap_up\"), "
        "{ release = true, non_consuming = true, transparent = true }); "
        "hl.unbind(\"SUPER + mouse:272\"); "
        "_G.__winsnap_super_down = hl.bind(\"SUPER + mouse:272\", function() "
        "  local w = hl.get_active_window(); "
        "  local cur = hl.get_cursor_pos(); "
        "  if w and (not w.floating or (w.fullscreen or 0) == 1) then "
        "    if (w.fullscreen or 0) == 1 then "
        "      hl.dispatch(hl.dsp.window.fullscreen({ mode = \"maximized\", action = \"unset\", window = w })); "
        "    end; "
        "    if not w.floating then "
        "      local mon = w.monitor or hl.get_monitor_at_cursor(); "
        "      local uw, uh, ux, uy = 1600, 960, 0, 32; "
        "      if mon and mon.width then "
        "        local sc = (mon.scale and mon.scale > 0) and mon.scale or 1; "
        "        local lw = math.floor(mon.width / sc); "
        "        local lh = math.floor(mon.height / sc); "
        "        if (mon.transform or 0) % 2 == 1 then lw, lh = lh, lw end; "
        "        local res = mon.reserved or {}; "
        "        ux = (mon.x or 0) + (res.left or 0); "
        "        uy = (mon.y or 0) + (res.top or 0); "
        "        uw = math.max(320, lw - (res.left or 0) - (res.right or 0)); "
        "        uh = math.max(240, lh - (res.top or 0) - (res.bottom or 0)); "
        "      end; "
        "      local fw = math.min(1100, math.floor(uw * 0.64)); "
        "      local fh = math.min(760, math.floor(uh * 0.68)); "
        "      local fx = ux + math.floor((uw - fw) / 2); "
        "      local fy = uy + math.floor((uh - fh) / 2); "
        "      if cur then "
        "        fx = math.max(ux + 10, math.min(ux + uw - fw - 10, math.floor(cur.x - fw / 2))); "
        "        fy = math.max(uy + 36, math.min(uy + uh - fh - 10, math.floor(cur.y - 24))); "
        "      end; "
        "      hl.dispatch(hl.dsp.window.float({ action = \"on\", window = w })); "
        "      hl.dispatch(hl.dsp.window.resize({ x = fw, y = fh, relative = false, window = w })); "
        "      hl.dispatch(hl.dsp.window.move({ x = fx, y = fy, relative = false, window = w })); "
        "    end; "
        "  end; "
        "  hl.dispatch(hl.dsp.event(\"winsnap_super_down\")); "
        "end, { non_consuming = true, transparent = true }); "
        "_G.__winsnap_super_drag = hl.bind(\"SUPER + mouse:272\", hl.dsp.window.drag(), "
        "{ mouse = true, description = \"Move window\" }); "
        "_G.__winsnap_super_up = hl.bind(\"SUPER + mouse:272\", hl.dsp.event(\"winsnap_super_up\"), "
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
        "if _G.__winsnap_super_up then _G.__winsnap_super_up:remove(); _G.__winsnap_super_up = nil end; "
        "_G.__winsnap_super_drag = nil");
    request(socketPath, lua);
}

} // namespace HyprSocket
