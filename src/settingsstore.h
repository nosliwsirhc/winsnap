#pragma once

#include <QFileSystemWatcher>
#include <QObject>
#include <QString>

// Shared user settings persisted atomically in ~/.config/winsnap/settings.json
// so changes in the Winsnap window immediately update the background daemon.
class SettingsStore : public QObject {
    Q_OBJECT

public:
    explicit SettingsStore(const QString &filePath = {}, QObject *parent = nullptr);

    int gap() const { return m_gap; }
    bool hasCustomGap() const { return m_hasCustomGap; }
    void setGap(int gap);

    int edgeMargin() const { return m_edgeMargin; }
    int cornerSize() const { return m_cornerSize; }

    bool reload();
    bool save() const;
    QString filePath() const { return m_filePath; }

signals:
    void changed();

private:
    static QString defaultFilePath();
    void armWatcher();

    QString m_filePath;
    QFileSystemWatcher m_watcher;
    int m_gap = 10;
    bool m_hasCustomGap = false;
    int m_edgeMargin = 24;
    int m_cornerSize = 110;
};
