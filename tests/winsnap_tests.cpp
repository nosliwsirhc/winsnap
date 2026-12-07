#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTextStream>
#include <QtTest>

#include "backend.h"
#include "cli.h"
#include "daemon.h"
#include "dragsnap.h"
#include "hyprclient.h"
#include "hyprsocket.h"
#include "settingsstore.h"
#include "snaplayout.h"
#include "theme.h"
#include "translator.h"
#include "undostore.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                // The arguments after the text, to the call's closing parenthesis.
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

class FakeHyprClient : public HyprClient {
public:
    struct SnapCall {
        QString address;
        SnapRect rect;
        bool wasFloating = false;
        int fullscreenMode = 0;
    };

    explicit FakeHyprClient(QObject *parent = nullptr) : HyprClient(parent) {
        snapshot.available = true;
        snapshot.activeWorkspaceId = 1;
        snapshot.gapsOut = 10;
        snapshot.borderSize = 2;
        snapshot.titlebarHeight = 30;
        snapshot.hyprbarsEnabled = true;
        snapshot.magneticSnapEnabled = false;
        snapshot.magneticWindowGap = 10;
        snapshot.magneticMonitorGap = 10;

        MonitorInfo mon;
        mon.id = 0;
        mon.name = "eDP-1";
        mon.pixelWidth = 3456;
        mon.pixelHeight = 2234;
        mon.scale = 2.0;
        mon.reservedTop = 32;
        mon.activeWorkspaceId = 1;
        mon.focused = true;
        snapshot.monitors = {mon};

        WindowInfo w1;
        w1.address = "0xaaa1";
        w1.title = "Terminal";
        w1.windowClass = "foot";
        w1.x = 200;
        w1.y = 140;
        w1.width = 900;
        w1.height = 600;
        w1.monitorId = 0;
        w1.workspaceId = 1;
        w1.workspaceName = "1";
        w1.floating = true;
        w1.hasTitlebar = true;
        w1.focusHistoryId = 1;

        WindowInfo w2;
        w2.address = "0xaaa2";
        w2.title = "Editor";
        w2.windowClass = "plain";
        w2.x = 300;
        w2.y = 200;
        w2.width = 800;
        w2.height = 500;
        w2.monitorId = 0;
        w2.workspaceId = 1;
        w2.workspaceName = "1";
        w2.floating = false;
        w2.hasTitlebar = true;
        w2.focusHistoryId = 2;

        WindowInfo w3;
        w3.address = "0xaaa3";
        w3.title = "Other Workspace";
        w3.windowClass = "folio";
        w3.x = 100;
        w3.y = 100;
        w3.width = 700;
        w3.height = 500;
        w3.monitorId = 0;
        w3.workspaceId = 2;
        w3.workspaceName = "2";
        w3.floating = true;
        w3.hasTitlebar = true;
        w3.focusHistoryId = 3;

        WindowInfo self;
        self.address = "0xself";
        self.title = "Winsnap";
        self.windowClass = "winsnap";
        self.workspaceId = 1;
        self.workspaceName = "1";
        self.floating = true;
        self.focusHistoryId = 0;

        snapshot.windows = {self, w1, w2, w3};
        snapshot.activeWindowAddress = w1.address;
    }

    void refresh() override {
        ++refreshCalls;
        emit snapshotReady(snapshot);
    }

    void snapWindow(const QString &address, const SnapRect &rect, bool wasFloating, int fullscreenMode) override {
        snapCalls.append(SnapCall{address, rect, wasFloating, fullscreenMode});
        for (WindowInfo &w : snapshot.windows) {
            if (w.address == address) {
                w.x = rect.x;
                w.y = rect.y;
                w.width = rect.width;
                w.height = rect.height;
                w.floating = true;
                w.fullscreen = 0;
                break;
            }
        }
        emit commandFinished(true, {});
    }

