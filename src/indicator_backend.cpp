#include "indicator_backend.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QHash>
#include <QPoint>
#include <QStandardPaths>
#include <algorithm>

namespace {

constexpr int kEdgeMargin = 8;

const Hypr::MonitorInfo *findFocusedMonitor(const Hypr::Snapshot &snap) {
    for (const Hypr::MonitorInfo &m : snap.monitors) {
        if (!m.disabled && m.focused)
            return &m;
    }
    for (const Hypr::MonitorInfo &m : snap.monitors) {
        if (!m.disabled)
            return &m;
    }
    return nullptr;
}

QPoint clampToMonitor(const Hypr::MonitorInfo &m, int desiredX, int desiredY, int pillW, int pillH) {
    const int logW = m.logicalWidth();
    const int logH = m.logicalHeight();
    const int minX = m.reservedLeft + kEdgeMargin;
    const int maxX = std::max(minX, logW - m.reservedRight - pillW - kEdgeMargin);
    const int minY = m.reservedTop + kEdgeMargin;
    const int maxY = std::max(minY, logH - m.reservedBottom - pillH - kEdgeMargin);
    return {std::clamp(desiredX, minX, maxX), std::clamp(desiredY, minY, maxY)};
}

QPoint dockTopCenter(const Hypr::MonitorInfo &m, int pillW, int pillH) {
    const int usableW = std::max(1, m.logicalWidth() - m.reservedLeft - m.reservedRight);
    const int desiredX = m.reservedLeft + (usableW - pillW) / 2;
    const int desiredY = m.reservedTop + kEdgeMargin;
    return clampToMonitor(m, desiredX, desiredY, pillW, pillH);
}

bool isGeometryEvent(const QByteArray &name) {
    return name == "workspace" || name == "workspacev2" || name == "focusedmon" || name == "focusedmonv2"
        || name == "activewindow" || name == "activewindowv2" || name == "movewindow" || name == "movewindowv2"
        || name == "openwindow" || name == "closewindow" || name == "changefloatingmode" || name == "fullscreen"
        || name == "activespecial" || name == "activespecialv2" || name == "moveintogroup" || name == "moveoutofgroup"
        || name == "changegroupactive" || name == "monitoradded" || name == "monitorremoved"
        || name == "windowtitle" || name == "windowtitlev2";
}

} // namespace

IndicatorBackend::IndicatorBackend(QObject *parent) : QObject(parent) {
    m_eventReconnect.setSingleShot(true);
    m_eventReconnect.setInterval(1000);
    connect(&m_eventReconnect, &QTimer::timeout, this, &IndicatorBackend::connectEvents);

    m_geometryDebounce.setSingleShot(true);
    m_geometryDebounce.setInterval(30);
    connect(&m_geometryDebounce, &QTimer::timeout, this, &IndicatorBackend::refreshPlacement);

    m_geometryFallback.setInterval(500);
    connect(&m_geometryFallback, &QTimer::timeout, this, &IndicatorBackend::refreshPlacement);

    m_pwPollTimer.setInterval(m_pollIntervalMs);
    connect(&m_pwPollTimer, &QTimer::timeout, this, &IndicatorBackend::startPipewireCheck);

    m_pwTimeout.setSingleShot(true);
    m_pwTimeout.setInterval(2500);
    connect(&m_pwTimeout, &QTimer::timeout, this, [this]() {
        if (m_pwProcess.state() != QProcess::NotRunning)
            m_pwProcess.kill();
    });

    connect(&m_pwProcess, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this](int exitCode, QProcess::ExitStatus exitStatus) {
                m_pwTimeout.stop();
                if (exitStatus == QProcess::NormalExit && exitCode == 0)
                    handlePipewireResult(m_pwProcess.readAllStandardOutput());
            });
    connect(&m_pwProcess, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) { m_pwTimeout.stop(); });

    connect(&m_events, &QLocalSocket::readyRead, this, [this]() {
        m_eventBuffer.append(m_events.readAll());
        while (true) {
            const qsizetype nl = m_eventBuffer.indexOf('\n');
            if (nl < 0)
                break;
            const QByteArray line = m_eventBuffer.left(nl).trimmed();
            m_eventBuffer.remove(0, nl + 1);
            if (!line.isEmpty())
                handleEventLine(line);
        }
    });
    connect(&m_events, &QLocalSocket::disconnected, this, [this]() {
        if (!m_demoMode && !m_stopping)
            m_eventReconnect.start();
    });
    connect(&m_events, &QLocalSocket::errorOccurred, this, [this](QLocalSocket::LocalSocketError) {
        if (!m_demoMode && !m_stopping)
            m_eventReconnect.start();
    });
}

