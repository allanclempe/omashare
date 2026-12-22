#include "hyprland_state.h"

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QSet>
#include <algorithm>
#include <cmath>

namespace Hypr {

namespace {

QByteArray querySocketCommand(const QString &socketPath, const QByteArray &command) {
    if (socketPath.isEmpty())
        return {};

    QLocalSocket socket;
    socket.connectToServer(socketPath, QIODevice::ReadWrite);
    if (!socket.waitForConnected(200))
        return {};

    socket.write(command);
    socket.flush();

    QByteArray response;
    while (socket.waitForReadyRead(250)) {
        response.append(socket.readAll());
    }
    response.append(socket.readAll());
    return response;
}

bool parseOptionalInt(const QString &text, int &out) {
    bool ok = false;
    const int value = text.toInt(&ok);
    if (!ok)
        return false;
    out = value;
    return true;
}

int workspaceSortBucket(const QString &wsName, bool isSpecial, bool isActive, bool isOnFocusedMonitor) {
    if (wsName.isEmpty())
        return 4;
    // Preserve Hyprland's natural workspace order: numbered/normal workspaces first
    // (1, 2, 3, ... matching the bar), followed by special workspaces, then unknown.
    (void)isActive;
    (void)isOnFocusedMonitor;
    if (!isSpecial)
        return 0;
    return 1;
}

QString shortOutputName(const MonitorInfo &mon) {
    if (!mon.model.trimmed().isEmpty())
        return mon.model.trimmed();
    if (!mon.description.trimmed().isEmpty())
        return mon.description.trimmed();
    return mon.name;
}

} // namespace

int MonitorInfo::logicalWidth() const {
    const bool rotated = (transform % 2) == 1;
    const int rawW = rotated ? height : width;
    const double s = scale > 0.0 ? scale : 1.0;
    return std::max(1, static_cast<int>(std::lround(rawW / s)));
}

int MonitorInfo::logicalHeight() const {
    const bool rotated = (transform % 2) == 1;
    const int rawH = rotated ? width : height;
    const double s = scale > 0.0 ? scale : 1.0;
    return std::max(1, static_cast<int>(std::lround(rawH / s)));
}

quint64 parseAddress(const QString &hex) {
    QString s = hex.trimmed();
    if (s.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive))
        s = s.mid(2);
    if (s.isEmpty())
        return 0;
    bool ok = false;
    const quint64 value = s.toULongLong(&ok, 16);
    return ok ? value : 0;
}

QString defaultSocketPath() {
    const QString sig = qEnvironmentVariable("HYPRLAND_INSTANCE_SIGNATURE");
    if (sig.isEmpty() || sig == QStringLiteral("0"))
        return {};
    const QString runtime = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (!runtime.isEmpty()) {
        const QString path = runtime + QStringLiteral("/hypr/") + sig + QStringLiteral("/.socket.sock");
        if (QFileInfo::exists(path))
            return path;
    }
    const QString legacy = QStringLiteral("/tmp/hypr/") + sig + QStringLiteral("/.socket.sock");
    return QFileInfo::exists(legacy) ? legacy : QString();
}

QString defaultEventSocketPath() {
    const QString sig = qEnvironmentVariable("HYPRLAND_INSTANCE_SIGNATURE");
    if (sig.isEmpty() || sig == QStringLiteral("0"))
        return {};
    const QString runtime = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (!runtime.isEmpty()) {
        const QString path = runtime + QStringLiteral("/hypr/") + sig + QStringLiteral("/.socket2.sock");
        if (QFileInfo::exists(path))
            return path;
    }
    const QString legacy = QStringLiteral("/tmp/hypr/") + sig + QStringLiteral("/.socket2.sock");
    return QFileInfo::exists(legacy) ? legacy : QString();
}

QByteArray sendCommand(const QByteArray &command, const QString &socketPath) {
    const QString path = socketPath.isEmpty() ? defaultSocketPath() : socketPath;
    if (path.isEmpty() || command.isEmpty())
        return {};
    return querySocketCommand(path, command);
}

QString luaQuote(const QString &value) {
    QString out;
    out.reserve(value.size() + 2);
    out += QLatin1Char('"');
    for (const QChar c : value) {
        if (c == QLatin1Char('\\'))
            out += QStringLiteral("\\\\");
        else if (c == QLatin1Char('"'))
            out += QStringLiteral("\\\"");
        else if (c == QLatin1Char('\n'))
            out += QStringLiteral("\\n");
        else if (c == QLatin1Char('\r'))
            out += QStringLiteral("\\r");
        else if (c.unicode() >= 0x20)
            out += c;
    }
    out += QLatin1Char('"');
    return out;
}

QString formatAddress(quint64 address) {
    return QStringLiteral("0x") + QString::number(address, 16);
}

bool focusWindow(quint64 address, const QString &socketPath) {
    if (address == 0)
        return false;
    const QString lua = QStringLiteral("eval hl.dispatch(hl.dsp.focus({ window = %1 }))")
                            .arg(luaQuote(QStringLiteral("address:") + formatAddress(address)));
    return sendCommand(lua.toUtf8(), socketPath).trimmed() == "ok";
}

