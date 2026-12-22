#pragma once

#include "hyprland_state.h"
#include "preview_capture.h"
#include "share_session.h"
#include "xdph.h"

#include <QColor>
#include <QObject>
#include <QProcess>
#include <QString>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <memory>

class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(int activeTab READ activeTab WRITE setActiveTab NOTIFY activeTabChanged)
    Q_PROPERTY(QString searchQuery READ searchQuery WRITE setSearchQuery NOTIFY filterChanged)
    Q_PROPERTY(QString workspaceFilter READ workspaceFilter WRITE setWorkspaceFilter NOTIFY filterChanged)
    Q_PROPERTY(bool allowRestoreToken READ allowRestoreToken WRITE setAllowRestoreToken NOTIFY allowRestoreTokenChanged)
    Q_PROPERTY(int selectedIndex READ selectedIndex WRITE setSelectedIndex NOTIFY selectedIndexChanged)

    Q_PROPERTY(QVariantList windowSections READ windowSections NOTIFY filterChanged)
    Q_PROPERTY(QVariantList filteredWindows READ filteredWindows NOTIFY filterChanged)
    Q_PROPERTY(QVariantList workspaceFilters READ workspaceFilters NOTIFY catalogChanged)
    Q_PROPERTY(int totalWindowCount READ totalWindowCount NOTIFY catalogChanged)
    Q_PROPERTY(int groupedWindowCount READ groupedWindowCount NOTIFY catalogChanged)

    Q_PROPERTY(QVariantList outputs READ outputs NOTIFY catalogChanged)
    Q_PROPERTY(QVariantList workspaces READ workspaces NOTIFY catalogChanged)
    Q_PROPERTY(bool hasWorkspaces READ hasWorkspaces NOTIFY catalogChanged)
    Q_PROPERTY(QString focusedMonitorName READ focusedMonitorName NOTIFY catalogChanged)
    Q_PROPERTY(QString activeWorkspaceName READ activeWorkspaceName NOTIFY catalogChanged)
    Q_PROPERTY(bool hasCallerAnchor READ hasCallerAnchor NOTIFY catalogChanged)
    Q_PROPERTY(int callerCenterX READ callerCenterX NOTIFY catalogChanged)
    Q_PROPERTY(int callerCenterY READ callerCenterY NOTIFY catalogChanged)
    Q_PROPERTY(int monitorReservedLeft READ monitorReservedLeft NOTIFY catalogChanged)
    Q_PROPERTY(int monitorReservedTop READ monitorReservedTop NOTIFY catalogChanged)
    Q_PROPERTY(int monitorReservedRight READ monitorReservedRight NOTIFY catalogChanged)
    Q_PROPERTY(int monitorReservedBottom READ monitorReservedBottom NOTIFY catalogChanged)

    Q_PROPERTY(QVariantMap readyPreviews READ readyPreviews NOTIFY previewsChanged)
    Q_PROPERTY(bool demoMode READ demoMode NOTIFY catalogChanged)
    Q_PROPERTY(bool layerShellMode READ layerShellMode CONSTANT)
    Q_PROPERTY(bool regionBusy READ regionBusy NOTIFY regionStateChanged)
    Q_PROPERTY(QString regionErrorKey READ regionErrorKey NOTIFY regionStateChanged)
    Q_PROPERTY(QString selectionOutput READ selectionOutput NOTIFY selectionCommitted)
    Q_PROPERTY(bool canceled READ canceled NOTIFY canceledChanged)

