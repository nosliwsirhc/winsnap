#include "undostore.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>

namespace {

constexpr int kMaxHistoryPerWindow = 16;
constexpr int kMaxTrackedWindows = 64;

QJsonObject toJson(const WindowGeometry &g) {
    return QJsonObject{
        {"x", g.x},
        {"y", g.y},
        {"width", g.width},
        {"height", g.height},
        {"floating", g.floating},
    };
}

std::optional<WindowGeometry> fromJson(const QJsonObject &obj) {
    if (!obj.contains("width") || !obj.contains("height"))
        return std::nullopt;
    WindowGeometry g;
    g.x = obj.value("x").toInt();
    g.y = obj.value("y").toInt();
    g.width = obj.value("width").toInt();
    g.height = obj.value("height").toInt();
    g.floating = obj.value("floating").toBool(true);
    if (g.width <= 0 || g.height <= 0)
        return std::nullopt;
    return g;
}

} // namespace

QString UndoStore::defaultFilePath() {
    const QString stateHome = qEnvironmentVariable("XDG_STATE_HOME");
    const QString base = stateHome.isEmpty() ? (QDir::homePath() + "/.local/state") : stateHome;
    return base + "/winsnap/undo.json";
}

UndoStore::UndoStore(const QString &filePath)
    : m_filePath(filePath.isEmpty() ? defaultFilePath() : filePath) {
    reload();
}

void UndoStore::reload() {
    m_entries.clear();
    m_order.clear();
    QFile file(m_filePath);
    if (!file.open(QIODevice::ReadOnly))
        return;

    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isObject())
        return;

    const QJsonObject root = doc.object();
    for (auto it = root.begin(); it != root.end(); ++it) {
        const QJsonObject winObj = it.value().toObject();
        Stacks stacks;
        for (const QJsonValue &val : winObj.value("undo").toArray()) {
            if (const auto g = fromJson(val.toObject()))
                stacks.undo.append(*g);
        }
        for (const QJsonValue &val : winObj.value("redo").toArray()) {
            if (const auto g = fromJson(val.toObject()))
                stacks.redo.append(*g);
        }
        if (!stacks.undo.isEmpty() || !stacks.redo.isEmpty()) {
            m_entries.insert(it.key(), stacks);
            m_order.append(it.key());
        }
    }
}

bool UndoStore::save() const {
    const QFileInfo info(m_filePath);
    if (!QDir().mkpath(info.absolutePath()))
        return false;

    QJsonObject root;
    for (auto it = m_entries.begin(); it != m_entries.end(); ++it) {
        if (it.value().undo.isEmpty() && it.value().redo.isEmpty())
            continue;
        QJsonArray undoArr;
        for (const WindowGeometry &g : it.value().undo)
            undoArr.append(toJson(g));
        QJsonArray redoArr;
        for (const WindowGeometry &g : it.value().redo)
            redoArr.append(toJson(g));
        root.insert(it.key(), QJsonObject{{"undo", undoArr}, {"redo", redoArr}});
    }

    QSaveFile file(m_filePath);
    // Refuse direct-write fallback so a read-only directory fails cleanly rather
    // than truncating the existing history in place.
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    const QByteArray payload = QJsonDocument(root).toJson(QJsonDocument::Compact);
    if (file.write(payload) != payload.size())
        return false;
    return file.commit();
}

void UndoStore::recordBeforeSnap(const QString &address, const WindowGeometry &before) {
    if (address.isEmpty() || before.width <= 0 || before.height <= 0)
        return;
    Stacks &stacks = m_entries[address];
    stacks.undo.append(before);
    while (stacks.undo.size() > kMaxHistoryPerWindow)
        stacks.undo.removeFirst();
    stacks.redo.clear();
    touch(address);
    trim();
    save();
}

std::optional<WindowGeometry> UndoStore::peekUndo(const QString &address) const {
    const auto it = m_entries.constFind(address);
    if (it == m_entries.constEnd() || it->undo.isEmpty())
        return std::nullopt;
    return it->undo.last();
}

std::optional<WindowGeometry> UndoStore::popUndo(const QString &address, const WindowGeometry &currentForRedo) {
    auto it = m_entries.find(address);
    if (it == m_entries.end() || it->undo.isEmpty())
        return std::nullopt;
    const WindowGeometry previous = it->undo.takeLast();
    if (currentForRedo.width > 0 && currentForRedo.height > 0) {
        it->redo.append(currentForRedo);
        while (it->redo.size() > kMaxHistoryPerWindow)
            it->redo.removeFirst();
    }
    touch(address);
    save();
    return previous;
}

std::optional<WindowGeometry> UndoStore::popRedo(const QString &address, const WindowGeometry &currentForUndo) {
    auto it = m_entries.find(address);
    if (it == m_entries.end() || it->redo.isEmpty())
        return std::nullopt;
    const WindowGeometry next = it->redo.takeLast();
    if (currentForUndo.width > 0 && currentForUndo.height > 0) {
        it->undo.append(currentForUndo);
        while (it->undo.size() > kMaxHistoryPerWindow)
            it->undo.removeFirst();
    }
    touch(address);
    save();
    return next;
}

bool UndoStore::canUndo(const QString &address) const {
    const auto it = m_entries.constFind(address);
    return it != m_entries.constEnd() && !it->undo.isEmpty();
}

bool UndoStore::canRedo(const QString &address) const {
    const auto it = m_entries.constFind(address);
    return it != m_entries.constEnd() && !it->redo.isEmpty();
}

void UndoStore::touch(const QString &address) {
    m_order.removeAll(address);
    m_order.append(address);
}

void UndoStore::trim() {
    while (m_entries.size() > kMaxTrackedWindows && !m_order.isEmpty()) {
        const QString oldest = m_order.takeFirst();
        m_entries.remove(oldest);
    }
}
