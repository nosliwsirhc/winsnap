#pragma once

#include <QHash>
#include <QString>
#include <QVector>
#include <optional>

struct WindowGeometry {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    bool floating = true;
};

// Persists per-window undo/redo geometry so both GUI and CLI commands can
// restore a window to its pre-snap position and size.
class UndoStore {
public:
    explicit UndoStore(const QString &filePath = {});

    void reload();
    bool save() const;

    void recordBeforeSnap(const QString &address, const WindowGeometry &before);
    std::optional<WindowGeometry> peekUndo(const QString &address) const;
    std::optional<WindowGeometry> popUndo(const QString &address, const WindowGeometry &currentForRedo);
    std::optional<WindowGeometry> popRedo(const QString &address, const WindowGeometry &currentForUndo);

    bool canUndo(const QString &address) const;
    bool canRedo(const QString &address) const;

    QString filePath() const { return m_filePath; }

private:
    struct Stacks {
        QVector<WindowGeometry> undo;
        QVector<WindowGeometry> redo;
    };

    static QString defaultFilePath();
    void touch(const QString &address);
    void trim();

    QString m_filePath;
    QHash<QString, Stacks> m_entries;
    QStringList m_order;
};