public:
    explicit Backend(std::shared_ptr<PreviewStore> previewStore = nullptr, QObject *parent = nullptr);
    ~Backend() override;

    // Load data from XDPH environment variables and the live Hyprland socket.
    void loadFromEnvironment(bool allowTokenByDefault, bool enablePreviewCapture = true,
                             const QString &hyprSocketPath = {});

    // Load pre-parsed data (used by tests and demo mode).
    void loadCatalog(const Hypr::Catalog &catalog, bool allowTokenByDefault, bool isDemo = false,
                     bool enablePreviewCapture = false);
    void loadDemo(bool allowTokenByDefault, const QColor &background, const QColor &foreground, const QColor &accent);

    // Override the slurp executable path for tests.
    void setSlurpCommand(const QString &command, const QStringList &args = {});
    void setRegionDelayMs(int delayMs) { m_regionDelayMs = delayMs; }
    void setLayerShellMode(bool enabled) { m_layerShellMode = enabled; }
    bool layerShellMode() const { return m_layerShellMode; }

    int activeTab() const { return m_activeTab; }
    void setActiveTab(int tab);

    QString searchQuery() const { return m_searchQuery; }
    void setSearchQuery(const QString &query);

    QString workspaceFilter() const { return m_workspaceFilter; }
    void setWorkspaceFilter(const QString &filter);

    bool allowRestoreToken() const { return m_allowRestoreToken; }
    void setAllowRestoreToken(bool allow);

    int selectedIndex() const { return m_selectedIndex; }
    void setSelectedIndex(int index);

    QVariantList windowSections() const { return m_windowSections; }
    QVariantList filteredWindows() const { return m_filteredWindows; }
    QVariantList workspaceFilters() const { return m_workspaceFilters; }
    int totalWindowCount() const { return static_cast<int>(m_catalog.windows.size()); }
    int groupedWindowCount() const { return m_groupedWindowCount; }

    QVariantList outputs() const { return m_outputsModel; }
    QVariantList workspaces() const { return m_workspacesModel; }
    bool hasWorkspaces() const { return !m_catalog.workspaces.isEmpty(); }
    QString focusedMonitorName() const { return !m_callerMonitorName.isEmpty() ? m_callerMonitorName : m_catalog.focusedMonitorName; }
    QString activeWorkspaceName() const { return m_catalog.activeWorkspaceName; }
    bool hasCallerAnchor() const { return m_hasCallerAnchor; }
    int callerCenterX() const { return m_callerCenterX; }
    int callerCenterY() const { return m_callerCenterY; }
    int monitorReservedLeft() const { return m_monitorReservedLeft; }
    int monitorReservedTop() const { return m_monitorReservedTop; }
    int monitorReservedRight() const { return m_monitorReservedRight; }
    int monitorReservedBottom() const { return m_monitorReservedBottom; }

    QVariantMap readyPreviews() const { return m_readyPreviews; }
    bool demoMode() const { return m_demoMode; }
    bool regionBusy() const { return m_regionBusy; }
    QString regionErrorKey() const { return m_regionErrorKey; }
    QString selectionOutput() const { return m_selectionOutput; }
    const ShareSession::ActiveShare &lastCommittedShare() const { return m_lastCommittedShare; }
    bool canceled() const { return m_canceled; }

    Q_INVOKABLE void moveSelection(int delta);
    Q_INVOKABLE void activateSelected();
    Q_INVOKABLE void selectWindow(quint32 handleLo);
    Q_INVOKABLE void selectOutput(const QString &outputName);
    Q_INVOKABLE void selectWorkspace(quint64 trackerId, const QString &workspaceName);
    Q_INVOKABLE void selectWorkspaceByName(const QString &workspaceName);
    Q_INVOKABLE void startRegionSelection();
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void refresh();

signals:
    void activeTabChanged();
    void filterChanged();
    void allowRestoreTokenChanged();
    void selectedIndexChanged();
    void catalogChanged();
    void previewsChanged();
    void regionStateChanged();
    void hideWindowForRegion();
    void restoreWindowAfterRegion();
    void selectionCommitted(const QString &selectionLine);
    void canceledChanged();

private:
    void rebuildStaticModels();
    void rebuildFilteredWindows();
    int currentTabItemCount() const;
    void commitSelection(const Xdph::Selection &selection);
    void launchSlurpProcess();

    std::shared_ptr<PreviewStore> m_previewStore;
    PreviewCaptureManager *m_captureManager = nullptr;

    Hypr::Catalog m_catalog;
    QString m_hyprSocketPath;
    bool m_captureEnabled = false;
    bool m_demoMode = false;
    bool m_layerShellMode = false;

    int m_activeTab = 0; // 0: Windows, 1: Screens, 2: Workspaces, 3: Region
    QString m_searchQuery;
    QString m_workspaceFilter; // "", "__current__", "__grouped__", or workspace name
    bool m_allowRestoreToken = false;
    int m_selectedIndex = 0;

    int m_groupedWindowCount = 0;
    QVariantList m_workspaceFilters;
    QVariantList m_windowSections;
    QVariantList m_filteredWindows;
    QVariantList m_outputsModel;
    QVariantList m_workspacesModel;

    int m_previewRevision = 0;
    QVariantMap m_readyPreviews;

    QString m_slurpCommand;
    QStringList m_slurpArgs;
    int m_regionDelayMs = 120;
    bool m_regionBusy = false;
    QString m_regionErrorKey;
    QProcess m_slurpProcess;
    QTimer m_slurpLaunchTimer;

    QString m_selectionOutput;
    ShareSession::ActiveShare m_lastCommittedShare;
    bool m_callerIsChromium = false;
    quint64 m_callerWindowAddress = 0;
    QString m_callerWorkspaceName;
    bool m_callerIsSpecialWorkspace = false;
    QString m_callerMonitorName;
    qint64 m_callerPid = 0;
    bool m_hasCallerAnchor = false;
    int m_callerCenterX = 0;
    int m_callerCenterY = 0;
    int m_monitorReservedLeft = 0;
    int m_monitorReservedTop = 0;
    int m_monitorReservedRight = 0;
    int m_monitorReservedBottom = 0;
    bool m_canceled = false;
};
