#include "backend.h"

#include <QDateTime>
#include <QHash>
#include <QSet>
#include <QStandardPaths>
#include <algorithm>
#include <cmath>

namespace {

QString prettyAppClass(const QString &windowClass) {
    QString s = windowClass.trimmed();
    if (s.isEmpty())
        return QStringLiteral("Window");
    const qsizetype dot = s.lastIndexOf('.');
    if (dot >= 0 && dot + 1 < s.size())
        s = s.mid(dot + 1);
    if (!s.isEmpty() && s[0].isLower())
        s[0] = s[0].toUpper();
    return s;
}

bool matchesWordFuzzy(const QString &needle, const QString &text) {
    if (needle.size() < 2)
        return false;
    // Match ordered characters within a single word starting at the word's first
    // letter (e.g. "obsdn" -> "obsidian", "ghst" -> "ghostty") so short queries
    // never match scattered letters across unrelated words.
    qsizetype i = 0;
    const qsizetype n = text.size();
    while (i < n) {
        while (i < n && !text[i].isLetterOrNumber())
            ++i;
        const qsizetype start = i;
        while (i < n && text[i].isLetterOrNumber())
            ++i;
        if (i - start < needle.size() || text[start] != needle[0])
            continue;
        qsizetype ni = 1;
        for (qsizetype wi = start + 1; wi < i && ni < needle.size(); ++wi) {
            if (text[wi] == needle[ni])
                ++ni;
        }
        if (ni == needle.size())
            return true;
    }
    return false;
}

bool matchesSearch(const Hypr::EnrichedWindow &w, const QStringList &tokens) {
    if (tokens.isEmpty())
        return true;

    const QString primary = (w.title + QLatin1Char(' ') + w.windowClass + QLatin1Char(' ') + prettyAppClass(w.windowClass)).toLower();
    QString haystack = primary + QLatin1Char(' ') + w.workspaceName.toLower() + QLatin1Char(' ') + w.monitorName.toLower();
    if (!w.workspaceName.isEmpty())
        haystack += QStringLiteral(" ws") + w.workspaceName.toLower() + QStringLiteral(" workspace ") + w.workspaceName.toLower();
    if (w.isSpecialWorkspace)
        haystack += QStringLiteral(" special scratchpad");
    if (w.isActiveWorkspace)
        haystack += QStringLiteral(" current active");
    if (w.isGrouped)
        haystack += QStringLiteral(" group grouped tab");
    if (w.isHiddenInGroup)
        haystack += QStringLiteral(" hidden inactive");

    for (const QString &token : tokens) {
        if (haystack.contains(token))
            continue;
        if (matchesWordFuzzy(token, primary))
            continue;
        return false;
    }
    return true;
}

} // namespace

Backend::Backend(std::shared_ptr<PreviewStore> previewStore, QObject *parent)
    : QObject(parent),
      m_previewStore(previewStore ? std::move(previewStore) : std::make_shared<PreviewStore>()),
      m_captureManager(new PreviewCaptureManager(m_previewStore, this)) {
    m_slurpLaunchTimer.setSingleShot(true);
    connect(&m_slurpLaunchTimer, &QTimer::timeout, this, &Backend::launchSlurpProcess);

    connect(m_captureManager, &PreviewCaptureManager::previewReady, this, [this](const QString &key) {
        ++m_previewRevision;
        m_readyPreviews.insert(key, m_previewRevision);
        emit previewsChanged();
    });

    connect(&m_slurpProcess, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this](int exitCode, QProcess::ExitStatus exitStatus) {
                m_regionBusy = false;
                if (exitStatus == QProcess::NormalExit && exitCode == 0) {
                    const QString out = QString::fromUtf8(m_slurpProcess.readAllStandardOutput());
                    QStringList knownOutputs;
                    knownOutputs.reserve(m_catalog.outputs.size());
                    for (const Hypr::EnrichedOutput &o : m_catalog.outputs)
                        knownOutputs.push_back(o.name);

                    const auto parsed = Xdph::parseSlurpRegion(out, knownOutputs);
                    if (parsed.has_value()) {
                        m_regionErrorKey.clear();
                        emit regionStateChanged();
                        Xdph::Selection sel;
                        sel.type = Xdph::SelectionType::Region;
                        sel.output = parsed->output;
                        sel.x = parsed->x;
                        sel.y = parsed->y;
                        sel.width = parsed->width;
                        sel.height = parsed->height;
                        commitSelection(sel);
                        return;
                    }
                    m_regionErrorKey = QStringLiteral("invalid");
                }
                emit regionStateChanged();
                emit restoreWindowAfterRegion();
            });

    connect(&m_slurpProcess, &QProcess::errorOccurred, this, [this](QProcess::ProcessError err) {
        if (!m_regionBusy || err != QProcess::FailedToStart)
            return;
        m_regionBusy = false;
        m_regionErrorKey = QStringLiteral("missing");
        emit regionStateChanged();
        emit restoreWindowAfterRegion();
    });
}