bool closeWindow(quint64 address, const QString &socketPath) {
    if (address == 0)
        return false;
    const QString lua = QStringLiteral("eval hl.dispatch(hl.dsp.window.close({ window = %1 }))")
                            .arg(luaQuote(QStringLiteral("address:") + formatAddress(address)));
    return sendCommand(lua.toUtf8(), socketPath).trimmed() == "ok";
}

bool focusWorkspace(const QString &name, bool isSpecial, const QString &socketPath) {
    if (name.isEmpty())
        return false;
    if (isSpecial || name.startsWith(QStringLiteral("special:"))) {
        const QString shortName = name.startsWith(QStringLiteral("special:")) ? name.mid(8) : name;
        // Avoid toggling a special workspace closed if it is already visible on the focused monitor.
        const Snapshot snap = queryLiveSnapshot(socketPath);
        for (const MonitorInfo &m : snap.monitors) {
            if (m.focused && (m.specialWorkspaceName == name || m.specialWorkspaceName == QStringLiteral("special:") + shortName))
                return true;
        }
        const QString lua = QStringLiteral("eval hl.dispatch(hl.dsp.workspace.toggle_special(%1))").arg(luaQuote(shortName));
        return sendCommand(lua.toUtf8(), socketPath).trimmed() == "ok";
    }
    const QString lua = QStringLiteral("eval hl.dispatch(hl.dsp.focus({ workspace = %1 }))").arg(luaQuote(name));
    return sendCommand(lua.toUtf8(), socketPath).trimmed() == "ok";
}

bool focusMonitor(const QString &name, const QString &socketPath) {
    if (name.isEmpty())
        return false;
    const QString lua = QStringLiteral("eval hl.dispatch(hl.dsp.focus({ monitor = %1 }))").arg(luaQuote(name));
    return sendCommand(lua.toUtf8(), socketPath).trimmed() == "ok";
}

namespace {

QString toHyprRgba(const QString &hex, const QString &alphaHex, const QString &fallback) {
    QString clean = hex.trimmed();
    if (clean.startsWith(QLatin1Char('#')))
        clean = clean.mid(1);
    if (clean.size() == 6)
        return QStringLiteral("rgba(") + clean.toLower() + alphaHex + QLatin1Char(')');
    if (clean.size() == 8)
        return QStringLiteral("rgba(") + clean.toLower() + QLatin1Char(')');
    return fallback;
}

} // namespace

bool applyWindowHighlight(quint64 address, const QString &activeHex, const QString &secondaryHex,
                          const QString &socketPath) {
    if (address == 0)
        return false;

    const QString c1 = toHyprRgba(activeHex, QStringLiteral("ff"), QStringLiteral("rgba(ff4d6dff)"));
    const QString c2 = toHyprRgba(secondaryHex, QStringLiteral("ff"), QStringLiteral("rgba(a855f7ff)"));
    const QString c1Dim = toHyprRgba(activeHex, QStringLiteral("cc"), QStringLiteral("rgba(ff4d6dcc)"));
    const QString c2Dim = toHyprRgba(secondaryHex, QStringLiteral("cc"), QStringLiteral("rgba(a855f7cc)"));

    // Color-only rules (no border_size override): changing border_size on a tiled
    // window shrinks its inner surface by a few pixels mid-stream, which forces
    // xdg-desktop-portal-hyprland into DMA-BUF renegotiation / SHM fallback.
    const QString ruleActive = QStringLiteral(
                                   "eval hl.window_rule({ name = \"omashare-highlight-active\", "
                                   "match = { tag = \"omashare-active\", focus = true }, "
                                   "border_color = { colors = { %1, %2 }, angle = 45 }, "
                                   "enabled = true })")
                                   .arg(luaQuote(c1), luaQuote(c2));
    const QString ruleInactive = QStringLiteral(
                                     "eval hl.window_rule({ name = \"omashare-highlight-inactive\", "
                                     "match = { tag = \"omashare-active\", focus = false }, "
                                     "border_color = { colors = { %1, %2 }, angle = 45 }, "
                                     "enabled = true })")
                                     .arg(luaQuote(c1Dim), luaQuote(c2Dim));
    const QString tagCmd = QStringLiteral("eval hl.dispatch(hl.dsp.window.tag({ tag = \"+omashare-active\", window = %1 }))")
                               .arg(luaQuote(QStringLiteral("address:") + formatAddress(address)));

    const bool ok1 = sendCommand(ruleActive.toUtf8(), socketPath).trimmed() == "ok";
    const bool ok2 = sendCommand(ruleInactive.toUtf8(), socketPath).trimmed() == "ok";
    const bool ok3 = sendCommand(tagCmd.toUtf8(), socketPath).trimmed() == "ok";
    return ok1 && ok2 && ok3;
}