    void setMagneticSnap(bool enabled, int gap) override {
        ++magneticCalls;
        snapshot.magneticSnapEnabled = enabled;
        snapshot.magneticWindowGap = gap;
        snapshot.magneticMonitorGap = gap;
        emit commandFinished(true, {});
    }

    void focusWindow(const QString &address) override { lastFocused = address; }

    HyprSnapshot fetchSnapshotSync() override { return snapshot; }

    bool snapWindowSync(const QString &address, const SnapRect &rect, bool wasFloating, int fullscreenMode,
                        QString *error) override {
        if (failSnapSync) {
            if (error)
                *error = QStringLiteral("simulated failure");
            return false;
        }
        snapCalls.append(SnapCall{address, rect, wasFloating, fullscreenMode});
        for (WindowInfo &w : snapshot.windows) {
            if (w.address == address) {
                w.x = rect.x;
                w.y = rect.y;
                w.width = rect.width;
                w.height = rect.height;
                w.floating = true;
                w.fullscreen = 0;
                break;
            }
        }
        return true;
    }

    bool setMagneticSnapSync(bool enabled, int gap, QString *) override {
        ++magneticCalls;
        snapshot.magneticSnapEnabled = enabled;
        snapshot.magneticWindowGap = gap;
        snapshot.magneticMonitorGap = gap;
        return true;
    }

    HyprSnapshot snapshot;
    QVector<SnapCall> snapCalls;
    int refreshCalls = 0;
    int magneticCalls = 0;
    bool failSnapSync = false;
    QString lastFocused;
};

} // namespace

class WinsnapTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

    void snapLayoutMatchesOmarchyGeometry() {
        MonitorInfo mon;
        mon.pixelWidth = 3456;
        mon.pixelHeight = 2234;
        mon.scale = 2.0;
        mon.reservedTop = 32;
        const QRect usable = mon.usableArea();
        QCOMPARE(usable, QRect(0, 32, 1728, 1085));

        // Zero gap maximize with 2px border and 30px hyprbar matches live Hyprland to the pixel.
        const auto maxZero = SnapLayout::compute("maximize", usable, FrameMetrics{0, 2, 30}, true);
        QVERIFY(maxZero.has_value());
        QCOMPARE(maxZero->x, 2);
        QCOMPARE(maxZero->y, 64);
        QCOMPARE(maxZero->width, 1724);
        QCOMPARE(maxZero->height, 1051);

        // Halves with 10px gap align outer edges and keep exactly 10px between them.
        const auto left = SnapLayout::compute("left", usable, FrameMetrics{10, 2, 30}, true);
        const auto right = SnapLayout::compute("right", usable, FrameMetrics{10, 2, 30}, true);
        QVERIFY(left.has_value() && right.has_value());
        QCOMPARE(left->outerRect.left(), 10);
        QCOMPARE(right->outerRect.right(), usable.right() - 10);
        QCOMPARE(right->outerRect.left() - (left->outerRect.right() + 1), 10);
        QCOMPARE(left->outerRect.height(), right->outerRect.height());

        // Thirds partition the full width cleanly with consistent gaps.
        const auto t1 = SnapLayout::compute("left-third", usable, FrameMetrics{10, 2, 0}, false);
        const auto t2 = SnapLayout::compute("center-third", usable, FrameMetrics{10, 2, 0}, false);
        const auto t3 = SnapLayout::compute("right-third", usable, FrameMetrics{10, 2, 0}, false);
        QVERIFY(t1.has_value() && t2.has_value() && t3.has_value());
        QCOMPARE(t2->outerRect.left() - (t1->outerRect.right() + 1), 10);
        QCOMPARE(t3->outerRect.left() - (t2->outerRect.right() + 1), 10);
        QCOMPARE(t3->outerRect.right(), usable.right() - 10);

        // Portrait transform swaps width and height.
        mon.transform = 1;
        QCOMPARE(mon.logicalBounds(), QRect(0, 0, 1117, 1728));

        // Aliases and preview point mapping.
        QCOMPARE(SnapLayout::canonicalZoneId("TL"), QString("top-left"));
        QCOMPARE(SnapLayout::canonicalZoneId("max"), QString("maximize"));
        QCOMPARE(SnapLayout::zoneAtPoint(0.1, 0.1), QString("top-left"));
        QCOMPARE(SnapLayout::zoneAtPoint(0.9, 0.5), QString("right"));
        QCOMPARE(SnapLayout::zoneAtPoint(0.5, 0.5), QString("center"));
    }

    void dragEdgeHotzonesDetectEdgesAndCorners() {
        const QRect usable(0, 32, 1728, 1085);
        QCOMPARE(SnapLayout::dragEdgeZone(QPoint(860, 540), usable), QString());
        QCOMPARE(SnapLayout::dragEdgeZone(QPoint(10, 540), usable), QString("left"));
        QCOMPARE(SnapLayout::dragEdgeZone(QPoint(1720, 540), usable), QString("right"));
        // Pushing the pointer into the top bar maximizes, matching Windows Aero Snap.
        QCOMPARE(SnapLayout::dragEdgeZone(QPoint(860, 0), usable), QString("maximize"));
        QCOMPARE(SnapLayout::dragEdgeZone(QPoint(860, 40), usable), QString("maximize"));
        QCOMPARE(SnapLayout::dragEdgeZone(QPoint(860, 1110), usable), QString("bottom"));
        QCOMPARE(SnapLayout::dragEdgeZone(QPoint(10, 50), usable), QString("top-left"));
        QCOMPARE(SnapLayout::dragEdgeZone(QPoint(1720, 50), usable), QString("top-right"));
        QCOMPARE(SnapLayout::dragEdgeZone(QPoint(10, 1090), usable), QString("bottom-left"));
        QCOMPARE(SnapLayout::dragEdgeZone(QPoint(1720, 1090), usable), QString("bottom-right"));
    }

    void dragSnapControllerSnapsOnDropAndIgnoresResize() {
        MonitorInfo mon;
        mon.id = 0;
        mon.name = "eDP-1";
        mon.pixelWidth = 3456;
        mon.pixelHeight = 2234;
        mon.scale = 2.0;
        mon.reservedTop = 32;
        mon.focused = true;

        DragSnapController ctrl;
        ctrl.setLayoutContext({mon}, FrameMetrics{10, 2, 30});

        bool lastVisible = false;
        QString lastPreviewZone;
        QString snappedAddr, snappedZone;
        SnapRect snappedRect;
        WindowGeometry snappedBefore;
        bool snappedWasFloating = true;
        int snapCount = 0;

        connect(&ctrl, &DragSnapController::previewUpdated, this,
                [&](bool vis, const QString &, const QRect &, const QString &zone, const SnapRect &) {
                    lastVisible = vis;
                    lastPreviewZone = zone;
                });
        connect(&ctrl, &DragSnapController::snapRequested, this,
                [&](const QString &addr, const QString &zone, const SnapRect &rect, const WindowGeometry &before,
                    bool wasFloating, int) {
                    ++snapCount;
                    snappedAddr = addr;
                    snappedZone = zone;
                    snappedRect = rect;
                    snappedBefore = before;
                    snappedWasFloating = wasFloating;
                });

        auto makeSample = [](int wx, int wy, int ww, int wh, int cx, int cy, bool floating = true) {
            DragSample s;
            s.ok = true;
            s.hasWindow = true;
            s.window.address = "0x999";
            s.window.x = wx;
            s.window.y = wy;
            s.window.width = ww;
            s.window.height = wh;
            s.window.floating = floating;
            s.window.hasTitlebar = true;
            s.cursorPos = QPoint(cx, cy);
            return s;
        };

        // Resizing near an edge must never start a drag.
        ctrl.onMouseDown(makeSample(400, 300, 800, 600, 400, 300));
        ctrl.onSample(makeSample(300, 300, 900, 600, 10, 540));
        QVERIFY(!ctrl.isDragging());
        QVERIFY(!lastVisible);

        // Real drag to left edge -> preview Left Half -> drag up to corner -> Top Left -> release snaps!
        ctrl.onMouseDown(makeSample(400, 300, 800, 600, 500, 310));
        ctrl.onSample(makeSample(10, 520, 800, 600, 10, 530));
        QVERIFY(ctrl.isDragging());
        QVERIFY(lastVisible);
        QCOMPARE(lastPreviewZone, QString("left"));

        ctrl.onSample(makeSample(10, 60, 800, 600, 10, 70));
        QCOMPARE(lastPreviewZone, QString("top-left"));

        ctrl.onMouseUp(makeSample(10, 60, 800, 600, 10, 70));
        QVERIFY(!ctrl.isDragging());
        QVERIFY(!lastVisible);
        QCOMPARE(snapCount, 1);
        QCOMPARE(snappedAddr, QString("0x999"));
        QCOMPARE(snappedZone, QString("top-left"));
        QCOMPARE(snappedBefore.x, 400);
        QCOMPARE(snappedBefore.width, 800);
        QCOMPARE(snappedRect.x, 12);

        // Dragging to edge then back to center before releasing cancels the snap.
        ctrl.onMouseDown(makeSample(400, 300, 800, 600, 500, 310));
        ctrl.onSample(makeSample(1700, 520, 800, 600, 1720, 530));
        QCOMPARE(lastPreviewZone, QString("right"));
        ctrl.onSample(makeSample(600, 400, 800, 600, 700, 410));
        QVERIFY(!lastVisible);
        ctrl.onMouseUp(makeSample(600, 400, 800, 600, 700, 410));
        QCOMPARE(snapCount, 1);

        // Clamping at the right edge (e.g. hyprbars keepTitlebarReachable) must
        // NEVER false-fire mid-drag while pushing outward OR backing up while still clamped.
        ctrl.onMouseDown(makeSample(400, 300, 800, 600, 700, 310));
        // Drag freely toward right edge; grab offset is (300, 10).
        ctrl.onSample(makeSample(1200, 500, 800, 600, 1500, 510), 25);
        // Hit right edge: window.x clamped at 1400 while cursor pushes 1705 -> 1725 -> 1712.
        ctrl.onSample(makeSample(1400, 500, 800, 600, 1705, 510), 25);
        QCOMPARE(lastPreviewZone, QString("right"));
        ctrl.onSample(makeSample(1400, 500, 800, 600, 1720, 510), 25);
        ctrl.onSample(makeSample(1400, 500, 800, 600, 1727, 510), 25);
        ctrl.onSample(makeSample(1400, 500, 800, 600, 1712, 510), 25);
        QCOMPARE(snapCount, 1);
        QVERIFY(ctrl.isDragging());

        // Once released, moving the pointer inward past expectedWinPos (cursor.x - 300 < 1400 - 5)
        // proves the mouse button is up and commits the snap to Right Half cleanly in one tick.
        ctrl.onSample(makeSample(1400, 500, 800, 600, 1680, 510), 25);
        QCOMPARE(snapCount, 2);
        QCOMPARE(snappedZone, QString("right"));

        // Post-snap cooldown ignores the window's snap animation.
        ctrl.onSample(makeSample(871, 74, 800, 600, 1650, 510), 50);
        QVERIFY(!ctrl.isDragging());

        // Dragging a tiled window to the right edge via Hyprland's DragController
        // previews Right Half and converts it to floating (wasFloating == false) on release.
        // Polling samples arriving mid-drag with floating=false must NOT cancel it.
        ctrl.onDragMove(makeSample(12, 44, 1704, 1061, 1720, 510, false), true);
        QVERIFY(ctrl.isDragging());
        QVERIFY(lastVisible);
        QCOMPARE(lastPreviewZone, QString("right"));
        ctrl.onSample(makeSample(12, 44, 1704, 1061, 1720, 510, false), 25);
        QVERIFY(ctrl.isDragging());
        QVERIFY(lastVisible);
        QCOMPARE(lastPreviewZone, QString("right"));
        ctrl.onDragEnd(makeSample(12, 44, 1704, 1061, 1720, 510, false));
        QCOMPARE(snapCount, 3);
        QCOMPARE(snappedZone, QString("right"));
        QVERIFY(!snappedWasFloating);
    }

    void hyprSocketParsesBatchSample() {
        const QByteArray sample = R"(
        {"address":"0xabc","title":"Terminal","class":"foot","at":[120,200],"size":[900,600],
         "monitor":0,"workspace":{"id":1,"name":"1"},"floating":true,"fullscreen":0,
         "mapped":true,"hidden":false,"tags":["omarchy-titlebar*"]}


        {"x":420,"y":215}
        )";
        const DragSample parsed = HyprSocket::parseDragSample(sample, true);
        QVERIFY(parsed.ok);
        QVERIFY(parsed.hasWindow);
        QCOMPARE(parsed.window.address, QString("0xabc"));
        QVERIFY(parsed.window.hasTitlebar);
        QCOMPARE(parsed.cursorPos, QPoint(420, 215));
    }

    void settingsStorePersistsAtomically() {
        QTemporaryDir dir;
        const QString path = dir.filePath("settings.json");
        SettingsStore writer(path);
        writer.setGap(16);
        QCOMPARE(writer.gap(), 16);

        SettingsStore reader(path);
        QVERIFY(reader.hasCustomGap());
        QCOMPARE(reader.gap(), 16);
        // Unchanged reload reports false; deleting the file resets custom gap.
        QVERIFY(!reader.reload());
        QVERIFY(QFile::remove(path));
        QVERIFY(reader.reload());
        QVERIFY(!reader.hasCustomGap());
        QCOMPARE(reader.gap(), 10);
    }

    void hyprctlBatchParserHandlesMissingOptions() {
        const QByteArray sample = R"([
            {"id":0,"name":"eDP-1","width":3456,"height":2234,"x":0,"y":0,"scale":2.0,"transform":0,
             "reserved":[0,32,0,0],"focused":true,"activeWorkspace":{"id":4}}
        ]


        [
            {"address":"0x1234","title":"Notes","class":"plain","at":[20,80],"size":[800,600],
             "monitor":0,"workspace":{"id":4,"name":"4"},"floating":true,"fullscreen":0,
             "mapped":true,"hidden":false,"focusHistoryID":1,"tags":["omarchy-titlebar*"]}
        ]


        {"id":4,"name":"4"}


        {"address":"0x1234"}


        {"option":"general:gaps_out","css":"12 12 12 12"}


        {"option":"general:border_size","int":2}


        no such option


        {"option":"general:snap:enabled","bool":true}


        {"option":"general:snap:window_gap","int":14}
        )";

        const HyprSnapshot parsed = HyprctlClient::parseBatchOutput(sample);
        QVERIFY(parsed.available);
        QCOMPARE(parsed.monitors.size(), 1);
        QCOMPARE(parsed.monitors.first().usableArea(), QRect(0, 32, 1728, 1085));
        QCOMPARE(parsed.windows.size(), 1);
        QCOMPARE(parsed.windows.first().address, QString("0x1234"));
        QCOMPARE(parsed.activeWorkspaceId, 4);
        QCOMPARE(parsed.gapsOut, 12);
        QCOMPARE(parsed.borderSize, 2);
        QVERIFY(parsed.magneticSnapEnabled);
        QCOMPARE(parsed.magneticWindowGap, 14);
        QVERIFY(!parsed.hyprbarsEnabled);
    }

    void hyprctlClientReactsToEventSocket() {
        QTemporaryDir dir;
        QLocalServer events;
        QVERIFY(events.listen(dir.filePath("socket2.sock")));

        HyprctlClient client(nullptr, QStringLiteral("true"), events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hypr = events.nextPendingConnection();

        QSignalSpy spy(&client, &HyprClient::hyprlandEvent);
        hypr->write("openwindow>>1234,1,foot,Terminal\n");
        hypr->flush();
        QTRY_COMPARE(spy.count(), 1);
    }

    void undoStorePersistsAtomicallyAcrossReloads() {
        QTemporaryDir dir;
        const QString path = dir.filePath("undo.json");

        {
            UndoStore store(path);
            store.recordBeforeSnap("0x1", WindowGeometry{100, 120, 800, 600, true});
            QVERIFY(store.canUndo("0x1"));
            QVERIFY(!store.canRedo("0x1"));
        }

        UndoStore reloaded(path);
        QVERIFY(reloaded.canUndo("0x1"));
        const auto prev = reloaded.popUndo("0x1", WindowGeometry{12, 74, 845, 1031, true});
        QVERIFY(prev.has_value());
        QCOMPARE(prev->x, 100);
        QCOMPARE(prev->width, 800);
        QVERIFY(!reloaded.canUndo("0x1"));
        QVERIFY(reloaded.canRedo("0x1"));

        const auto redone = reloaded.popRedo("0x1", *prev);
        QVERIFY(redone.has_value());
        QCOMPARE(redone->x, 12);
        QCOMPARE(redone->width, 845);

        // Recording more than 64 windows evicts the oldest entry, never the newest.
        for (int i = 0; i < 70; ++i)
            reloaded.recordBeforeSnap(QStringLiteral("0x%1").arg(i + 100), WindowGeometry{i, i, 400, 300, true});
        QVERIFY(!reloaded.canUndo("0x1"));
        QVERIFY(!reloaded.canUndo("0x100"));
        QVERIFY(reloaded.canUndo("0x169"));
    }

    void backendReloadsExternalUndoHistory() {
        QTemporaryDir dir;
        const QString undoPath = dir.filePath("undo.json");
        FakeHyprClient fake;
        Backend backend(&fake, undoPath, nullptr, dir.filePath("settings.json"));
        backend.refresh();
        QVERIFY(!backend.canUndo());

        // Simulate the background daemon or CLI recording a snap externally.
        UndoStore external(undoPath);
        external.recordBeforeSnap("0xaaa1", WindowGeometry{111, 222, 777, 555, true});

        backend.refresh();
        QVERIFY(backend.canUndo());
        backend.undo();
        QCOMPARE(fake.snapCalls.size(), 1);
        QCOMPARE(fake.snapCalls.last().rect.x, 111);
        QCOMPARE(fake.snapCalls.last().rect.width, 777);
    }

    void backendSnapsUndoesAndTogglesMagneticSnap() {
        QTemporaryDir dir;
        FakeHyprClient fake;
        Backend backend(&fake, dir.filePath("undo.json"), nullptr, dir.filePath("settings.json"));
        backend.refresh();

        // Winsnap's own window and workspace 2 are excluded by default.
        QCOMPARE(backend.windows().size(), 2);
        QCOMPARE(backend.selectedWindow().value("address").toString(), QString("0xaaa1"));
        QVERIFY(!backend.canUndo());

        backend.snap("left");
        QCOMPARE(fake.snapCalls.size(), 1);
        QCOMPARE(fake.snapCalls.first().address, QString("0xaaa1"));
        QCOMPARE(backend.statusKey(), QString("snapped"));
        QCOMPARE(backend.statusZone(), QString("left"));
        QVERIFY(backend.canUndo());

        backend.undo();
        QCOMPARE(fake.snapCalls.size(), 2);
        QCOMPARE(fake.snapCalls.last().rect.x, 200);
        QCOMPARE(fake.snapCalls.last().rect.width, 900);
        QVERIFY(backend.canRedo());

        backend.toggleMagneticSnap();
        QCOMPARE(fake.magneticCalls, 1);
        QVERIFY(backend.magneticSnap());

        backend.toggleAllWorkspaces();
        QCOMPARE(backend.windows().size(), 3);
    }

    void cliSnapsRestoresAndReportsJson() {
        QTemporaryDir dir;
        const QString undoPath = dir.filePath("undo.json");
        const QString settingsPath = dir.filePath("settings.json");
        FakeHyprClient fake;

        // 1. Snap active window to right half.
        {
            QString outStr, errStr;
            QTextStream out(&outStr), err(&errStr);
            const int code = Cli::run({"snap", "right", "--json"}, fake, undoPath, out, err, settingsPath);
            QCOMPARE(code, 0);
            QVERIFY(errStr.isEmpty());
            const QJsonObject obj = QJsonDocument::fromJson(outStr.toUtf8()).object();
            QCOMPARE(obj.value("zone").toString(), QString("right"));
            QCOMPARE(obj.value("window").toString(), QString("0xaaa1"));
        }

        // 1b. Failed restore must not lose the persisted undo entry.
        {
            fake.failSnapSync = true;
            QString outStr, errStr;
            QTextStream out(&outStr), err(&errStr);
            const int code = Cli::run({"snap", "restore"}, fake, undoPath, out, err, settingsPath);
            QCOMPARE(code, 1);
            fake.failSnapSync = false;
            UndoStore check(undoPath);
            QVERIFY(check.canUndo("0xaaa1"));
        }

        // 2. Restore from persisted undo file.
        {
            QString outStr, errStr;
            QTextStream out(&outStr), err(&errStr);
            const int code = Cli::run({"snap", "restore", "--json"}, fake, undoPath, out, err, settingsPath);
            QCOMPARE(code, 0);
            const QJsonObject obj = QJsonDocument::fromJson(outStr.toUtf8()).object();
            QCOMPARE(obj.value("action").toString(), QString("restore"));
            QCOMPARE(obj.value("x").toInt(), 200);
            QCOMPARE(obj.value("width").toInt(), 900);
        }

        // 2b. Failed snap must not record a bogus undo entry.
        {
            fake.failSnapSync = true;
            QString outStr, errStr;
            QTextStream out(&outStr), err(&errStr);
            const int code = Cli::run({"snap", "left"}, fake, undoPath, out, err, settingsPath);
            QCOMPARE(code, 1);
            fake.failSnapSync = false;
            UndoStore check(undoPath);
            QVERIFY(!check.canUndo("0xaaa1"));
        }

        // 2c. Saved SettingsStore gap is respected by CLI zones when --gap is omitted.
        {
            SettingsStore settings(settingsPath);
            settings.setGap(20);
            QString outStr, errStr;
            QTextStream out(&outStr), err(&errStr);
            const int code = Cli::run({"zones", "--json"}, fake, undoPath, out, err, settingsPath);
            QCOMPARE(code, 0);
            const QJsonObject obj = QJsonDocument::fromJson(outStr.toUtf8()).object();
            QCOMPARE(obj.value("gap").toInt(), 20);
        }

        // 3. Magnetic status reports actual respectGaps from Hyprland snapshot.
        {
            fake.snapshot.magneticRespectGaps = false;
            QString outStr, errStr;
            QTextStream out(&outStr), err(&errStr);
            const int code = Cli::run({"magnetic", "status", "--json"}, fake, undoPath, out, err, settingsPath);
            QCOMPARE(code, 0);
            const QJsonObject obj = QJsonDocument::fromJson(outStr.toUtf8()).object();
            QCOMPARE(obj.value("respectGaps").toBool(), false);
        }

        // 3b. Toggle magnetic snap via CLI.
        {
            QString outStr, errStr;
            QTextStream out(&outStr), err(&errStr);
            const int code = Cli::run({"magnetic", "on", "--gap", "14", "--json"}, fake, undoPath, out, err, settingsPath);
            QCOMPARE(code, 0);
            const QJsonObject obj = QJsonDocument::fromJson(outStr.toUtf8()).object();
            QVERIFY(obj.value("enabled").toBool());
            QCOMPARE(obj.value("gap").toInt(), 14);
            QCOMPARE(obj.value("respectGaps").toBool(), true);
        }

        // 4. Unknown zone fails with exit code 1 and stderr message.
        {
            QString outStr, errStr;
            QTextStream out(&outStr), err(&errStr);
            const int code = Cli::run({"snap", "nowhere"}, fake, undoPath, out, err, settingsPath);
            QCOMPARE(code, 1);
            QVERIFY(errStr.contains("unknown zone"));
        }
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        // The fake Hyprland lives outside the theme directory, whose changes
        // the Theme also follows.
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        // Once on start, and once more when the event socket connects.
        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        // Events arrive in pieces; only a whole configreloaded line counts.
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        // Before the first pick there is no ~/.config/omarchy to watch.
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                   "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        // An untranslated counted string falls back to English, with English rules.
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void englishCatalogListsEveryString() {
        // en.json is what translators work from: every text the sources
        // translate is in it, as itself or, when counted, as its English
        // plural forms, and nothing else is.
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        // A catalog may lack a string (it shows in English meanwhile), but what
        // it has translates something in en.json, with the same placeholders,
        // and a counted string has every form its language uses.
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            // Some languages reach a form only at a million ("many" in French).
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    // A form other than "other" may say its number in words.
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void windowLoadsAndAnswersTheKeyboard() {
        // A temp language and theme, so the test never depends on the desktop's.
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        FakeHyprClient fake;
        Backend backend(&fake, dir.filePath("undo.json"), nullptr, dir.filePath("settings.json"));
        backend.refresh();

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        // The Snap button caption reads on the accent: black on fallback yellow.
        auto *button = item(window->contentItem(), "snapButton");
        QVERIFY(button);
        QCOMPARE(button->property("contentItem").value<QQuickItem *>()->property("color").value<QColor>(),
                 theme.accentForeground());

        // Press H to snap the first window to Left Half.
        QTest::keyClick(window, Qt::Key_H);
        QCOMPARE(fake.snapCalls.size(), 1);
        QCOMPARE(fake.snapCalls.last().address, QString("0xaaa1"));
        auto *status = item(window->contentItem(), "statusLabel");
        QVERIFY(status);
        QCOMPARE(status->property("text").toString(), QString("Snapped to Left Half"));

        // Move to second window and snap to Top Right with key 2.
        QTest::keyClick(window, Qt::Key_Down);
        QCOMPARE(backend.selectedIndex(), 1);
        QTest::keyClick(window, Qt::Key_2);
        QCOMPARE(fake.snapCalls.size(), 2);
        QCOMPARE(fake.snapCalls.last().address, QString("0xaaa2"));

        // Undo restores the second window's prior position.
        QTest::keyClick(window, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(fake.snapCalls.size(), 3);
        QCOMPARE(fake.snapCalls.last().rect.x, 300);

        // Toggle magnetic drag snap with G and background drag service with D.
        QTest::keyClick(window, Qt::Key_G);
        QVERIFY(backend.magneticSnap());
        auto *magneticSwitch = item(window->contentItem(), "magneticSwitch");
        QVERIFY(magneticSwitch);
        QVERIFY(magneticSwitch->property("checked").toBool());

        QTest::keyClick(window, Qt::Key_D);
        QVERIFY(backend.dragServiceRunning());
        auto *dragSwitch = item(window->contentItem(), "dragServiceSwitch");
        QVERIFY(dragSwitch);
        QVERIFY(dragSwitch->property("checked").toBool());

        // Open and close the keyboard shortcuts overlay.
        auto *help = window->findChild<QObject *>("help");
        QVERIFY(help);
        QTest::keyClick(window, '?');
        QTRY_VERIFY(help->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }
};

QTEST_MAIN(WinsnapTests)
#include "winsnap_tests.moc"