Backend::~Backend() {
    m_captureManager->cancel();
    if (m_slurpProcess.state() != QProcess::NotRunning) {
        m_slurpProcess.kill();
        m_slurpProcess.waitForFinished(500);
    }
}

void Backend::loadFromEnvironment(bool allowTokenByDefault, bool enablePreviewCapture, const QString &hyprSocketPath) {
    m_hyprSocketPath = hyprSocketPath;

    const bool hasPortalEnv = qEnvironmentVariableIsSet("XDPH_WINDOW_SHARING_LIST")
        || qEnvironmentVariableIsSet("XDPH_OUTPUT_SHARING_LIST")
        || qEnvironmentVariableIsSet("XDPH_WORKSPACE_SHARING_LIST_V3")
        || qEnvironmentVariableIsSet("XDPH_WORKSPACE_SHARING_LIST_V2")
        || qEnvironmentVariableIsSet("XDPH_WORKSPACE_SHARING_LIST");

    auto xdphWindows = Xdph::parseWindowList(qgetenv("XDPH_WINDOW_SHARING_LIST"));
    auto xdphOutputs = Xdph::parseOutputList(qgetenv("XDPH_OUTPUT_SHARING_LIST"));
    auto xdphWorkspaces = Xdph::parseBestWorkspaceList(qgetenv("XDPH_WORKSPACE_SHARING_LIST_V3"),
                                                       qgetenv("XDPH_WORKSPACE_SHARING_LIST_V2"),
                                                       qgetenv("XDPH_WORKSPACE_SHARING_LIST"));

    const Hypr::Snapshot hypr = Hypr::queryLiveSnapshot(m_hyprSocketPath);

    // Detect the focused window that opened the portal picker so we can:
    // 1. Wait for Chromium's own preview/Share dialog before jumping away.
    // 2. Return focus to the initiating window/workspace when Stop is clicked.
    m_callerIsChromium = false;
    m_callerWindowAddress = 0;
    m_callerWorkspaceName.clear();
    m_callerIsSpecialWorkspace = false;
    m_callerMonitorName.clear();
    m_callerPid = 0;
    m_hasCallerAnchor = false;
    m_callerCenterX = 0;
    m_callerCenterY = 0;
    m_monitorReservedLeft = 0;
    m_monitorReservedTop = 0;
    m_monitorReservedRight = 0;
    m_monitorReservedBottom = 0;
    const Hypr::ClientInfo *focusedClient = nullptr;
    for (const Hypr::ClientInfo &c : hypr.clients) {
        if (!c.mapped)
            continue;
        if (!focusedClient || c.focusHistoryId < focusedClient->focusHistoryId)
            focusedClient = &c;
    }
    const Hypr::MonitorInfo *targetMonitor = nullptr;
    if (focusedClient) {
        m_callerIsChromium = Hypr::isChromiumBrowserClass(focusedClient->windowClass)
            || Hypr::isChromiumBrowserClass(focusedClient->initialClass);
        m_callerWindowAddress = focusedClient->address;
        m_callerWorkspaceName = focusedClient->workspaceName;
        m_callerIsSpecialWorkspace = focusedClient->isSpecialWorkspace;
        m_callerPid = focusedClient->pid;
        for (const Hypr::MonitorInfo &m : hypr.monitors) {
            if (!m.disabled && m.id == focusedClient->monitorId) {
                m_callerMonitorName = m.name;
                targetMonitor = &m;
                break;
            }
        }
    }
    if (!targetMonitor) {
        for (const Hypr::MonitorInfo &m : hypr.monitors) {
            if (!m.disabled && m.focused) {
                targetMonitor = &m;
                break;
            }
        }
    }
    if (targetMonitor) {
        m_monitorReservedLeft = targetMonitor->reservedLeft;
        m_monitorReservedTop = targetMonitor->reservedTop;
        m_monitorReservedRight = targetMonitor->reservedRight;
        m_monitorReservedBottom = targetMonitor->reservedBottom;
    }
    if (focusedClient && focusedClient->width > 0 && focusedClient->height > 0) {
        const int monX = targetMonitor ? targetMonitor->x : 0;
        const int monY = targetMonitor ? targetMonitor->y : 0;
        m_callerCenterX = (focusedClient->x - monX) + focusedClient->width / 2;
        m_callerCenterY = (focusedClient->y - monY) + focusedClient->height / 2;
        m_hasCallerAnchor = true;
    }

    // When launched outside xdg-desktop-portal-hyprland (for example from the
    // app launcher or terminal), synthesize entries from live Hyprland state so
    // the user can inspect and test the picker interactively.
    if (!hasPortalEnv) {
        quint32 synthHandle = 1;
        for (const Hypr::ClientInfo &c : hypr.clients) {
            if (!c.mapped)
                continue;
            Xdph::WindowEntry w;
            w.handleLo = c.address != 0 ? static_cast<quint32>(c.address & 0xFFFFFFFFu) : synthHandle++;
            w.windowClass = !c.windowClass.isEmpty() ? c.windowClass : c.initialClass;
            w.title = c.title;
            w.windowAddress = c.address;
            xdphWindows.push_back(std::move(w));
        }
        quint64 synthWsId = 1;
        for (const Hypr::WorkspaceInfo &ws : hypr.workspaces) {
            Xdph::WorkspaceEntry entry;
            entry.trackerId = synthWsId++;
            entry.name = ws.name;
            if (!ws.monitorName.isEmpty())
                entry.outputs.push_back(ws.monitorName);
            xdphWorkspaces.push_back(std::move(entry));
        }
    }

    Hypr::Catalog catalog = Hypr::buildCatalog(xdphWindows, xdphOutputs, xdphWorkspaces, hypr);

    loadCatalog(catalog, allowTokenByDefault, false, enablePreviewCapture);
}