IndicatorBackend::~IndicatorBackend() {
    m_pwPollTimer.stop();
    m_geometryFallback.stop();
    m_geometryDebounce.stop();
    m_eventReconnect.stop();
    if (m_pwProcess.state() != QProcess::NotRunning) {
        m_pwProcess.kill();
        m_pwProcess.waitForFinished(300);
    }
    cleanupIfOwner();
}

IndicatorBackend::PillPlacement IndicatorBackend::computePillPlacement(const ShareSession::ActiveShare &share,
                                                                       const Hypr::Snapshot &snap, int pillWidth,
                                                                       int pillHeight) {
    PillPlacement out;
    out.liveTitle = share.label;

    const int w = std::max(80, pillWidth);
    const int h = std::max(24, pillHeight);

    const Hypr::MonitorInfo *focusedMon = findFocusedMonitor(snap);
    if (!focusedMon)
        return out;

    QHash<int, const Hypr::MonitorInfo *> monById;
    QHash<QString, const Hypr::MonitorInfo *> monByName;
    for (const Hypr::MonitorInfo &m : snap.monitors) {
        if (m.disabled)
            continue;
        monById.insert(m.id, &m);
        monByName.insert(m.name, &m);
    }

    if (share.type == QStringLiteral("window")) {
        const Hypr::ClientInfo *client = nullptr;
        if (share.windowAddress != 0) {
            for (const Hypr::ClientInfo &c : snap.clients) {
                if (c.address == share.windowAddress) {
                    client = &c;
                    break;
                }
            }
        }
        if (client) {
            if (!client->title.trimmed().isEmpty())
                out.liveTitle = client->title.trimmed();
            out.awayWorkspaceName = client->workspaceName;
            out.awayIsSpecialWorkspace = client->isSpecialWorkspace;
            const Hypr::MonitorInfo *clientMon = monById.value(client->monitorId, focusedMon);
            if (clientMon)
                out.awayMonitorName = clientMon->name;

            const bool wsShownOnClientMon = clientMon
                && (client->isSpecialWorkspace ? (clientMon->specialWorkspaceName == client->workspaceName)
                                               : (clientMon->activeWorkspaceName == client->workspaceName));
            const bool windowVisible = client->mapped && !client->hidden && client->visible && wsShownOnClientMon;

            if (windowVisible && clientMon) {
                out.isAway = false;
                out.monitorName = clientMon->name;
                const int localX = client->x - clientMon->x;
                const int localY = client->y - clientMon->y;
                const int desiredX = localX + (client->width - w) / 2;
                const int desiredY = localY + kEdgeMargin;
                const QPoint pt = clampToMonitor(*clientMon, desiredX, desiredY, w, h);
                out.x = pt.x();
                out.y = pt.y();
                return out;
            }

            // Shared window is hidden (switched workspace, hidden group tab, or closed special workspace).
            out.isAway = true;
            out.monitorName = focusedMon->name;
            const QPoint pt = dockTopCenter(*focusedMon, w, h);
            out.x = pt.x();
            out.y = pt.y();
            return out;
        }

        // Window not found in snapshot — dock on focused monitor.
        out.isAway = false;
        out.monitorName = focusedMon->name;
        const QPoint pt = dockTopCenter(*focusedMon, w, h);
        out.x = pt.x();
        out.y = pt.y();
        return out;
    }

    if (share.type == QStringLiteral("workspace")) {
        out.awayWorkspaceName = share.workspaceName;
        out.awayIsSpecialWorkspace = share.isSpecialWorkspace;
        const Hypr::MonitorInfo *wsMon = nullptr;
        for (const Hypr::MonitorInfo &m : snap.monitors) {
            if (m.disabled)
                continue;
            const bool activeHere = share.isSpecialWorkspace ? (m.specialWorkspaceName == share.workspaceName)
                                                             : (m.activeWorkspaceName == share.workspaceName);
            if (activeHere) {
                wsMon = &m;
                break;
            }
        }
        if (wsMon) {
            out.isAway = false;
            out.monitorName = wsMon->name;
            out.awayMonitorName = wsMon->name;
            const QPoint pt = dockTopCenter(*wsMon, w, h);
            out.x = pt.x();
            out.y = pt.y();
            return out;
        }

        out.isAway = true;
        out.monitorName = focusedMon->name;
        const QPoint pt = dockTopCenter(*focusedMon, w, h);
        out.x = pt.x();
        out.y = pt.y();
        return out;
    }

    if (share.type == QStringLiteral("region")) {
        const Hypr::MonitorInfo *regMon = monByName.value(share.monitorName, focusedMon);
        out.awayMonitorName = regMon ? regMon->name : share.monitorName;
        if (regMon && (regMon->focused || monByName.size() <= 1)) {
            out.isAway = false;
            out.monitorName = regMon->name;
            const int desiredX = share.regionX + (share.regionW - w) / 2;
            const int aboveY = share.regionY - h - kEdgeMargin;
            const int desiredY = (aboveY >= regMon->reservedTop + kEdgeMargin) ? aboveY : (share.regionY + kEdgeMargin);
            const QPoint pt = clampToMonitor(*regMon, desiredX, desiredY, w, h);
            out.x = pt.x();
            out.y = pt.y();
            return out;
        }
        out.isAway = true;
        out.monitorName = focusedMon->name;
        const QPoint pt = dockTopCenter(*focusedMon, w, h);
        out.x = pt.x();
        out.y = pt.y();
        return out;
    }

    // Screen share ("screen").
    const Hypr::MonitorInfo *shareMon = monByName.value(share.monitorName, focusedMon);
    out.awayMonitorName = shareMon ? shareMon->name : share.monitorName;
    if (shareMon && (shareMon->focused || monByName.size() <= 1)) {
        out.isAway = false;
        out.monitorName = shareMon->name;
        const QPoint pt = dockTopCenter(*shareMon, w, h);
        out.x = pt.x();
        out.y = pt.y();
        return out;
    }

    out.isAway = true;
    out.monitorName = focusedMon->name;
    const QPoint pt = dockTopCenter(*focusedMon, w, h);
    out.x = pt.x();
    out.y = pt.y();
    return out;
}