bool clearWindowHighlight(quint64 address, const QString &socketPath) {
    bool ok = true;
    ok = (sendCommand(QByteArrayLiteral("eval hl.window_rule({ name = \"omashare-highlight-active\", enabled = false })"),
                      socketPath)
              .trimmed()
          == "ok")
        && ok;
    ok = (sendCommand(
              QByteArrayLiteral("eval hl.window_rule({ name = \"omashare-highlight-inactive\", enabled = false })"),
              socketPath)
              .trimmed()
          == "ok")
        && ok;
    // Also disable legacy rule names from earlier builds that overrode border_size.
    sendCommand(QByteArrayLiteral("eval hl.window_rule({ name = \"omashare-active-highlight\", enabled = false })"),
                socketPath);
    sendCommand(QByteArrayLiteral("eval hl.window_rule({ name = \"omashare-active-highlight-inactive\", enabled = false })"),
                socketPath);

    if (address != 0) {
        const QString untag = QStringLiteral("eval hl.dispatch(hl.dsp.window.tag({ tag = \"-omashare-active\", window = %1 }))")
                                  .arg(luaQuote(QStringLiteral("address:") + formatAddress(address)));
        sendCommand(untag.toUtf8(), socketPath);
    }

    // Also untag any stale windows carrying `omashare-active` (e.g. if a prior
    // indicator crashed or a new share replaced an earlier one).
    const QByteArray clientsRaw = sendCommand(QByteArrayLiteral("j/clients"), socketPath);
    const QJsonArray arr = QJsonDocument::fromJson(clientsRaw).array();
    for (const QJsonValue &val : arr) {
        const QJsonObject obj = val.toObject();
        const QJsonArray tags = obj.value(QStringLiteral("tags")).toArray();
        bool hasTag = false;
        for (const QJsonValue &t : tags) {
            if (t.toString().startsWith(QStringLiteral("omashare-active"))) {
                hasTag = true;
                break;
            }
        }
        if (hasTag) {
            const quint64 addr = parseAddress(obj.value(QStringLiteral("address")).toString());
            if (addr != 0 && addr != address) {
                const QString untag =
                    QStringLiteral("eval hl.dispatch(hl.dsp.window.tag({ tag = \"-omashare-active\", window = %1 }))")
                        .arg(luaQuote(QStringLiteral("address:") + formatAddress(addr)));
                sendCommand(untag.toUtf8(), socketPath);
            }
        }
    }
    return ok;
}

bool isChromiumBrowserClass(const QString &windowClass) {
    const QString c = windowClass.trimmed().toLower();
    if (c.isEmpty())
        return false;
    return c == QStringLiteral("brave-browser") || c == QStringLiteral("brave-browser-beta")
        || c == QStringLiteral("brave-browser-nightly") || c == QStringLiteral("google-chrome")
        || c == QStringLiteral("google-chrome-beta") || c == QStringLiteral("google-chrome-unstable")
        || c == QStringLiteral("chromium") || c == QStringLiteral("chromium-browser")
        || c == QStringLiteral("vivaldi-stable") || c == QStringLiteral("vivaldi-snapshot")
        || c == QStringLiteral("microsoft-edge") || c == QStringLiteral("microsoft-edge-beta")
        || c == QStringLiteral("microsoft-edge-dev") || c == QStringLiteral("opera")
        || c == QStringLiteral("helium") || c.startsWith(QStringLiteral("chrome-"));
}

bool isBrowserSharingIndicatorClient(const ClientInfo &c) {
    if (!c.mapped || c.address == 0)
        return false;
    const QString title = c.title.trimmed();
    if (!title.contains(QStringLiteral("is sharing"), Qt::CaseInsensitive))
        return false;
    // Never match a normal browser tab whose page title happens to contain "is sharing".
    static const QStringList kBrowserTitleSuffixes = {
        QStringLiteral(" - Brave"),          QStringLiteral(" - Google Chrome"),
        QStringLiteral(" - Chromium"),       QStringLiteral(" - Vivaldi"),
        QStringLiteral(" - Microsoft Edge"), QStringLiteral(" - Opera"),
        QStringLiteral(" - Mozilla Firefox"), QStringLiteral(" — Mozilla Firefox"),
    };
    for (const QString &suffix : kBrowserTitleSuffixes) {
        if (title.endsWith(suffix, Qt::CaseInsensitive))
            return false;
    }
    const bool smallOrBanished = (c.height > 0 && c.height <= 160)
        || c.workspaceName == QStringLiteral("special:special") || c.floating
        || title.endsWith(QLatin1Char('.'));
    return smallOrBanished;
}

bool hasBrowserSharingIndicator(const Snapshot &snap) {
    for (const ClientInfo &c : snap.clients) {
        if (isBrowserSharingIndicatorClient(c))
            return true;
    }
    return false;
}

bool setIndicatorNoScreenShare(bool enabled, const QString &socketPath) {
    const QByteArray cmd = enabled
        ? QByteArrayLiteral("eval hl.layer_rule({ name = \"omashare-indicator-noshare\", "
                            "match = { namespace = \"^omashare-indicator$\" }, "
                            "no_screen_share = true, enabled = true })")
        : QByteArrayLiteral("eval hl.layer_rule({ name = \"omashare-indicator-noshare\", enabled = false })");
    return sendCommand(cmd, socketPath).trimmed() == "ok";
}