void Backend::loadCatalog(const Hypr::Catalog &catalog, bool allowTokenByDefault, bool isDemo, bool enablePreviewCapture) {
    m_captureManager->cancel();
    m_catalog = catalog;
    m_demoMode = isDemo;
    m_captureEnabled = enablePreviewCapture;
    m_allowRestoreToken = allowTokenByDefault;
    m_searchQuery.clear();
    m_workspaceFilter.clear();
    m_regionErrorKey.clear();
    m_selectionOutput.clear();
    m_lastCommittedShare = {};
    m_canceled = false;

    // Default to Windows tab when windows exist, else Screens.
    m_activeTab = m_catalog.windows.isEmpty() && !m_catalog.outputs.isEmpty() ? 1 : 0;
    m_selectedIndex = 0;

    if (!isDemo) {
        m_previewStore->clear();
        m_readyPreviews.clear();
        m_previewRevision = 0;
    }

    rebuildStaticModels();
    rebuildFilteredWindows();

    emit allowRestoreTokenChanged();
    emit activeTabChanged();
    emit selectedIndexChanged();
    emit catalogChanged();
    emit filterChanged();
    emit previewsChanged();

    if (m_captureEnabled && !m_demoMode)
        m_captureManager->startCapture(m_catalog);
}

void Backend::loadDemo(bool allowTokenByDefault, const QColor &background, const QColor &foreground,
                       const QColor &accent) {
    m_hasCallerAnchor = false;
    m_callerMonitorName.clear();
    m_monitorReservedLeft = 0;
    m_monitorReservedTop = 0;
    m_monitorReservedRight = 0;
    m_monitorReservedBottom = 0;
    Hypr::Catalog demo = Hypr::buildDemoCatalog();
    m_previewStore->clear();
    PreviewCaptureManager::populateDemoPreviews(*m_previewStore, demo, background, foreground, accent);

    m_readyPreviews.clear();
    m_previewRevision = 1;
    for (const Hypr::EnrichedWindow &w : demo.windows)
        m_readyPreviews.insert(w.previewKey, m_previewRevision);
    for (const Hypr::EnrichedOutput &o : demo.outputs)
        m_readyPreviews.insert(o.previewKey, m_previewRevision);
    for (const Hypr::EnrichedWorkspace &ws : demo.workspaces)
        m_readyPreviews.insert(ws.previewKey, m_previewRevision);

    loadCatalog(demo, allowTokenByDefault, true, false);
}