void IndicatorBackend::setHighlightColors(const QColor &primary, const QColor &secondary) {
    const QString p = primary.isValid() ? primary.name(QColor::HexRgb) : QStringLiteral("#ff3b30");
    const QString s = secondary.isValid() ? secondary.name(QColor::HexRgb) : QStringLiteral("#ff6259");
    if (m_primaryHighlightHex == p && m_secondaryHighlightHex == s)
        return;
    m_primaryHighlightHex = p;
    m_secondaryHighlightHex = s;
    emit highlightColorChanged();
    if (!m_demoMode && m_streamActive && m_share.isValid() && !m_stopping)
        applyHyprlandRules();
}

void IndicatorBackend::setPathsForTesting(const QString &statePath, const QString &hyprSocketPath,
                                          const QString &hyprEventSocketPath, const QString &pwDumpCmd,
                                          const QString &pwCliCmd) {
    m_statePath = statePath;
    m_hyprSocketPath = hyprSocketPath;
    m_hyprEventSocketPath = hyprEventSocketPath;
    m_pwDumpCmd = pwDumpCmd;
    m_pwCliCmd = pwCliCmd;
}

void IndicatorBackend::setPollIntervalMs(int ms) {
    m_pollIntervalMs = std::max(50, ms);
    m_startupPollIntervalMs = std::min(m_startupPollIntervalMs, m_pollIntervalMs);
    m_pwPollTimer.setInterval(m_streamActive ? m_pollIntervalMs : m_startupPollIntervalMs);
}

