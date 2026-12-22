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
    bool waitForBrowserConfirm = false;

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

// Default runtime state paths under `$XDG_RUNTIME_DIR/omashare/`.
QString defaultStatePath();
QString defaultLastStatePath();

// Atomically save, load, or clear the active share metadata file (and last-selected share).
bool save(const ActiveShare &share, const QString &statePath = {});
std::optional<ActiveShare> load(const QString &statePath = {});
bool clear(const QString &statePath = {});
bool saveLast(const ActiveShare &share, const QString &lastStatePath = {});
std::optional<ActiveShare> loadLast(const QString &lastStatePath = {});

// Parse `pw-dump` JSON output for active xdg-desktop-portal-hyprland streams (`xdph-streaming-*`).
QVector<PortalStream> parsePortalStreams(const QByteArray &pwDumpJson);

// Query live PipeWire nodes via `pw-dump` (injectable command path for tests).
QVector<PortalStream> queryActivePortalStreams(const QString &pwDumpCmd = {});

// Focus the shared window, workspace, or monitor in Hyprland.
bool focusTarget(const ActiveShare &share, const QString &hyprSocketPath = {});

// Check whether a PID belongs to a live `omashare` process.
bool isIndicatorProcessAlive(qint64 pid);

// Terminate an existing omashare indicator process (verified via `/proc/<pid>/cmdline`).
bool terminateIndicatorProcess(qint64 pid);

// Prepare `active.json` from `last.json` when a portal PipeWire stream is live
// (e.g. browser restore-token re-share) and no indicator process is already running.
// Returns true if the caller should spawn `omashare --indicator`.
bool prepareResumeForLiveStream(const QString &statePath = {}, const QString &lastStatePath = {},
                                const QString &hyprSocketPath = {}, const QString &pwDumpCmd = {});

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