void Backend::setSlurpCommand(const QString &command, const QStringList &args) {
    m_slurpCommand = command;
    m_slurpArgs = args;
}

void Backend::setActiveTab(int tab) {
    const int clamped = std::clamp(tab, 0, 3);
    if (m_activeTab == clamped)
        return;
    m_activeTab = clamped;
    m_selectedIndex = 0;
    emit activeTabChanged();
    emit selectedIndexChanged();
}

void Backend::setSearchQuery(const QString &query) {
    if (m_searchQuery == query)
        return;
    m_searchQuery = query;
    m_selectedIndex = 0;
    rebuildFilteredWindows();
    emit filterChanged();
    emit selectedIndexChanged();
}

void Backend::setWorkspaceFilter(const QString &filter) {
    if (m_workspaceFilter == filter)
        return;
    m_workspaceFilter = filter;
    m_selectedIndex = 0;
    rebuildFilteredWindows();
    emit filterChanged();
    emit selectedIndexChanged();
}

void Backend::setAllowRestoreToken(bool allow) {
    if (m_allowRestoreToken == allow)
        return;
    m_allowRestoreToken = allow;
    emit allowRestoreTokenChanged();
}

void Backend::setSelectedIndex(int index) {
    const int count = currentTabItemCount();
    const int clamped = count <= 0 ? 0 : std::clamp(index, 0, count - 1);
    if (m_selectedIndex == clamped)
        return;
    m_selectedIndex = clamped;
    emit selectedIndexChanged();
}

void Backend::moveSelection(int delta) {
    const int count = currentTabItemCount();
    if (count <= 0)
        return;
    const int next = std::clamp(m_selectedIndex + delta, 0, count - 1);
    setSelectedIndex(next);
}

void Backend::activateSelected() {
    if (m_activeTab == 0) {
        if (m_selectedIndex >= 0 && m_selectedIndex < m_filteredWindows.size()) {
            const QVariantMap item = m_filteredWindows[m_selectedIndex].toMap();
            selectWindow(item.value(QStringLiteral("handleLo")).toUInt());
        }
    } else if (m_activeTab == 1) {
        if (m_selectedIndex >= 0 && m_selectedIndex < m_outputsModel.size()) {
            const QVariantMap item = m_outputsModel[m_selectedIndex].toMap();
            selectOutput(item.value(QStringLiteral("name")).toString());
        }
    } else if (m_activeTab == 2) {
        if (m_selectedIndex >= 0 && m_selectedIndex < m_workspacesModel.size()) {
            const QVariantMap item = m_workspacesModel[m_selectedIndex].toMap();
            selectWorkspace(item.value(QStringLiteral("trackerId")).toULongLong(),
                            item.value(QStringLiteral("name")).toString());
        }
    } else if (m_activeTab == 3) {
        startRegionSelection();
    }
}

void Backend::selectWindow(quint32 handleLo) {
    if (handleLo == 0)
        return;
    Xdph::Selection sel;
    sel.type = Xdph::SelectionType::Window;
    sel.windowHandleLo = handleLo;
    commitSelection(sel);
}

void Backend::selectOutput(const QString &outputName) {
    if (outputName.isEmpty())
        return;
    Xdph::Selection sel;
    sel.type = Xdph::SelectionType::Output;
    sel.output = outputName;
    commitSelection(sel);
}

void Backend::selectWorkspace(quint64 trackerId, const QString &workspaceName) {
    if (trackerId == 0 && workspaceName.isEmpty())
        return;
    Xdph::Selection sel;
    sel.type = Xdph::SelectionType::Workspace;
    sel.workspaceId = trackerId;
    sel.workspaceName = workspaceName;
    commitSelection(sel);
}

