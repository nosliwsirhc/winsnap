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
        reload();
        armWatcher();
        emit changed();
    });
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, [this] {
        reload();
        armWatcher();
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

void SettingsStore::reload() {
    QFile file(m_filePath);
    if (!file.open(QIODevice::ReadOnly))
        return;

    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isObject())
        return;

    const QJsonObject obj = doc.object();
    if (obj.contains("gap")) {
        m_gap = qBound(0, obj.value("gap").toInt(m_gap), 48);
        m_hasCustomGap = true;
    }
    if (obj.contains("edgeMargin"))
        m_edgeMargin = qBound(8, obj.value("edgeMargin").toInt(m_edgeMargin), 64);
    if (obj.contains("cornerSize"))
        m_cornerSize = qBound(48, obj.value("cornerSize").toInt(m_cornerSize), 240);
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