Snapshot queryLiveSnapshot(const QString &socketPath) {
    const QString path = socketPath.isEmpty() ? defaultSocketPath() : socketPath;
    if (path.isEmpty())
        return {};

    const QByteArray monitors = querySocketCommand(path, QByteArrayLiteral("j/monitors"));
    const QByteArray workspaces = querySocketCommand(path, QByteArrayLiteral("j/workspaces"));
    const QByteArray clients = querySocketCommand(path, QByteArrayLiteral("j/clients"));
    return parseSnapshot(monitors, workspaces, clients);
}

Snapshot parseSnapshot(const QByteArray &monitorsJson, const QByteArray &workspacesJson, const QByteArray &clientsJson) {
    Snapshot snap;

    const auto monArray = QJsonDocument::fromJson(monitorsJson).array();
    for (const QJsonValue &val : monArray) {
        const QJsonObject obj = val.toObject();
        MonitorInfo m;
        m.id = obj.value(QStringLiteral("id")).toInt(-1);
        m.name = obj.value(QStringLiteral("name")).toString();
        m.description = obj.value(QStringLiteral("description")).toString();
        m.make = obj.value(QStringLiteral("make")).toString();
        m.model = obj.value(QStringLiteral("model")).toString();
        m.width = obj.value(QStringLiteral("width")).toInt();
        m.height = obj.value(QStringLiteral("height")).toInt();
        m.x = obj.value(QStringLiteral("x")).toInt();
        m.y = obj.value(QStringLiteral("y")).toInt();
        m.scale = obj.value(QStringLiteral("scale")).toDouble(1.0);
        if (m.scale <= 0.0)
            m.scale = 1.0;
        m.refreshRate = obj.value(QStringLiteral("refreshRate")).toDouble(0.0);
        m.transform = obj.value(QStringLiteral("transform")).toInt(0);
        m.activeWorkspaceName = obj.value(QStringLiteral("activeWorkspace")).toObject().value(QStringLiteral("name")).toString();
        m.specialWorkspaceName = obj.value(QStringLiteral("specialWorkspace")).toObject().value(QStringLiteral("name")).toString();
        m.focused = obj.value(QStringLiteral("focused")).toBool(false);
        m.disabled = obj.value(QStringLiteral("disabled")).toBool(false);
        const QJsonArray resArr = obj.value(QStringLiteral("reserved")).toArray();
        if (resArr.size() == 4) {
            m.reservedLeft = resArr[0].toInt(0);
            m.reservedTop = resArr[1].toInt(0);
            m.reservedRight = resArr[2].toInt(0);
            m.reservedBottom = resArr[3].toInt(0);
        }
        if (!m.name.isEmpty())
            snap.monitors.push_back(std::move(m));
    }

    const auto wsArray = QJsonDocument::fromJson(workspacesJson).array();
    for (const QJsonValue &val : wsArray) {
        const QJsonObject obj = val.toObject();
        WorkspaceInfo w;
        w.name = obj.value(QStringLiteral("name")).toString();
        w.type = obj.value(QStringLiteral("type")).toString();
        if (obj.contains(QStringLiteral("id")) && obj.value(QStringLiteral("id")).isDouble()) {
            w.id = obj.value(QStringLiteral("id")).toInt();
            w.hasNumericId = true;
        } else {
            w.hasNumericId = parseOptionalInt(w.name, w.id);
        }
        w.monitorName = obj.value(QStringLiteral("monitor")).toString();
        w.monitorId = obj.value(QStringLiteral("monitorID")).toInt(-1);
        w.windowCount = obj.value(QStringLiteral("windows")).toInt(0);
        if (!w.name.isEmpty())
            snap.workspaces.push_back(std::move(w));
    }

    const auto cliArray = QJsonDocument::fromJson(clientsJson).array();
    int clientIndex = 0;
    for (const QJsonValue &val : cliArray) {
        const QJsonObject obj = val.toObject();
        ClientInfo c;
        c.openOrder = clientIndex++;
        c.address = parseAddress(obj.value(QStringLiteral("address")).toString());
        c.windowClass = obj.value(QStringLiteral("class")).toString();
        c.initialClass = obj.value(QStringLiteral("initialClass")).toString();
        c.title = obj.value(QStringLiteral("title")).toString();
        const QJsonObject wsObj = obj.value(QStringLiteral("workspace")).toObject();
        c.workspaceName = wsObj.value(QStringLiteral("name")).toString();
        const QString wsType = wsObj.value(QStringLiteral("type")).toString();
        if (wsObj.contains(QStringLiteral("id")) && wsObj.value(QStringLiteral("id")).isDouble()) {
            c.workspaceId = wsObj.value(QStringLiteral("id")).toInt();
            c.hasWorkspaceId = true;
        } else {
            c.hasWorkspaceId = parseOptionalInt(c.workspaceName, c.workspaceId);
        }
        c.isSpecialWorkspace = (wsType == QStringLiteral("special"))
            || c.workspaceName.startsWith(QStringLiteral("special:"))
            || (c.hasWorkspaceId && c.workspaceId < 0);
        c.monitorId = obj.value(QStringLiteral("monitor")).toInt(-1);
        c.mapped = obj.value(QStringLiteral("mapped")).toBool(true);
        c.hidden = obj.value(QStringLiteral("hidden")).toBool(false);
        c.visible = obj.value(QStringLiteral("visible")).toBool(!c.hidden);
        c.floating = obj.value(QStringLiteral("floating")).toBool(false);
        const QJsonValue fsVal = obj.value(QStringLiteral("fullscreen"));
        c.fullscreen = fsVal.isBool() ? fsVal.toBool() : (fsVal.toInt(0) != 0);
        c.focusHistoryId = obj.value(QStringLiteral("focusHistoryID")).toInt(999999);
        c.pid = static_cast<qint64>(obj.value(QStringLiteral("pid")).toInteger(0));
        const QJsonArray atArr = obj.value(QStringLiteral("at")).toArray();
        if (atArr.size() == 2) {
            c.x = atArr[0].toInt();
            c.y = atArr[1].toInt();
        }
        const QJsonArray sizeArr = obj.value(QStringLiteral("size")).toArray();
        if (sizeArr.size() == 2) {
            c.width = sizeArr[0].toInt();
            c.height = sizeArr[1].toInt();
        }
        const QJsonArray groupedArr = obj.value(QStringLiteral("grouped")).toArray();
        for (const QJsonValue &g : groupedArr) {
            const quint64 addr = parseAddress(g.toString());
            if (addr != 0)
                c.groupedAddresses.push_back(addr);
        }
        snap.clients.push_back(std::move(c));
    }

    return snap;
}