void Backend::selectWorkspaceByName(const QString &workspaceName) {
    for (const Hypr::EnrichedWorkspace &ws : m_catalog.workspaces) {
        if (ws.name == workspaceName) {
            selectWorkspace(ws.trackerId, ws.name);
            return;
        }
    }
}

void Backend::startRegionSelection() {
    if (m_regionBusy)
        return;

    const QString exe = m_slurpCommand.isEmpty() ? QStandardPaths::findExecutable(QStringLiteral("slurp")) : m_slurpCommand;
    if (exe.isEmpty()) {
        m_regionErrorKey = QStringLiteral("missing");
        emit regionStateChanged();
        return;
    }

    m_regionBusy = true;
    m_regionErrorKey.clear();
    emit regionStateChanged();
    emit hideWindowForRegion();

    if (m_regionDelayMs <= 0)
        launchSlurpProcess();
    else
        m_slurpLaunchTimer.start(m_regionDelayMs);
}

void Backend::launchSlurpProcess() {
    const QString exe = m_slurpCommand.isEmpty() ? QStandardPaths::findExecutable(QStringLiteral("slurp")) : m_slurpCommand;
    const QStringList args = m_slurpCommand.isEmpty() ? QStringList{QStringLiteral("-f"), QStringLiteral("%o %X %Y %W %H")}
                                                      : m_slurpArgs;
    // slurp reads stdin until EOF for predefined boxes whenever stdin is not a TTY;
    // leaving QProcess's default write pipe open hangs slurp before it ever opens its overlay.
    m_slurpProcess.setStandardInputFile(QProcess::nullDevice());
    m_slurpProcess.start(exe, args, QIODeviceBase::ReadOnly);
}

void Backend::cancel() {
    m_slurpLaunchTimer.stop();
    m_captureManager->cancel();
    if (!m_canceled) {
        m_canceled = true;
        emit canceledChanged();
    }
}

void Backend::refresh() {
    if (m_demoMode)
        return;
    loadFromEnvironment(m_allowRestoreToken, m_captureEnabled, m_hyprSocketPath);
}

int Backend::currentTabItemCount() const {
    switch (m_activeTab) {
    case 0:
        return static_cast<int>(m_filteredWindows.size());
    case 1:
        return static_cast<int>(m_outputsModel.size());
    case 2:
        return static_cast<int>(m_workspacesModel.size());
    default:
        return 0;
    }
}

void Backend::commitSelection(const Xdph::Selection &selection) {
    const QString formatted = Xdph::formatSelection(selection, m_allowRestoreToken);
    if (formatted.isEmpty())
        return;
    m_captureManager->cancel();

    ShareSession::ActiveShare share;
    share.startedAtMs = QDateTime::currentMSecsSinceEpoch();
    share.waitForBrowserConfirm = m_callerIsChromium;
    share.callerWindowAddress = m_callerWindowAddress;
    share.callerWorkspaceName = m_callerWorkspaceName;
    share.callerIsSpecialWorkspace = m_callerIsSpecialWorkspace;
    share.callerMonitorName = m_callerMonitorName;
    share.callerPid = m_callerPid;
    switch (selection.type) {
    case Xdph::SelectionType::None:
        break;
    case Xdph::SelectionType::Window:
        share.type = QStringLiteral("window");
        for (const Hypr::EnrichedWindow &w : m_catalog.windows) {
            if (w.handleLo == selection.windowHandleLo) {
                share.windowAddress = w.windowAddress;
                share.windowClass = w.windowClass;
                share.appLabel = prettyAppClass(w.windowClass);
                share.label = w.title.isEmpty() ? share.appLabel : w.title;
                share.workspaceName = w.workspaceName;
                share.isSpecialWorkspace = w.isSpecialWorkspace;
                share.monitorName = w.monitorName;
                break;
            }
        }
        break;
    case Xdph::SelectionType::Output:
        share.type = QStringLiteral("screen");
        share.monitorName = selection.output;
        share.label = selection.output;
        share.appLabel = selection.output;
        for (const Hypr::EnrichedOutput &o : m_catalog.outputs) {
            if (o.name == selection.output) {
                share.label = o.displayName.isEmpty() ? o.name : o.displayName;
                break;
            }
        }
        break;
    case Xdph::SelectionType::Workspace:
        share.type = QStringLiteral("workspace");
        share.workspaceName = selection.workspaceName;
        for (const Hypr::EnrichedWorkspace &ws : m_catalog.workspaces) {
            if ((selection.workspaceId != 0 && ws.trackerId == selection.workspaceId)
                || (!selection.workspaceName.isEmpty() && ws.name == selection.workspaceName)) {
                share.workspaceName = ws.name;
                share.isSpecialWorkspace = ws.isSpecial;
                share.label = Hypr::workspaceDisplayName(ws.name, ws.isSpecial);
                if (!ws.outputs.isEmpty())
                    share.monitorName = ws.outputs.first();
                break;
            }
        }
        if (share.label.isEmpty()) {
            share.isSpecialWorkspace = share.workspaceName.startsWith(QStringLiteral("special:"));
            share.label = Hypr::workspaceDisplayName(share.workspaceName, share.isSpecialWorkspace);
        }
        break;
    case Xdph::SelectionType::Region:
        share.type = QStringLiteral("region");
        share.monitorName = selection.output;
        share.regionX = selection.x;
        share.regionY = selection.y;
        share.regionW = selection.width;
        share.regionH = selection.height;
        share.label = QStringLiteral("%1 × %2").arg(selection.width).arg(selection.height);
        break;
    }

    m_lastCommittedShare = share;
    m_selectionOutput = formatted;
    emit selectionCommitted(formatted);
}