bool IndicatorBackend::startLive(const std::optional<ShareSession::ActiveShare> &explicitShare) {
    m_demoMode = false;
    m_stopping = false;
    m_cleanedUp = false;
    m_sawLiveStream = false;
    m_streamActive = false;
    m_sawPreviewStream = false;
    m_hadBrowserSharingBarAtStart = false;
    m_previewNodeIds.clear();
    m_consecutiveEmptyPolls = 0;
    m_emptySinceMs = 0;
    m_startedMonotonicMs = QDateTime::currentMSecsSinceEpoch();

    auto loaded = explicitShare.has_value() ? explicitShare : ShareSession::load(m_statePath);
    if (!loaded.has_value() || !loaded->isValid())
        return false;

    m_share = *loaded;
    m_share.indicatorPid = QCoreApplication::applicationPid();
    if (m_share.startedAtMs <= 0)
        m_share.startedAtMs = m_startedMonotonicMs;
    ShareSession::save(m_share, m_statePath);

    if (m_share.waitForBrowserConfirm) {
        const Hypr::Snapshot initialSnap = Hypr::queryLiveSnapshot(m_hyprSocketPath);
        m_hadBrowserSharingBarAtStart = Hypr::hasBrowserSharingIndicator(initialSnap);
    }

    m_liveTitle = m_share.label;
    emit shareChanged();
    emit streamActiveChanged();

    // Wait for PipeWire's `xdph-streaming-*` stream to actually start running before
    // focusing the target, applying the highlight border, and revealing the pill.
    connectEvents();
    m_pwPollTimer.setInterval(m_startupPollIntervalMs);
    m_pwPollTimer.start();
    startPipewireCheck();
    return true;
}

void IndicatorBackend::loadDemo(bool away) {
    m_demoMode = true;
    m_stopping = false;
    m_streamActive = true;
    m_share = ShareSession::ActiveShare{};
    m_share.type = QStringLiteral("window");
    m_share.label = QStringLiteral("Design Review — Roadmap Board");
    m_share.appLabel = QStringLiteral("Chromium");
    m_share.windowClass = QStringLiteral("chromium");
    m_share.windowAddress = 0x1001;
    m_share.workspaceName = QStringLiteral("1");
    m_share.monitorName = QStringLiteral("DP-3");
    m_liveTitle = m_share.label;
    m_isAway = away;
    m_awayWorkspaceName = QStringLiteral("1");
    m_awayIsSpecialWorkspace = false;
    m_awayMonitorName = QStringLiteral("DP-3");
    m_targetMonitorName = QStringLiteral("DP-3");
    m_pillX = 20;
    m_pillY = 36;
    emit shareChanged();
    emit streamActiveChanged();
    emit placementChanged();
}

void IndicatorBackend::cleanupIfOwner() {
    if (m_cleanedUp || m_demoMode || !m_share.isValid())
        return;
    m_cleanedUp = true;

    const auto current = ShareSession::load(m_statePath);
    const bool stillOwner = !current.has_value() || current->indicatorPid == 0
        || current->indicatorPid == QCoreApplication::applicationPid();
    if (!stillOwner)
        return;

    if (m_sawLiveStream) {
        Hypr::clearWindowHighlight(m_share.windowAddress, m_hyprSocketPath);
        Hypr::setIndicatorNoScreenShare(false, m_hyprSocketPath);
    }
    ShareSession::clear(m_statePath);
}

QString IndicatorBackend::displayLabel() const {
    if (m_share.type == QStringLiteral("window")) {
        if (!m_share.appLabel.isEmpty())
            return m_share.appLabel;
        if (!m_liveTitle.isEmpty())
            return m_liveTitle;
        return m_share.label;
    }
    if (!m_share.label.isEmpty())
        return m_share.label;
    if (!m_share.monitorName.isEmpty())
        return m_share.monitorName;
    return m_share.workspaceName;
}

void IndicatorBackend::setPillSize(int width, int height) {
    const int w = std::max(80, width);
    const int h = std::max(24, height);
    if (m_pillWidth == w && m_pillHeight == h)
        return;
    m_pillWidth = w;
    m_pillHeight = h;
    if (!m_demoMode && m_share.isValid())
        refreshPlacement();
}

void IndicatorBackend::jumpToShared() {
    if (m_demoMode) {
        if (m_isAway) {
            m_isAway = false;
            emit placementChanged();
        }
        return;
    }
    ShareSession::focusTarget(m_share, m_hyprSocketPath);
    m_geometryDebounce.start();
}

