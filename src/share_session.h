#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QVector>
#include <QtTypes>
#include <optional>

namespace ShareSession {

struct ActiveShare {
    QString type; // "window", "screen", "workspace", "region"
    QString label;
    QString appLabel;
    QString windowClass;
    quint64 windowAddress = 0;
    QString workspaceName;
    bool isSpecialWorkspace = false;
    QString monitorName;
    int regionX = 0;
    int regionY = 0;
    int regionW = 0;
    int regionH = 0;
    qint64 startedAtMs = 0;
    qint64 indicatorPid = 0;
    bool autoFocus = true;

    bool isValid() const { return !type.isEmpty(); }
    QJsonObject toJson() const;
    static ActiveShare fromJson(const QJsonObject &obj);
};

struct PortalStream {
    quint32 nodeId = 0;
    QString nodeName;
    QString mediaName;
    QString state;
};

struct StopResult {
    int destroyedStreams = 0;
    bool clearedState = false;
    bool clearedHighlight = false;
};

// Default runtime state path: `$XDG_RUNTIME_DIR/omashare/active.json`.
QString defaultStatePath();

// Atomically save, load, or clear the active share metadata file.
bool save(const ActiveShare &share, const QString &statePath = {});
std::optional<ActiveShare> load(const QString &statePath = {});
bool clear(const QString &statePath = {});

// Parse `pw-dump` JSON output for active xdg-desktop-portal-hyprland streams (`xdph-streaming-*`).
QVector<PortalStream> parsePortalStreams(const QByteArray &pwDumpJson);

// Query live PipeWire nodes via `pw-dump` (injectable command path for tests).
QVector<PortalStream> queryActivePortalStreams(const QString &pwDumpCmd = {});

// Focus the shared window, workspace, or monitor in Hyprland.
bool focusTarget(const ActiveShare &share, const QString &hyprSocketPath = {});

// Terminate an existing omashare indicator process (verified via `/proc/<pid>/cmdline`).
bool terminateIndicatorProcess(qint64 pid);

// Spawn a fully detached process with stdin/stdout/stderr redirected to `/dev/null`
// and EVERY inherited file descriptor >= 3 closed (preventing non-CLOEXEC pipes
// leaked by Hyprutils::OS::CProcess::runSync in xdg-desktop-portal-hyprland from
// keeping the portal blocked after the picker exits).
bool spawnDetachedClean(const QString &program, const QStringList &args);

// Stop all active portal shares via `pw-cli destroy`, clear Hyprland highlight/rules,
// stop any running indicator process (other than self), and remove state file.
StopResult stopActiveShares(const QString &statePath = {}, const QString &hyprSocketPath = {},
                            const QString &pwDumpCmd = {}, const QString &pwCliCmd = {});

// Build a JSON status payload combining live PipeWire streams and saved share metadata.
QJsonObject buildStatusJson(const QString &statePath = {}, const QString &pwDumpCmd = {});

} // namespace ShareSession