QString workspaceDisplayName(const QString &name, bool isSpecial) {
    if (name.isEmpty())
        return QString();
    if (isSpecial && name.startsWith(QStringLiteral("special:")))
        return name.mid(8);
    return name;
}

Catalog buildCatalog(const QVector<Xdph::WindowEntry> &xdphWindows,
                     const QVector<Xdph::OutputEntry> &xdphOutputs,
                     const QVector<Xdph::WorkspaceEntry> &xdphWorkspaces,
                     const Snapshot &hypr) {
    Catalog catalog;

    // Index Hyprland monitors by ID and name.
    QHash<int, const MonitorInfo *> monById;
    QHash<QString, const MonitorInfo *> monByName;
    QSet<QString> activeWorkspaces;
    QString focusedMonitorName;
    QString focusedActiveWorkspace;

    for (const MonitorInfo &m : hypr.monitors) {
        if (m.disabled)
            continue;
        monById.insert(m.id, &m);
        monByName.insert(m.name, &m);
        if (!m.activeWorkspaceName.isEmpty())
            activeWorkspaces.insert(m.activeWorkspaceName);
        if (!m.specialWorkspaceName.isEmpty())
            activeWorkspaces.insert(m.specialWorkspaceName);
        if (m.focused) {
            focusedMonitorName = m.name;
            focusedActiveWorkspace = !m.specialWorkspaceName.isEmpty() ? m.specialWorkspaceName : m.activeWorkspaceName;
        }
    }
    if (focusedMonitorName.isEmpty() && !hypr.monitors.isEmpty()) {
        for (const MonitorInfo &m : hypr.monitors) {
            if (!m.disabled) {
                focusedMonitorName = m.name;
                focusedActiveWorkspace = m.activeWorkspaceName;
                break;
            }
        }
    }
    catalog.focusedMonitorName = focusedMonitorName;
    catalog.activeWorkspaceName = focusedActiveWorkspace;

    // Build outputs from XDPH list (falling back to Hyprland monitors on older portals).
    if (!xdphOutputs.isEmpty()) {
        for (const Xdph::OutputEntry &xo : xdphOutputs) {
            EnrichedOutput o;
            o.name = xo.name;
            o.displayName = xo.name;
            o.x = xo.x;
            o.y = xo.y;
            o.width = xo.width;
            o.height = xo.height;
            o.previewKey = QStringLiteral("output:") + xo.name;
            if (const MonitorInfo *hm = monByName.value(xo.name, nullptr)) {
                o.displayName = shortOutputName(*hm);
                o.description = hm->description;
                o.scale = hm->scale;
                o.refreshRate = hm->refreshRate;
                o.activeWorkspaceName = hm->activeWorkspaceName;
                o.focused = hm->focused;
            }
            catalog.outputs.push_back(std::move(o));
        }
    } else {
        for (const MonitorInfo &hm : hypr.monitors) {
            if (hm.disabled)
                continue;
            EnrichedOutput o;
            o.name = hm.name;
            o.displayName = shortOutputName(hm);
            o.description = hm.description;
            o.x = hm.x;
            o.y = hm.y;
            const bool rotated = (hm.transform % 2) == 1;
            const int rawW = rotated ? hm.height : hm.width;
            const int rawH = rotated ? hm.width : hm.height;
            o.width = std::max(1, static_cast<int>(std::lround(rawW / hm.scale)));
            o.height = std::max(1, static_cast<int>(std::lround(rawH / hm.scale)));
            o.scale = hm.scale;
            o.refreshRate = hm.refreshRate;
            o.activeWorkspaceName = hm.activeWorkspaceName;
            o.focused = hm.focused;
            o.previewKey = QStringLiteral("output:") + hm.name;
            catalog.outputs.push_back(std::move(o));
        }
    }

    // Sort outputs: focused monitor first, then left-to-right, top-to-bottom.
    std::stable_sort(catalog.outputs.begin(), catalog.outputs.end(), [](const EnrichedOutput &a, const EnrichedOutput &b) {
        if (a.focused != b.focused)
            return a.focused;
        if (a.x != b.x)
            return a.x < b.x;
        if (a.y != b.y)
            return a.y < b.y;
        return a.name < b.name;
    });

    // Index Hyprland clients for O(1) matching by 64-bit address (and fallback lower-32 / class+title).
    QHash<quint64, const ClientInfo *> clientByAddr;
    QHash<quint32, const ClientInfo *> clientByAddrLo;
    QSet<quint64> groupsWithVisibleTab;
    for (const ClientInfo &c : hypr.clients) {
        if (c.address != 0) {
            clientByAddr.insert(c.address, &c);
            clientByAddrLo.insert(static_cast<quint32>(c.address & 0xFFFFFFFFu), &c);
        }
        if (!c.groupedAddresses.isEmpty() && c.visible && !c.hidden)
            groupsWithVisibleTab.insert(c.groupedAddresses.first());
    }

    QSet<const ClientInfo *> matchedClients;
    for (const Xdph::WindowEntry &xw : xdphWindows) {
        EnrichedWindow w;
        w.handleLo = xw.handleLo;
        w.windowAddress = xw.windowAddress;
        w.windowClass = xw.windowClass;
        w.title = xw.title;
        w.previewKey = QStringLiteral("window:") + QString::number(xw.handleLo);

        const ClientInfo *client = nullptr;
        if (xw.windowAddress != 0) {
            client = clientByAddr.value(xw.windowAddress, nullptr);
            if (!client)
                client = clientByAddrLo.value(static_cast<quint32>(xw.windowAddress & 0xFFFFFFFFu), nullptr);
        }
        if (!client) {
            for (const ClientInfo &candidate : hypr.clients) {
                if (matchedClients.contains(&candidate))
                    continue;
                const bool classMatches = (candidate.windowClass == xw.windowClass)
                    || (!candidate.initialClass.isEmpty() && candidate.initialClass == xw.windowClass);
                if (classMatches && candidate.title == xw.title) {
                    client = &candidate;
                    break;
                }
            }
        }
        if (!client && !xw.title.isEmpty()) {
            const ClientInfo *uniqueTitleMatch = nullptr;
            int matches = 0;
            for (const ClientInfo &candidate : hypr.clients) {
                if (matchedClients.contains(&candidate))
                    continue;
                if (candidate.title == xw.title) {
                    uniqueTitleMatch = &candidate;
                    if (++matches > 1)
                        break;
                }
            }
            if (matches == 1)
                client = uniqueTitleMatch;
        }

        if (client) {
            matchedClients.insert(client);
            // Always prefer Hyprland's canonical 64-bit client address over xdph's
            // [HA>] value, which in xdg-desktop-portal-hyprland 1.5 can be xdph's
            // own internal toplevel handle pointer or a 32-bit truncated value.
            if (client->address != 0)
                w.windowAddress = client->address;
            if (w.windowClass.isEmpty())
                w.windowClass = !client->windowClass.isEmpty() ? client->windowClass : client->initialClass;
            if (w.title.isEmpty())
                w.title = client->title;
            w.workspaceName = client->workspaceName;
            w.workspaceId = client->workspaceId;
            w.hasWorkspaceId = client->hasWorkspaceId;
            w.isSpecialWorkspace = client->isSpecialWorkspace;
            w.isActiveWorkspace = activeWorkspaces.contains(client->workspaceName);
            if (const MonitorInfo *hm = monById.value(client->monitorId, nullptr)) {
                w.monitorName = hm->name;
                w.isOnFocusedMonitor = hm->focused;
            }
            if (!client->groupedAddresses.isEmpty()) {
                w.isGrouped = true;
                w.groupSize = static_cast<int>(client->groupedAddresses.size());
                w.groupId = client->groupedAddresses.first();
                const qsizetype idx = client->groupedAddresses.indexOf(client->address);
                w.groupIndex = idx >= 0 ? static_cast<int>(idx + 1) : 1;
                // Hyprland 0.57+ reports inactive tabs in a group with
                // `hidden: false, visible: false` while the active tab has `visible: true`.
                w.isHiddenInGroup = client->hidden
                    || (!client->visible && (w.isActiveWorkspace || groupsWithVisibleTab.contains(w.groupId)));
            }
            w.isFloating = client->floating;
            w.isFullscreen = client->fullscreen;
            w.focusHistoryId = client->focusHistoryId;
            w.openOrder = client->openOrder;
            w.width = client->width;
            w.height = client->height;
        } else if (!hypr.clients.isEmpty()) {
            // Never pass an unmatched xdph internal pointer as a Hyprland address.
            w.windowAddress = 0;
        }

        catalog.windows.push_back(std::move(w));
    }

    // Compute per-group minimum openOrder so tabs in the same Hyprland tab group
    // stay adjacent at the position where the group was opened.
    QHash<quint64, int> groupOpenOrder;
    for (const EnrichedWindow &w : catalog.windows) {
        if (w.isGrouped && w.groupId != 0) {
            const int prev = groupOpenOrder.value(w.groupId, 999999);
            groupOpenOrder.insert(w.groupId, std::min(prev, w.openOrder));
        }
    }

    std::stable_sort(catalog.windows.begin(), catalog.windows.end(), [&](const EnrichedWindow &a, const EnrichedWindow &b) {
        const int bucketA = workspaceSortBucket(a.workspaceName, a.isSpecialWorkspace, a.isActiveWorkspace, a.isOnFocusedMonitor);
        const int bucketB = workspaceSortBucket(b.workspaceName, b.isSpecialWorkspace, b.isActiveWorkspace, b.isOnFocusedMonitor);
        if (bucketA != bucketB)
            return bucketA < bucketB;

        if (a.workspaceName != b.workspaceName) {
            if (a.hasWorkspaceId && b.hasWorkspaceId && a.workspaceId != b.workspaceId)
                return a.workspaceId < b.workspaceId;
            return a.workspaceName < b.workspaceName;
        }

        const int orderA = (a.isGrouped && a.groupId != 0) ? groupOpenOrder.value(a.groupId, a.openOrder) : a.openOrder;
        const int orderB = (b.isGrouped && b.groupId != 0) ? groupOpenOrder.value(b.groupId, b.openOrder) : b.openOrder;
        if (orderA != orderB)
            return orderA < orderB;

        if (a.isGrouped && b.isGrouped && a.groupId == b.groupId)
            return a.groupIndex < b.groupIndex;

        if (a.groupId != b.groupId)
            return a.groupId < b.groupId;

        return a.title.compare(b.title, Qt::CaseInsensitive) < 0;
    });

    // Index Hyprland workspaces and window summaries per workspace.
    QHash<QString, const WorkspaceInfo *> hyprWsByName;
    for (const WorkspaceInfo &hw : hypr.workspaces)
        hyprWsByName.insert(hw.name, &hw);

    QHash<QString, QStringList> wsWindowLabels;
    QHash<QString, int> wsWindowCounts;
    for (const EnrichedWindow &w : catalog.windows) {
        if (w.workspaceName.isEmpty())
            continue;
        wsWindowCounts[w.workspaceName] += 1;
        QString label = w.title.trimmed();
        if (label.isEmpty())
            label = w.windowClass;
        if (label.size() > 32)
            label = label.left(31) + QStringLiteral("…");
        if (!label.isEmpty() && wsWindowLabels[w.workspaceName].size() < 4)
            wsWindowLabels[w.workspaceName].push_back(label);
    }

    for (const Xdph::WorkspaceEntry &xws : xdphWorkspaces) {
        EnrichedWorkspace ws;
        ws.trackerId = xws.trackerId;
        ws.name = xws.name;
        ws.outputs = xws.outputs;
        ws.isSpecial = xws.name.startsWith(QStringLiteral("special:"));
        ws.hasNumericId = parseOptionalInt(xws.name, ws.numericId);
        ws.isActive = activeWorkspaces.contains(xws.name);
        ws.previewKey = QStringLiteral("workspace:") + xws.name;

        if (const WorkspaceInfo *hw = hyprWsByName.value(xws.name, nullptr)) {
            if (hw->hasNumericId) {
                ws.numericId = hw->id;
                ws.hasNumericId = true;
            }
            if (hw->type == QStringLiteral("special") || (hw->hasNumericId && hw->id < 0))
                ws.isSpecial = true;
            if (!hw->monitorName.isEmpty() && !ws.outputs.contains(hw->monitorName))
                ws.outputs.push_back(hw->monitorName);
            ws.windowCount = std::max(hw->windowCount, wsWindowCounts.value(xws.name, 0));
        } else {
            ws.windowCount = wsWindowCounts.value(xws.name, 0);
        }

        ws.windowSummaries = wsWindowLabels.value(xws.name);
        ws.isOnFocusedMonitor = !focusedMonitorName.isEmpty() && ws.outputs.contains(focusedMonitorName);
        catalog.workspaces.push_back(std::move(ws));
    }

    std::stable_sort(catalog.workspaces.begin(), catalog.workspaces.end(), [](const EnrichedWorkspace &a, const EnrichedWorkspace &b) {
        const int bucketA = workspaceSortBucket(a.name, a.isSpecial, a.isActive, a.isOnFocusedMonitor);
        const int bucketB = workspaceSortBucket(b.name, b.isSpecial, b.isActive, b.isOnFocusedMonitor);
        if (bucketA != bucketB)
            return bucketA < bucketB;
        if (a.hasNumericId && b.hasNumericId && a.numericId != b.numericId)
            return a.numericId < b.numericId;
        return a.name < b.name;
    });

    return catalog;
}