void Backend::rebuildStaticModels() {
    // Outputs model (with normalized spatial bounds for MonitorMap).
    m_outputsModel.clear();
    int minX = 0, minY = 0, maxX = 0, maxY = 0;
    bool boundsInit = false;
    for (const Hypr::EnrichedOutput &o : m_catalog.outputs) {
        if (!boundsInit) {
            minX = o.x;
            minY = o.y;
            maxX = o.x + o.width;
            maxY = o.y + o.height;
            boundsInit = true;
        } else {
            minX = std::min(minX, o.x);
            minY = std::min(minY, o.y);
            maxX = std::max(maxX, o.x + o.width);
            maxY = std::max(maxY, o.y + o.height);
        }
    }
    const double spanW = std::max(1, maxX - minX);
    const double spanH = std::max(1, maxY - minY);

    for (int i = 0; i < m_catalog.outputs.size(); ++i) {
        const Hypr::EnrichedOutput &o = m_catalog.outputs[i];
        QVariantMap map;
        map.insert(QStringLiteral("index"), i);
        map.insert(QStringLiteral("name"), o.name);
        map.insert(QStringLiteral("displayName"), o.displayName);
        map.insert(QStringLiteral("description"), o.description);
        map.insert(QStringLiteral("x"), o.x);
        map.insert(QStringLiteral("y"), o.y);
        map.insert(QStringLiteral("width"), o.width);
        map.insert(QStringLiteral("height"), o.height);
        map.insert(QStringLiteral("scale"), o.scale);
        map.insert(QStringLiteral("refreshRate"), static_cast<int>(std::lround(o.refreshRate)));
        map.insert(QStringLiteral("activeWorkspace"), o.activeWorkspaceName);
        map.insert(QStringLiteral("focused"), o.focused);
        map.insert(QStringLiteral("previewKey"), o.previewKey);
        map.insert(QStringLiteral("relX"), (o.x - minX) / spanW);
        map.insert(QStringLiteral("relY"), (o.y - minY) / spanH);
        map.insert(QStringLiteral("relW"), o.width / spanW);
        map.insert(QStringLiteral("relH"), o.height / spanH);
        map.insert(QStringLiteral("spanW"), spanW);
        map.insert(QStringLiteral("spanH"), spanH);
        map.insert(QStringLiteral("offsetX"), o.x - minX);
        map.insert(QStringLiteral("offsetY"), o.y - minY);
        m_outputsModel.push_back(map);
    }

    // Workspaces model.
    m_workspacesModel.clear();
    for (int i = 0; i < m_catalog.workspaces.size(); ++i) {
        const Hypr::EnrichedWorkspace &ws = m_catalog.workspaces[i];
        QVariantMap map;
        map.insert(QStringLiteral("index"), i);
        map.insert(QStringLiteral("trackerId"), QVariant::fromValue(ws.trackerId));
        map.insert(QStringLiteral("name"), ws.name);
        map.insert(QStringLiteral("displayName"), Hypr::workspaceDisplayName(ws.name, ws.isSpecial));
        map.insert(QStringLiteral("isSpecial"), ws.isSpecial);
        map.insert(QStringLiteral("isActive"), ws.isActive);
        map.insert(QStringLiteral("isOnFocusedMonitor"), ws.isOnFocusedMonitor);
        map.insert(QStringLiteral("outputs"), ws.outputs.join(QStringLiteral(", ")));
        map.insert(QStringLiteral("windowCount"), ws.windowCount);
        map.insert(QStringLiteral("windowSummaries"), ws.windowSummaries);
        map.insert(QStringLiteral("previewKey"), ws.previewKey);
        m_workspacesModel.push_back(map);
    }

    // Workspace filter chips for the Windows tab.
    m_workspaceFilters.clear();
    m_groupedWindowCount = 0;
    QVector<QString> wsOrder;
    QHash<QString, int> wsCounts;
    QHash<QString, bool> wsSpecial;
    QHash<QString, bool> wsActive;

    for (const Hypr::EnrichedWindow &w : m_catalog.windows) {
        if (w.isGrouped)
            ++m_groupedWindowCount;
        if (!w.workspaceName.isEmpty()) {
            if (!wsCounts.contains(w.workspaceName))
                wsOrder.push_back(w.workspaceName);
            wsCounts[w.workspaceName] += 1;
            wsSpecial[w.workspaceName] = w.isSpecialWorkspace;
            wsActive[w.workspaceName] = w.isActiveWorkspace;
        }
    }

    auto makeChip = [](const QString &id, const QString &kind, const QString &name, bool isSpecial, bool isActive, int count) {
        QVariantMap c;
        c.insert(QStringLiteral("id"), id);
        c.insert(QStringLiteral("kind"), kind);
        c.insert(QStringLiteral("name"), name);
        c.insert(QStringLiteral("displayName"), Hypr::workspaceDisplayName(name, isSpecial));
        c.insert(QStringLiteral("isSpecial"), isSpecial);
        c.insert(QStringLiteral("isActive"), isActive);
        c.insert(QStringLiteral("count"), count);
        return c;
    };

    m_workspaceFilters.push_back(makeChip(QString(), QStringLiteral("all"), QString(), false, false,
                                          static_cast<int>(m_catalog.windows.size())));
    if (wsOrder.size() > 1) {
        for (const QString &wsName : wsOrder) {
            m_workspaceFilters.push_back(makeChip(wsName, QStringLiteral("workspace"), wsName,
                                                  wsSpecial.value(wsName, false), wsActive.value(wsName, false),
                                                  wsCounts.value(wsName, 0)));
        }
    }
    if (m_groupedWindowCount > 0) {
        m_workspaceFilters.push_back(makeChip(QStringLiteral("__grouped__"), QStringLiteral("grouped"), QString(),
                                              false, false, m_groupedWindowCount));
    }
}