void IndicatorBackend::stopSharing() {
    if (m_stopping)
        return;
    m_stopping = true;
    emit stoppingChanged();

    if (m_demoMode) {
        emit finished();
        return;
    }

    m_pwPollTimer.stop();
    m_geometryFallback.stop();
    m_geometryDebounce.stop();
    m_eventReconnect.stop();
    if (m_pwProcess.state() != QProcess::NotRunning) {
        m_pwProcess.kill();
        m_pwProcess.waitForFinished(300);
    }

    m_cleanedUp = true;
    ShareSession::stopActiveShares(m_statePath, m_hyprSocketPath, m_pwDumpCmd, m_pwCliCmd);
    emit finished();
}

void IndicatorBackend::toggleDemoAway() {
    if (!m_demoMode)
        return;
    m_isAway = !m_isAway;
    emit placementChanged();
}

void IndicatorBackend::connectEvents() {
    if (m_demoMode || m_stopping)
        return;
    const QString path = m_hyprEventSocketPath.isEmpty() ? Hypr::defaultEventSocketPath() : m_hyprEventSocketPath;
    if (path.isEmpty()) {
        m_eventReconnect.start();
        return;
    }
    if (m_events.state() != QLocalSocket::UnconnectedState)
        m_events.abort();
    m_eventBuffer.clear();
    m_events.connectToServer(path);
}

void IndicatorBackend::handleEventLine(const QByteArray &line) {
    const qsizetype sep = line.indexOf(">>");
    if (sep <= 0)
        return;
    const QByteArray name = line.left(sep);
    const QByteArray payload = line.mid(sep + 2);

    if (name == "configreloaded") {
        if (m_streamActive) {
            applyHyprlandRules();
            m_geometryDebounce.start();
        }
        return;
    }
    if (name == "screencast") {
        startPipewireCheck();
        return;
    }
    if (name == "openwindow" && !m_streamActive && m_share.waitForBrowserConfirm) {
        if (payload.toLower().contains("is sharing"))
            startPipewireCheck();
    }
    if (name == "closewindow" && m_share.type == QStringLiteral("window") && m_share.windowAddress != 0) {
        const quint64 closedAddr = Hypr::parseAddress(QString::fromUtf8(payload));
        if (closedAddr == m_share.windowAddress)
            startPipewireCheck();
    }
    if (m_streamActive && isGeometryEvent(name))
        m_geometryDebounce.start();
}

void IndicatorBackend::refreshPlacement() {
    if (m_demoMode || m_stopping || !m_share.isValid())
        return;

    const Hypr::Snapshot snap = Hypr::queryLiveSnapshot(m_hyprSocketPath);
    if (snap.monitors.isEmpty())
        return;

    const PillPlacement next = computePillPlacement(m_share, snap, m_pillWidth, m_pillHeight);
    const bool titleChanged = (m_liveTitle != next.liveTitle);
    const bool placeChanged = (m_targetMonitorName != next.monitorName || m_pillX != next.x || m_pillY != next.y
                               || m_isAway != next.isAway || m_awayWorkspaceName != next.awayWorkspaceName
                               || m_awayIsSpecialWorkspace != next.awayIsSpecialWorkspace
                               || m_awayMonitorName != next.awayMonitorName);
    m_liveTitle = next.liveTitle;
    m_targetMonitorName = next.monitorName;
    m_pillX = next.x;
    m_pillY = next.y;
    m_isAway = next.isAway;
    m_awayWorkspaceName = next.awayWorkspaceName;
    m_awayIsSpecialWorkspace = next.awayIsSpecialWorkspace;
    m_awayMonitorName = next.awayMonitorName;

    if (titleChanged)
        emit shareChanged();
    if (placeChanged)
        emit placementChanged();
}

void IndicatorBackend::applyHyprlandRules() {
    if (m_demoMode || !m_share.isValid())
        return;
    Hypr::setIndicatorNoScreenShare(true, m_hyprSocketPath);
    if (m_share.type == QStringLiteral("window") && m_share.windowAddress != 0) {
        Hypr::applyWindowHighlight(m_share.windowAddress, m_primaryHighlightHex, m_secondaryHighlightHex,
                                   m_hyprSocketPath);
    }
}

void IndicatorBackend::activateLiveStream() {
    if (m_streamActive || m_stopping)
        return;
    m_sawLiveStream = true;
    m_streamActive = true;
    m_consecutiveEmptyPolls = 0;
    m_emptySinceMs = 0;

    applyHyprlandRules();
    if (m_share.autoFocus)
        ShareSession::focusTarget(m_share, m_hyprSocketPath);
    refreshPlacement();

    m_pwPollTimer.setInterval(m_pollIntervalMs);
    m_geometryFallback.start();
    emit streamActiveChanged();
}