Catalog buildDemoCatalog() {
    QVector<Xdph::WindowEntry> windows = {
        {101, QStringLiteral("chromium"), QStringLiteral("Design Review — Roadmap Board"), 0x1001},
        {102, QStringLiteral("com.mitchellh.ghostty"), QStringLiteral("nvim src/backend.cpp — omashare"), 0x1002},
        {103, QStringLiteral("dev.zed.Zed"), QStringLiteral("omashare — Main.qml"), 0x1003},
        {104, QStringLiteral("firefox"), QStringLiteral("Wayland Image Copy Capture Protocol Docs"), 0x1004},
        {105, QStringLiteral("Slack"), QStringLiteral("#omarchy-dev — Team Chat"), 0x2001},
        {106, QStringLiteral("md.obsidian.Obsidian"), QStringLiteral("Architecture Notes — Release Plan"), 0x2002},
        {107, QStringLiteral("org.kde.okular"), QStringLiteral("Q4 System Spec.pdf"), 0x3001},
        {108, QStringLiteral("com.mitchellh.ghostty"), QStringLiteral("htop — scratchpad"), 0x4001},
    };

    QVector<Xdph::OutputEntry> outputs = {
        {QStringLiteral("DP-3"), 0, 0, 3840, 2160, true},
        {QStringLiteral("HDMI-A-1"), 3840, 360, 2560, 1440, true},
    };

    QVector<Xdph::WorkspaceEntry> workspaces = {
        {11, QStringLiteral("1"), {QStringLiteral("DP-3")}},
        {12, QStringLiteral("2"), {QStringLiteral("HDMI-A-1")}},
        {13, QStringLiteral("3"), {QStringLiteral("DP-3")}},
        {14, QStringLiteral("special:scratchpad"), {QStringLiteral("DP-3")}},
    };

    Snapshot hypr;
    hypr.monitors = {
        {0, QStringLiteral("DP-3"), QStringLiteral("Samsung Odyssey G7"), QStringLiteral("Samsung"), QStringLiteral("Odyssey G7"), 3840, 2160, 0, 0, 1.0, 165.0, 0, QStringLiteral("1"), QString(), true, false},
        {1, QStringLiteral("HDMI-A-1"), QStringLiteral("Apple Studio Display"), QStringLiteral("Apple"), QStringLiteral("Studio Display"), 2560, 1440, 3840, 360, 1.0, 60.0, 0, QStringLiteral("2"), QString(), false, false},
    };
    hypr.workspaces = {
        {1, true, QStringLiteral("1"), QStringLiteral("normal"), QStringLiteral("DP-3"), 0, 4},
        {2, true, QStringLiteral("2"), QStringLiteral("normal"), QStringLiteral("HDMI-A-1"), 1, 2},
        {3, true, QStringLiteral("3"), QStringLiteral("normal"), QStringLiteral("DP-3"), 0, 1},
        {-98, true, QStringLiteral("special:scratchpad"), QStringLiteral("special"), QStringLiteral("DP-3"), 0, 1},
    };
    hypr.clients = {
        // 3-tab Hyprland group on workspace 1 (tab 1 visible, tabs 2 and 3 hidden).
        {0x1001, QStringLiteral("chromium"), QStringLiteral("chromium"), QStringLiteral("Design Review — Roadmap Board"), QStringLiteral("1"), 1, true, false, 0, true, false, true, false, false, 0, 1900, 1060, {0x1001, 0x1002, 0x1003}},
        {0x1002, QStringLiteral("com.mitchellh.ghostty"), QStringLiteral("com.mitchellh.ghostty"), QStringLiteral("nvim src/backend.cpp — omashare"), QStringLiteral("1"), 1, true, false, 0, true, true, false, false, false, 2, 1900, 1060, {0x1001, 0x1002, 0x1003}},
        {0x1003, QStringLiteral("dev.zed.Zed"), QStringLiteral("dev.zed.Zed"), QStringLiteral("omashare — Main.qml"), QStringLiteral("1"), 1, true, false, 0, true, true, false, false, false, 4, 1900, 1060, {0x1001, 0x1002, 0x1003}},
        {0x1004, QStringLiteral("firefox"), QStringLiteral("firefox"), QStringLiteral("Wayland Image Copy Capture Protocol Docs"), QStringLiteral("1"), 1, true, false, 0, true, false, true, false, false, 1, 1900, 1060, {}},
        // 2-tab group on workspace 2 (secondary monitor).
        {0x2001, QStringLiteral("Slack"), QStringLiteral("Slack"), QStringLiteral("#omarchy-dev — Team Chat"), QStringLiteral("2"), 2, true, false, 1, true, false, true, false, false, 3, 2540, 1400, {0x2001, 0x2002}},
        {0x2002, QStringLiteral("md.obsidian.Obsidian"), QStringLiteral("md.obsidian.Obsidian"), QStringLiteral("Architecture Notes — Release Plan"), QStringLiteral("2"), 2, true, false, 1, true, true, false, false, false, 5, 2540, 1400, {0x2001, 0x2002}},
        // Inactive workspace 3.
        {0x3001, QStringLiteral("org.kde.okular"), QStringLiteral("org.kde.okular"), QStringLiteral("Q4 System Spec.pdf"), QStringLiteral("3"), 3, true, false, 0, true, false, false, false, false, 6, 1920, 1080, {}},
        // Special scratchpad workspace.
        {0x4001, QStringLiteral("com.mitchellh.ghostty"), QStringLiteral("com.mitchellh.ghostty"), QStringLiteral("htop — scratchpad"), QStringLiteral("special:scratchpad"), -98, true, true, 0, true, false, false, true, false, 7, 1400, 860, {}},
    };

    return buildCatalog(windows, outputs, workspaces, hypr);
}

} // namespace Hypr
