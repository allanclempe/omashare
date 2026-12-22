#pragma once

#include "xdph.h"

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QtTypes>

namespace Hypr {

struct MonitorInfo {
    int id = -1;
    QString name;
    QString description;
    QString make;
    QString model;
    int width = 0;
    int height = 0;
    int x = 0;
    int y = 0;
    double scale = 1.0;
    double refreshRate = 0.0;
    int transform = 0;
    QString activeWorkspaceName;
    QString specialWorkspaceName;
    bool focused = false;
    bool disabled = false;
    int reservedLeft = 0;
    int reservedTop = 0;
    int reservedRight = 0;
    int reservedBottom = 0;

    int logicalWidth() const;
    int logicalHeight() const;
};

struct WorkspaceInfo {
    int id = 0;
    bool hasNumericId = false;
    QString name;
    QString type; // "normal" or "special"
    QString monitorName;
    int monitorId = -1;
    int windowCount = 0;
};

struct ClientInfo {
    quint64 address = 0;
    QString windowClass;
    QString initialClass;
    QString title;
    QString workspaceName;
    int workspaceId = 0;
    bool hasWorkspaceId = false;
    bool isSpecialWorkspace = false;
    int monitorId = -1;
    bool mapped = true;
    bool hidden = false;
    bool visible = true;
    bool floating = false;
    bool fullscreen = false;
    int focusHistoryId = 999999;
    int width = 0;
    int height = 0;
    QVector<quint64> groupedAddresses;
    int x = 0;
    int y = 0;
    qint64 pid = 0;
    int openOrder = 0;
};

struct Snapshot {
    QVector<MonitorInfo> monitors;
    QVector<WorkspaceInfo> workspaces;
    QVector<ClientInfo> clients;
};

struct EnrichedWindow {
    quint32 handleLo = 0;
    quint64 windowAddress = 0;
    QString windowClass;
    QString title;
    QString workspaceName;
    int workspaceId = 0;
    bool hasWorkspaceId = false;
    bool isSpecialWorkspace = false;
    bool isActiveWorkspace = false;
    bool isOnFocusedMonitor = false;
    QString monitorName;
    bool isGrouped = false;
    int groupIndex = 0; // 1-based when grouped
    int groupSize = 0;
    quint64 groupId = 0; // address of first tab in group
    bool isHiddenInGroup = false;
    bool isFloating = false;
    bool isFullscreen = false;
    int focusHistoryId = 999999;
    int width = 0;
    int height = 0;
    int openOrder = 999999;
    QString previewKey;
};

struct EnrichedOutput {
    QString name;
    QString displayName;
    QString description;
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    double scale = 1.0;
    double refreshRate = 0.0;
    QString activeWorkspaceName;
    bool focused = false;
    QString previewKey;
};

struct EnrichedWorkspace {
    quint64 trackerId = 0;
    QString name;
    int numericId = 0;
    bool hasNumericId = false;
    bool isSpecial = false;
    bool isActive = false;
    bool isOnFocusedMonitor = false;
    QStringList outputs;
    int windowCount = 0;
    QStringList windowSummaries;
    QString previewKey;
};

struct Catalog {
    QVector<EnrichedWindow> windows;
    QVector<EnrichedOutput> outputs;
    QVector<EnrichedWorkspace> workspaces;
    QString focusedMonitorName;
    QString activeWorkspaceName;
};

// Parse a Hyprland hex address string ("0x557eed287460" or "557eed287460").
quint64 parseAddress(const QString &hex);

// Parse raw Hyprland JSON payloads (from `j/monitors`, `j/workspaces`, `j/clients`).
Snapshot parseSnapshot(const QByteArray &monitorsJson, const QByteArray &workspacesJson, const QByteArray &clientsJson);

// Query the running Hyprland instance via its Unix IPC socket (fast, non-spawning).
// Returns an empty Snapshot if Hyprland is not running or socketPath is empty/unreachable.
QString defaultSocketPath();
QString defaultEventSocketPath();
QByteArray sendCommand(const QByteArray &command, const QString &socketPath = {});
Snapshot queryLiveSnapshot(const QString &socketPath = {});

// Escape a string as a double-quoted Lua literal for `hyprctl eval`.
QString luaQuote(const QString &value);

// Format a 64-bit Hyprland window address as `"0x..."`.
QString formatAddress(quint64 address);

// Focus or close a window, workspace, or monitor via Hyprland 0.57+ Lua dispatchers.
bool focusWindow(quint64 address, const QString &socketPath = {});
bool closeWindow(quint64 address, const QString &socketPath = {});
bool focusWorkspace(const QString &name, bool isSpecial, const QString &socketPath = {});
bool focusMonitor(const QString &name, const QString &socketPath = {});

// Highlight (or clear highlight on) the currently shared window using a
// dedicated Hyprland tag (`omashare-active`) and dynamic Lua window rules.
bool applyWindowHighlight(quint64 address, const QString &activeHex = {}, const QString &secondaryHex = {},
                          const QString &socketPath = {});
bool clearWindowHighlight(quint64 address = 0, const QString &socketPath = {});

// True when a client belongs to a Chromium-based browser that shows its own
// preview/confirm dialog after the portal picker returns.
bool isChromiumBrowserClass(const QString &windowClass);

// True when a client is a browser's "… is sharing …" floating notification bar
// (Chromium's ScreenCaptureNotificationUIViews, whose close triggers Stop Sharing).
bool isBrowserSharingIndicatorClient(const ClientInfo &c);

// True when a browser's "… is sharing …" bar window is mapped in Hyprland.
bool hasBrowserSharingIndicator(const Snapshot &snap);

// Keep the floating `omashare-indicator` layer surface out of screen/region captures.
bool setIndicatorNoScreenShare(bool enabled, const QString &socketPath = {});

// Combine XDPH portal lists with Hyprland compositor metadata.
Catalog buildCatalog(const QVector<Xdph::WindowEntry> &xdphWindows,
                     const QVector<Xdph::OutputEntry> &xdphOutputs,
                     const QVector<Xdph::WorkspaceEntry> &xdphWorkspaces,
                     const Snapshot &hypr);

// Synthetic, zero-personal-data catalog for `--demo` and offscreen screenshots.
Catalog buildDemoCatalog();

// Pretty workspace label ("Workspace 3", "Special · scratchpad", etc.).
QString workspaceDisplayName(const QString &name, bool isSpecial);

} // namespace Hypr