void IndicatorBackend::startPipewireCheck() {
    if (m_demoMode || m_stopping || m_pwProcess.state() != QProcess::NotRunning)
        return;
    const QString exe = m_pwDumpCmd.isEmpty() ? QStandardPaths::findExecutable(QStringLiteral("pw-dump")) : m_pwDumpCmd;
    if (exe.isEmpty())
        return;
    m_pwTimeout.start();
    m_pwProcess.setStandardInputFile(QProcess::nullDevice());
    m_pwProcess.start(exe, {}, QIODeviceBase::ReadOnly);
}

void IndicatorBackend::handlePipewireResult(const QByteArray &stdoutBytes) {
    if (m_demoMode || m_stopping)
        return;
    const auto streams = ShareSession::parsePortalStreams(stdoutBytes);

    if (!m_streamActive) {
        QVector<quint32> runningIds;
        for (const ShareSession::PortalStream &s : streams) {
            if (s.state.isEmpty() || s.state == QStringLiteral("running") || s.state == QStringLiteral("idle"))
                runningIds.push_back(s.nodeId);
        }

        if (m_share.waitForBrowserConfirm) {
            if (!runningIds.isEmpty()) {
                m_emptySinceMs = 0;
                m_consecutiveEmptyPolls = 0;
                if (!m_sawPreviewStream) {
                    // First stream after picking in a Chromium browser is the preview
                    // thumbnail inside Chrome/Brave's own Share dialog. Record its node ID(s)
                    // and stay quiet so we don't steal focus before the user clicks Share.
                    m_sawPreviewStream = true;
                    for (quint32 id : runningIds)
                        m_previewNodeIds.insert(id);
                }

                bool confirmed = false;
                for (quint32 id : runningIds) {
                    if (!m_previewNodeIds.contains(id)) {
                        confirmed = true;
                        break;
                    }
                }
                if (!confirmed && !m_hadBrowserSharingBarAtStart) {
                    const Hypr::Snapshot snap = Hypr::queryLiveSnapshot(m_hyprSocketPath);
                    if (Hypr::hasBrowserSharingIndicator(snap))
                        confirmed = true;
                }
                if (confirmed) {
                    activateLiveStream();
                    return;
                }
                return;
            }

            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            if (m_sawPreviewStream) {
                if (m_emptySinceMs <= 0)
                    m_emptySinceMs = now;
                ++m_consecutiveEmptyPolls;
                if (m_consecutiveEmptyPolls >= 2 && (now - m_emptySinceMs) >= m_emptyGraceMs)
                    finishSession();
                return;
            }
            if ((now - m_startedMonotonicMs) >= m_gracePeriodMs)
                finishSession();
            return;
        }

        if (!runningIds.isEmpty()) {
            activateLiveStream();
            return;
        }
        const qint64 elapsed = QDateTime::currentMSecsSinceEpoch() - m_startedMonotonicMs;
        if (elapsed >= m_gracePeriodMs)
            finishSession();
        return;
    }

    if (!streams.isEmpty()) {
        // Chromium/Brave opens an initial portal session for its restore token,
        // tears it down, and immediately starts the real session. When the second
        // stream arrives after that brief gap, re-apply highlight and focus.
        const bool recoveredFromGap = (m_emptySinceMs > 0);
        m_consecutiveEmptyPolls = 0;
        m_emptySinceMs = 0;
        if (recoveredFromGap) {
            applyHyprlandRules();
            if (m_share.autoFocus)
                ShareSession::focusTarget(m_share, m_hyprSocketPath);
            refreshPlacement();
        }
        return;
    }

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (m_emptySinceMs <= 0)
        m_emptySinceMs = now;
    ++m_consecutiveEmptyPolls;
    if (m_consecutiveEmptyPolls >= 2 && (now - m_emptySinceMs) >= m_emptyGraceMs)
        finishSession();
}

void IndicatorBackend::finishSession() {
    if (m_stopping)
        return;
    m_stopping = true;
    emit stoppingChanged();
    m_pwPollTimer.stop();
    m_geometryFallback.stop();
    m_geometryDebounce.stop();
    m_eventReconnect.stop();
    cleanupIfOwner();
    emit finished();
}
