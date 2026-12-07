#include "settingsstore.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

QString SettingsStore::defaultFilePath() {
    const QString cfg = qEnvironmentVariable("XDG_CONFIG_HOME");
    const QString base = cfg.isEmpty() ? (QDir::homePath() + "/.config") : cfg;
    return base + "/winsnap/settings.json";
}

SettingsStore::SettingsStore(const QString &filePath, QObject *parent)
    : QObject(parent), m_filePath(filePath.isEmpty() ? defaultFilePath() : filePath) {
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, [this] {
        const bool diff = reload();
        armWatcher();
        if (diff)
            emit changed();
    });
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, [this] {
        const bool diff = reload();
        armWatcher();
        if (diff)
            emit changed();
    });
    reload();
    armWatcher();
}

void SettingsStore::armWatcher() {
    if (!m_watcher.files().isEmpty())
        m_watcher.removePaths(m_watcher.files());
    if (!m_watcher.directories().isEmpty())
        m_watcher.removePaths(m_watcher.directories());

    const QFileInfo info(m_filePath);
    if (info.exists())
        m_watcher.addPath(m_filePath);

    QDir dir = info.absoluteDir();
    while (!dir.exists() && dir.cdUp()) {
    }
    if (dir.exists())
        m_watcher.addPath(dir.absolutePath());
}

bool SettingsStore::reload() {
    int nextGap = 10;
    bool nextHasCustomGap = false;
    int nextEdgeMargin = 24;
    int nextCornerSize = 110;

    QFile file(m_filePath);
    if (file.exists()) {
        if (!file.open(QIODevice::ReadOnly))
            return false;
        const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
        if (!doc.isObject())
            return false;

        const QJsonObject obj = doc.object();
        if (obj.contains("gap")) {
            nextGap = qBound(0, obj.value("gap").toInt(nextGap), 48);
            nextHasCustomGap = true;
        }
        if (obj.contains("edgeMargin"))
            nextEdgeMargin = qBound(8, obj.value("edgeMargin").toInt(nextEdgeMargin), 64);
        if (obj.contains("cornerSize"))
            nextCornerSize = qBound(48, obj.value("cornerSize").toInt(nextCornerSize), 240);
    }

    const bool diff = (nextGap != m_gap) || (nextHasCustomGap != m_hasCustomGap)
                      || (nextEdgeMargin != m_edgeMargin) || (nextCornerSize != m_cornerSize);
    m_gap = nextGap;
    m_hasCustomGap = nextHasCustomGap;
    m_edgeMargin = nextEdgeMargin;
    m_cornerSize = nextCornerSize;
    return diff;
}

bool SettingsStore::save() const {
    const QFileInfo info(m_filePath);
    if (!QDir().mkpath(info.absolutePath()))
        return false;

    QJsonObject obj{
        {"edgeMargin", m_edgeMargin},
        {"cornerSize", m_cornerSize},
    };
    if (m_hasCustomGap)
        obj.insert("gap", m_gap);

    QSaveFile file(m_filePath);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    const QByteArray payload = QJsonDocument(obj).toJson(QJsonDocument::Indented);
    if (file.write(payload) != payload.size())
        return false;
    return file.commit();
}

void SettingsStore::setGap(int gap) {
    const int clamped = qBound(0, gap, 48);
    if (m_hasCustomGap && clamped == m_gap)
        return;
    m_gap = clamped;
    m_hasCustomGap = true;
    save();
    armWatcher();
    emit changed();
}