void Backend::rebuildFilteredWindows() {
    m_filteredWindows.clear();
    m_windowSections.clear();

    const QString trimmed = m_searchQuery.trimmed().toLower();
    const QStringList tokens = trimmed.isEmpty() ? QStringList{} : trimmed.split(QChar(' '), Qt::SkipEmptyParts);

    QSet<QString> shareableWorkspaces;
    for (const Hypr::EnrichedWorkspace &ws : m_catalog.workspaces)
        shareableWorkspaces.insert(ws.name);

    struct SectionBucket {
        QString key;
        QString workspaceName;
        QString displayName;
        QString monitorName;
        bool isActive = false;
        bool isSpecial = false;
        bool canShareWorkspace = false;
        QVariantList windows;
    };
    QVector<SectionBucket> sections;
    QHash<QString, int> sectionIndexByKey;

    int flatIndex = 0;
    for (const Hypr::EnrichedWindow &w : m_catalog.windows) {
        if (m_workspaceFilter == QStringLiteral("__current__")) {
            if (!w.isActiveWorkspace)
                continue;
        } else if (m_workspaceFilter == QStringLiteral("__grouped__")) {
            if (!w.isGrouped)
                continue;
        } else if (!m_workspaceFilter.isEmpty()) {
            if (w.workspaceName != m_workspaceFilter)
                continue;
        }

        if (!matchesSearch(w, tokens))
            continue;

        QVariantMap item;
        item.insert(QStringLiteral("flatIndex"), flatIndex++);
        item.insert(QStringLiteral("handleLo"), w.handleLo);
        item.insert(QStringLiteral("windowAddress"), QVariant::fromValue(w.windowAddress));
        item.insert(QStringLiteral("windowClass"), w.windowClass);
        item.insert(QStringLiteral("appLabel"), prettyAppClass(w.windowClass));
        item.insert(QStringLiteral("title"), w.title.isEmpty() ? prettyAppClass(w.windowClass) : w.title);
        item.insert(QStringLiteral("workspaceName"), w.workspaceName);
        item.insert(QStringLiteral("workspaceDisplayName"), Hypr::workspaceDisplayName(w.workspaceName, w.isSpecialWorkspace));
        item.insert(QStringLiteral("isSpecialWorkspace"), w.isSpecialWorkspace);
        item.insert(QStringLiteral("isActiveWorkspace"), w.isActiveWorkspace);
        item.insert(QStringLiteral("isOnFocusedMonitor"), w.isOnFocusedMonitor);
        item.insert(QStringLiteral("monitorName"), w.monitorName);
        item.insert(QStringLiteral("isGrouped"), w.isGrouped);
        item.insert(QStringLiteral("groupIndex"), w.groupIndex);
        item.insert(QStringLiteral("groupSize"), w.groupSize);
        item.insert(QStringLiteral("isHiddenInGroup"), w.isHiddenInGroup);
        item.insert(QStringLiteral("isFloating"), w.isFloating);
        item.insert(QStringLiteral("isFullscreen"), w.isFullscreen);
        item.insert(QStringLiteral("width"), w.width);
        item.insert(QStringLiteral("height"), w.height);
        item.insert(QStringLiteral("previewKey"), w.previewKey);
        m_filteredWindows.push_back(item);

        const QString secKey = w.workspaceName.isEmpty() ? QStringLiteral("__unknown__") : w.workspaceName;
        auto it = sectionIndexByKey.constFind(secKey);
        if (it == sectionIndexByKey.constEnd()) {
            SectionBucket bucket;
            bucket.key = secKey;
            bucket.workspaceName = w.workspaceName;
            bucket.displayName = Hypr::workspaceDisplayName(w.workspaceName, w.isSpecialWorkspace);
            bucket.monitorName = w.monitorName;
            bucket.isActive = w.isActiveWorkspace;
            bucket.isSpecial = w.isSpecialWorkspace;
            bucket.canShareWorkspace = shareableWorkspaces.contains(w.workspaceName);
            bucket.windows.push_back(item);
            sectionIndexByKey.insert(secKey, static_cast<int>(sections.size()));
            sections.push_back(std::move(bucket));
        } else {
            sections[*it].windows.push_back(item);
        }
    }

    for (const SectionBucket &sec : sections) {
        QVariantMap s;
        s.insert(QStringLiteral("key"), sec.key);
        s.insert(QStringLiteral("workspaceName"), sec.workspaceName);
        s.insert(QStringLiteral("displayName"), sec.displayName);
        s.insert(QStringLiteral("monitorName"), sec.monitorName);
        s.insert(QStringLiteral("isActive"), sec.isActive);
        s.insert(QStringLiteral("isSpecial"), sec.isSpecial);
        s.insert(QStringLiteral("canShareWorkspace"), sec.canShareWorkspace);
        s.insert(QStringLiteral("windowCount"), static_cast<int>(sec.windows.size()));
        s.insert(QStringLiteral("windows"), sec.windows);
        m_windowSections.push_back(s);
    }

    if (m_selectedIndex >= m_filteredWindows.size())
        m_selectedIndex = 0;
}
