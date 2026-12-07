#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>

#include "hyprclient.h"
#include "settingsstore.h"
#include "snaplayout.h"
#include "undostore.h"

class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList windows READ windows NOTIFY stateChanged)
    Q_PROPERTY(int selectedIndex READ selectedIndex WRITE setSelectedIndex NOTIFY selectionChanged)
    Q_PROPERTY(QVariantMap selectedWindow READ selectedWindow NOTIFY selectionChanged)
    Q_PROPERTY(QString previewZone READ previewZone WRITE setPreviewZone NOTIFY previewChanged)
    Q_PROPERTY(QVariantMap previewRect READ previewRect NOTIFY previewChanged)
    Q_PROPERTY(QVariantList zones READ zones CONSTANT)
    Q_PROPERTY(int gap READ gap WRITE setGap NOTIFY settingsChanged)
    Q_PROPERTY(bool magneticSnap READ magneticSnap NOTIFY settingsChanged)
    Q_PROPERTY(int magneticGap READ magneticGap NOTIFY settingsChanged)
    Q_PROPERTY(bool dragServiceRunning READ dragServiceRunning NOTIFY settingsChanged)
    Q_PROPERTY(bool allWorkspaces READ allWorkspaces WRITE setAllWorkspaces NOTIFY stateChanged)
    Q_PROPERTY(int activeWorkspaceId READ activeWorkspaceId NOTIFY stateChanged)
    Q_PROPERTY(QString monitorName READ monitorName NOTIFY selectionChanged)
    Q_PROPERTY(int monitorWidth READ monitorWidth NOTIFY selectionChanged)
    Q_PROPERTY(int monitorHeight READ monitorHeight NOTIFY selectionChanged)
    Q_PROPERTY(bool hyprlandAvailable READ hyprlandAvailable NOTIFY stateChanged)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY selectionChanged)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY selectionChanged)
    Q_PROPERTY(QString statusKey READ statusKey NOTIFY statusChanged)
    Q_PROPERTY(QString statusZone READ statusZone NOTIFY statusChanged)
    Q_PROPERTY(QString errorKey READ errorKey NOTIFY statusChanged)
    Q_PROPERTY(QString errorDetail READ errorDetail NOTIFY statusChanged)

public:
    explicit Backend(HyprClient *client = nullptr, const QString &undoFilePath = {}, QObject *parent = nullptr,
                     const QString &settingsFilePath = {});

    QVariantList windows() const { return m_visibleWindows; }
    int selectedIndex() const { return m_selectedIndex; }
    void setSelectedIndex(int index);
    QVariantMap selectedWindow() const;

    QString previewZone() const { return m_previewZone; }
    void setPreviewZone(const QString &zoneId);
    QVariantMap previewRect() const { return m_previewRect; }

    QVariantList zones() const { return m_zones; }

    int gap() const { return m_gap; }
    void setGap(int gap);
    bool magneticSnap() const { return m_magneticSnap; }
    int magneticGap() const { return m_magneticGap; }
    bool dragServiceRunning() const { return m_dragServiceRunning; }

    bool allWorkspaces() const { return m_allWorkspaces; }
    void setAllWorkspaces(bool all);
    int activeWorkspaceId() const { return m_snapshot.activeWorkspaceId; }

    QString monitorName() const;
    int monitorWidth() const;
    int monitorHeight() const;
    bool hyprlandAvailable() const { return m_snapshot.available; }

    bool canUndo() const;
    bool canRedo() const;

    QString statusKey() const { return m_statusKey; }
    QString statusZone() const { return m_statusZone; }
    QString errorKey() const { return m_errorKey; }
    QString errorDetail() const { return m_errorDetail; }

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void snap(const QString &zoneId);
    Q_INVOKABLE void snapPreviewZone();
    Q_INVOKABLE void snapAtPreviewPoint(double nx, double ny);
    Q_INVOKABLE void hoverPreviewPoint(double nx, double ny);
    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();
    Q_INVOKABLE void selectNextWindow();
    Q_INVOKABLE void selectPreviousWindow();
    Q_INVOKABLE void adjustGap(int delta);
    Q_INVOKABLE void toggleMagneticSnap();
    Q_INVOKABLE void setMagneticSnapEnabled(bool enabled);
    Q_INVOKABLE void adjustMagneticGap(int delta);
    Q_INVOKABLE void toggleDragService();
    Q_INVOKABLE void setDragServiceEnabled(bool enabled);
    Q_INVOKABLE void toggleAllWorkspaces();
    Q_INVOKABLE void focusSelectedWindow();

    void applySnapshot(const HyprSnapshot &snapshot);
    void loadDemoSnapshot();

signals:
    void stateChanged();
    void selectionChanged();
    void previewChanged();
    void settingsChanged();
    void statusChanged();

private:
    const WindowInfo *currentWindowInfo() const;
    MonitorInfo monitorForWindow(const WindowInfo *win) const;
    void rebuildVisibleWindows();
    void updatePreviewRect();
    void queryDragServiceStatus();
    void setStatus(const QString &key, const QString &zone = {});
    void setError(const QString &key, const QString &detail = {});
    void clearError();

    HyprClient *m_client = nullptr;
    bool m_externalClient = false;
    SettingsStore m_settings;
    UndoStore m_undo;
    HyprSnapshot m_snapshot;
    QVector<WindowInfo> m_filteredWindows;
    QVariantList m_visibleWindows;
    QVariantList m_zones;
    int m_selectedIndex = -1;
    QString m_selectedAddress;
    QString m_previewZone = QStringLiteral("left");
    QVariantMap m_previewRect;
    int m_gap = 10;
    bool m_gapInitialized = false;
    bool m_magneticSnap = false;
    int m_magneticGap = 10;
    bool m_dragServiceRunning = false;
    bool m_serviceCheckRunning = false;
    bool m_allWorkspaces = false;
    bool m_demoMode = false;
    QString m_statusKey;
    QString m_statusZone;
    QString m_errorKey;
    QString m_errorDetail;
};
