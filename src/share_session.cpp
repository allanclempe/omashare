#include "share_session.h"
#include "hyprland_state.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QThread>
#include <QXmlStreamReader>

#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace ShareSession {

namespace {

QString resolvedStatePath(const QString &statePath) {
    return statePath.isEmpty() ? defaultStatePath() : statePath;
}

QString resolvedCommand(const QString &overrideCmd, const QString &fallbackName) {
    if (!overrideCmd.isEmpty())
        return overrideCmd;
    return QStandardPaths::findExecutable(fallbackName);
}

} // namespace

QJsonObject ActiveShare::toJson() const {
    QJsonObject obj;
    obj.insert(QStringLiteral("type"), type);
    obj.insert(QStringLiteral("label"), label);
    obj.insert(QStringLiteral("appLabel"), appLabel);
    obj.insert(QStringLiteral("windowClass"), windowClass);
    if (windowAddress != 0)
        obj.insert(QStringLiteral("windowAddress"), Hypr::formatAddress(windowAddress));
    obj.insert(QStringLiteral("workspaceName"), workspaceName);
    obj.insert(QStringLiteral("isSpecialWorkspace"), isSpecialWorkspace);
    obj.insert(QStringLiteral("monitorName"), monitorName);
    if (type == QStringLiteral("region")) {
        obj.insert(QStringLiteral("regionX"), regionX);
        obj.insert(QStringLiteral("regionY"), regionY);
        obj.insert(QStringLiteral("regionW"), regionW);
        obj.insert(QStringLiteral("regionH"), regionH);
    }
    obj.insert(QStringLiteral("startedAtMs"), startedAtMs);
    if (indicatorPid > 0)
        obj.insert(QStringLiteral("indicatorPid"), indicatorPid);
    obj.insert(QStringLiteral("autoFocus"), autoFocus);
    if (waitForBrowserConfirm)
        obj.insert(QStringLiteral("waitForBrowserConfirm"), true);
    if (callerWindowAddress != 0)
        obj.insert(QStringLiteral("callerWindowAddress"), Hypr::formatAddress(callerWindowAddress));
    if (!callerWorkspaceName.isEmpty())
        obj.insert(QStringLiteral("callerWorkspaceName"), callerWorkspaceName);
    if (callerIsSpecialWorkspace)
        obj.insert(QStringLiteral("callerIsSpecialWorkspace"), true);
    if (!callerMonitorName.isEmpty())
        obj.insert(QStringLiteral("callerMonitorName"), callerMonitorName);
    if (callerPid > 0)
        obj.insert(QStringLiteral("callerPid"), callerPid);
    return obj;
}

ActiveShare ActiveShare::fromJson(const QJsonObject &obj) {
    ActiveShare s;
    s.type = obj.value(QStringLiteral("type")).toString();
    s.label = obj.value(QStringLiteral("label")).toString();
    s.appLabel = obj.value(QStringLiteral("appLabel")).toString();
    s.windowClass = obj.value(QStringLiteral("windowClass")).toString();
    const QJsonValue addrVal = obj.value(QStringLiteral("windowAddress"));
    if (addrVal.isString())
        s.windowAddress = Hypr::parseAddress(addrVal.toString());
    else if (addrVal.isDouble())
        s.windowAddress = static_cast<quint64>(addrVal.toInteger(0));
    s.workspaceName = obj.value(QStringLiteral("workspaceName")).toString();
    s.isSpecialWorkspace = obj.value(QStringLiteral("isSpecialWorkspace")).toBool(false);
    s.monitorName = obj.value(QStringLiteral("monitorName")).toString();
    s.regionX = obj.value(QStringLiteral("regionX")).toInt(0);
    s.regionY = obj.value(QStringLiteral("regionY")).toInt(0);
    s.regionW = obj.value(QStringLiteral("regionW")).toInt(0);
    s.regionH = obj.value(QStringLiteral("regionH")).toInt(0);
    s.startedAtMs = static_cast<qint64>(obj.value(QStringLiteral("startedAtMs")).toInteger(0));
    s.indicatorPid = static_cast<qint64>(obj.value(QStringLiteral("indicatorPid")).toInteger(0));
    s.autoFocus = obj.value(QStringLiteral("autoFocus")).toBool(true);
    s.waitForBrowserConfirm = obj.value(QStringLiteral("waitForBrowserConfirm")).toBool(false);
    const QJsonValue callerAddrVal = obj.value(QStringLiteral("callerWindowAddress"));
    if (callerAddrVal.isString())
        s.callerWindowAddress = Hypr::parseAddress(callerAddrVal.toString());
    else if (callerAddrVal.isDouble())
        s.callerWindowAddress = static_cast<quint64>(callerAddrVal.toInteger(0));
    s.callerWorkspaceName = obj.value(QStringLiteral("callerWorkspaceName")).toString();
    s.callerIsSpecialWorkspace = obj.value(QStringLiteral("callerIsSpecialWorkspace")).toBool(false);
    s.callerMonitorName = obj.value(QStringLiteral("callerMonitorName")).toString();
    s.callerPid = static_cast<qint64>(obj.value(QStringLiteral("callerPid")).toInteger(0));
    return s;
}

QString defaultStatePath() {
    QString runtime = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (runtime.isEmpty())
        runtime = QDir::tempPath() + QStringLiteral("/omashare-") + QString::number(static_cast<qulonglong>(::getuid()));
    return runtime + QStringLiteral("/omashare/active.json");
}

QString defaultLastStatePath() {
    QString runtime = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (runtime.isEmpty())
        runtime = QDir::tempPath() + QStringLiteral("/omashare-") + QString::number(static_cast<qulonglong>(::getuid()));
    return runtime + QStringLiteral("/omashare/last.json");
}

bool save(const ActiveShare &share, const QString &statePath) {
    if (!share.isValid())
        return false;
    const QString path = resolvedStatePath(statePath);
    const QFileInfo info(path);
    if (!QDir().mkpath(info.absolutePath()))
        return false;
    QFile::setPermissions(info.absolutePath(),
                          QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);

    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    const QByteArray payload = QJsonDocument(share.toJson()).toJson(QJsonDocument::Compact) + '\n';
    if (file.write(payload) != payload.size())
        return false;
    return file.commit();
}

std::optional<ActiveShare> load(const QString &statePath) {
    const QString path = resolvedStatePath(statePath);
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return std::nullopt;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isObject())
        return std::nullopt;
    const ActiveShare share = ActiveShare::fromJson(doc.object());
    if (!share.isValid())
        return std::nullopt;
    return share;
}

bool clear(const QString &statePath) {
    const QString path = resolvedStatePath(statePath);
    if (!QFileInfo::exists(path))
        return false;
    return QFile::remove(path);
}

bool saveLast(const ActiveShare &share, const QString &lastStatePath) {
    ActiveShare copy = share;
    copy.indicatorPid = 0;
    copy.waitForBrowserConfirm = false;
    const QString path = lastStatePath.isEmpty() ? defaultLastStatePath() : lastStatePath;
    return save(copy, path);
}

std::optional<ActiveShare> loadLast(const QString &lastStatePath) {
    const QString path = lastStatePath.isEmpty() ? defaultLastStatePath() : lastStatePath;
    return load(path);
}

QVector<PortalStream> parsePortalStreams(const QByteArray &pwDumpJson) {
    QVector<PortalStream> streams;
    const QJsonDocument doc = QJsonDocument::fromJson(pwDumpJson);
    if (!doc.isArray())
        return streams;

    for (const QJsonValue &val : doc.array()) {
        const QJsonObject obj = val.toObject();
        if (obj.value(QStringLiteral("type")).toString() != QStringLiteral("PipeWire:Interface:Node"))
            continue;
        const quint32 id = static_cast<quint32>(obj.value(QStringLiteral("id")).toInteger(0));
        if (id == 0)
            continue;
        const QJsonObject info = obj.value(QStringLiteral("info")).toObject();
        const QJsonObject props = info.value(QStringLiteral("props")).toObject();
        const QString nodeName = props.value(QStringLiteral("node.name")).toString();
        const QString mediaName = props.value(QStringLiteral("media.name")).toString();
        const QString mediaClass = props.value(QStringLiteral("media.class")).toString();
        if (!mediaClass.isEmpty() && !mediaClass.startsWith(QStringLiteral("Video/")))
            continue;
        // xdg-desktop-portal-hyprland 1.5 sets node.name="xdg-desktop-portal-hyprland"
        // and media.name="xdph-streaming-<id>" (older setups used node.name="xdph-streaming-*").
        const bool isXdphStream = mediaName.startsWith(QStringLiteral("xdph-streaming-"))
            || nodeName.startsWith(QStringLiteral("xdph-streaming-"))
            || nodeName == QStringLiteral("xdg-desktop-portal-hyprland");
        if (!isXdphStream)
            continue;

        PortalStream stream;
        stream.nodeId = id;
        stream.nodeName = nodeName;
        stream.mediaName = mediaName;
        stream.state = info.value(QStringLiteral("state")).toString();
        streams.push_back(std::move(stream));
    }
    return streams;
}

QVector<PortalStream> queryActivePortalStreams(const QString &pwDumpCmd) {
    const QString exe = resolvedCommand(pwDumpCmd, QStringLiteral("pw-dump"));
    if (exe.isEmpty())
        return {};
    QProcess proc;
    proc.start(exe, {});
    if (!proc.waitForFinished(2500)) {
        proc.kill();
        proc.waitForFinished(500);
        return {};
    }
    if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0)
        return {};
    return parsePortalStreams(proc.readAllStandardOutput());
}

bool focusTarget(const ActiveShare &share, const QString &hyprSocketPath) {
    if (!share.isValid())
        return false;
    if (share.type == QStringLiteral("window")) {
        if (share.isSpecialWorkspace && !share.workspaceName.isEmpty())
            Hypr::focusWorkspace(share.workspaceName, true, hyprSocketPath);
        if (share.windowAddress != 0 && Hypr::focusWindow(share.windowAddress, hyprSocketPath))
            return true;
        if (!share.workspaceName.isEmpty())
            return Hypr::focusWorkspace(share.workspaceName, share.isSpecialWorkspace, hyprSocketPath);
        return false;
    }
    if (share.type == QStringLiteral("workspace")) {
        if (!share.workspaceName.isEmpty())
            return Hypr::focusWorkspace(share.workspaceName, share.isSpecialWorkspace, hyprSocketPath);
        if (!share.monitorName.isEmpty())
            return Hypr::focusMonitor(share.monitorName, hyprSocketPath);
        return false;
    }
    if (share.type == QStringLiteral("screen") || share.type == QStringLiteral("region")) {
        if (!share.monitorName.isEmpty())
            return Hypr::focusMonitor(share.monitorName, hyprSocketPath);
    }
    return false;
}

bool focusCaller(const ActiveShare &share, const QString &hyprSocketPath) {
    if (share.callerWindowAddress != 0) {
        if (share.callerIsSpecialWorkspace && !share.callerWorkspaceName.isEmpty())
            Hypr::focusWorkspace(share.callerWorkspaceName, true, hyprSocketPath);
        if (Hypr::focusWindow(share.callerWindowAddress, hyprSocketPath))
            return true;
    }
    if (!share.callerWorkspaceName.isEmpty())
        return Hypr::focusWorkspace(share.callerWorkspaceName, share.callerIsSpecialWorkspace, hyprSocketPath);
    if (!share.callerMonitorName.isEmpty())
        return Hypr::focusMonitor(share.callerMonitorName, hyprSocketPath);
    return false;
}

QStringList parseIntrospectChildNodes(const QString &xml) {
    QStringList names;
    QXmlStreamReader reader(xml);
    int depth = 0;
    while (!reader.atEnd()) {
        const auto token = reader.readNext();
        if (token == QXmlStreamReader::StartElement) {
            if (reader.name() == QStringLiteral("node")) {
                if (depth >= 1) {
                    const QString name = reader.attributes().value(QStringLiteral("name")).toString();
                    if (!name.isEmpty())
                        names.push_back(name);
                }
                ++depth;
            }
        } else if (token == QXmlStreamReader::EndElement) {
            if (reader.name() == QStringLiteral("node") && depth > 0)
                --depth;
        }
    }
    return names;
}

QString dbusSenderFromSessionPath(const QString &sessionPath) {
    static const QString kPrefix = QStringLiteral("/org/freedesktop/portal/desktop/session/");
    if (!sessionPath.startsWith(kPrefix))
        return {};
    const QString rest = sessionPath.mid(kPrefix.size());
    const qsizetype slash = rest.indexOf(QLatin1Char('/'));
    if (slash <= 0)
        return {};
    QString sender = rest.left(slash);
    sender.replace(QLatin1Char('_'), QLatin1Char('.'));
    if (!sender.startsWith(QLatin1Char(':')))
        sender.prepend(QLatin1Char(':'));
    return sender;
}

namespace {

int closeXdphPortalSessions(const QVector<PortalStream> &streams, qint64 callerPid) {
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected())
        return 0;

    static const QString kService = QStringLiteral("org.freedesktop.impl.portal.desktop.hyprland");
    static const QString kSessionRoot = QStringLiteral("/org/freedesktop/portal/desktop/session");

    auto introspect = [&](const QString &path) -> QStringList {
        QDBusInterface iface(kService, path, QStringLiteral("org.freedesktop.DBus.Introspectable"), bus);
        if (!iface.isValid())
            return {};
        const QDBusReply<QString> reply = iface.call(QStringLiteral("Introspect"));
        if (!reply.isValid())
            return {};
        return parseIntrospectChildNodes(reply.value());
    };

    QStringList sessionPaths;
    for (const QString &senderDir : introspect(kSessionRoot)) {
        const QString senderPath = kSessionRoot + QLatin1Char('/') + senderDir;
        for (const QString &sessionId : introspect(senderPath))
            sessionPaths.push_back(senderPath + QLatin1Char('/') + sessionId);
    }
    if (sessionPaths.isEmpty())
        return 0;

    auto senderPid = [&](const QString &sender) -> qint64 {
        if (sender.isEmpty())
            return 0;
        QDBusInterface dbus(QStringLiteral("org.freedesktop.DBus"), QStringLiteral("/org/freedesktop/DBus"),
                            QStringLiteral("org.freedesktop.DBus"), bus);
        if (!dbus.isValid())
            return 0;
        const QDBusReply<uint> reply = dbus.call(QStringLiteral("GetConnectionUnixProcessID"), sender);
        return reply.isValid() ? static_cast<qint64>(reply.value()) : 0;
    };

    auto closeOne = [&](const QString &path) -> bool {
        QDBusMessage msg = QDBusMessage::createMethodCall(
            kService, path, QStringLiteral("org.freedesktop.impl.portal.Session"), QStringLiteral("Close"));
        const QDBusMessage reply = bus.call(msg, QDBus::Block, 1500);
        return reply.type() == QDBusMessage::ReplyMessage;
    };

    // Prioritize sessions belonging to the initiating app or clearly screencast-named
    // sessions (e.g. Chromium/WebRTC `webrtc_session*`, `screencast`, `pipewire`),
    // avoiding unrelated GlobalShortcuts/InputCapture sessions unless streams persist.
    QStringList prioritized;
    QStringList fallback;
    for (const QString &path : sessionPaths) {
        const QString lower = path.toLower();
        const bool nameMatches = lower.contains(QStringLiteral("webrtc"))
            || lower.contains(QStringLiteral("screencast")) || lower.contains(QStringLiteral("pipewire"));
        bool pidMatches = false;
        if (callerPid > 0) {
            const qint64 pid = senderPid(dbusSenderFromSessionPath(path));
            pidMatches = (pid > 0 && pid == callerPid);
        }
        if (nameMatches || pidMatches)
            prioritized.push_back(path);
        else
            fallback.push_back(path);
    }

    int closed = 0;
    for (const QString &path : prioritized) {
        if (closeOne(path))
            ++closed;
    }

    if (!fallback.isEmpty() && !streams.isEmpty()) {
        if (closed > 0)
            QThread::msleep(120);
        if (!queryActivePortalStreams().isEmpty()) {
            for (const QString &path : fallback) {
                if (closeOne(path))
                    ++closed;
            }
        }
    }
    return closed;
}

} // namespace

bool isIndicatorProcessAlive(qint64 pid) {
    if (pid <= 1)
        return false;
    if (::kill(static_cast<pid_t>(pid), 0) != 0 && errno != EPERM)
        return false;
    QFile cmdline(QStringLiteral("/proc/%1/cmdline").arg(pid));
    if (!cmdline.open(QIODevice::ReadOnly))
        return false;
    return cmdline.readAll().contains("omashare");
}

bool terminateIndicatorProcess(qint64 pid) {
    const qint64 selfPid = QCoreApplication::applicationPid();
    if (pid <= 1 || pid == selfPid)
        return false;

    if (!isIndicatorProcessAlive(pid))
        return false;

    return ::kill(static_cast<pid_t>(pid), SIGTERM) == 0;
}

bool prepareResumeForLiveStream(const QString &statePath, const QString &lastStatePath,
                                const QString &hyprSocketPath, const QString &pwDumpCmd) {
    const QVector<PortalStream> streams = queryActivePortalStreams(pwDumpCmd);
    bool hasLiveStream = false;
    for (const PortalStream &s : streams) {
        if (s.state.isEmpty() || s.state == QStringLiteral("running") || s.state == QStringLiteral("idle")) {
            hasLiveStream = true;
            break;
        }
    }
    if (!hasLiveStream)
        return false;

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (const auto active = load(statePath)) {
        if (isIndicatorProcessAlive(active->indicatorPid))
            return false;
        // Picker just saved active.json and is starting its own indicator.
        if (active->startedAtMs > 0 && (now - active->startedAtMs) < 3000)
            return false;
    }

    auto last = loadLast(lastStatePath);
    if (!last.has_value() || !last->isValid())
        return false;

    // For window shares, verify the target window still exists in Hyprland before resuming,
    // and refresh the initiating caller window from the currently focused client if different.
    const Hypr::Snapshot snap = Hypr::queryLiveSnapshot(hyprSocketPath);
    if (last->type == QStringLiteral("window") && last->windowAddress != 0 && !snap.clients.isEmpty()) {
        bool found = false;
        for (const Hypr::ClientInfo &c : snap.clients) {
            if (c.address == last->windowAddress) {
                found = true;
                break;
            }
        }
        if (!found)
            return false;
    }
    const Hypr::ClientInfo *focusedClient = nullptr;
    for (const Hypr::ClientInfo &c : snap.clients) {
        if (!c.mapped)
            continue;
        if (!focusedClient || c.focusHistoryId < focusedClient->focusHistoryId)
            focusedClient = &c;
    }
    if (focusedClient && focusedClient->address != 0 && focusedClient->address != last->windowAddress) {
        last->callerWindowAddress = focusedClient->address;
        last->callerWorkspaceName = focusedClient->workspaceName;
        last->callerIsSpecialWorkspace = focusedClient->isSpecialWorkspace;
        last->callerPid = focusedClient->pid;
        for (const Hypr::MonitorInfo &m : snap.monitors) {
            if (!m.disabled && m.id == focusedClient->monitorId) {
                last->callerMonitorName = m.name;
                break;
            }
        }
    }

    last->indicatorPid = 0;
    last->startedAtMs = now;
    last->waitForBrowserConfirm = false;
    return save(*last, statePath);
}

bool spawnDetachedClean(const QString &program, const QStringList &args) {
    if (program.isEmpty())
        return false;

    // Prepare argv buffers BEFORE fork() so the child calls only async-signal-safe APIs.
    std::vector<QByteArray> storage;
    storage.reserve(static_cast<size_t>(args.size()) + 1);
    storage.push_back(QFile::encodeName(program));
    for (const QString &arg : args)
        storage.push_back(arg.toLocal8Bit());

    std::vector<char *> argv;
    argv.reserve(storage.size() + 1);
    for (QByteArray &s : storage)
        argv.push_back(s.data());
    argv.push_back(nullptr);

    const pid_t pid = ::fork();
    if (pid < 0)
        return false;

    if (pid == 0) {
        ::setsid();
        const pid_t grandchild = ::fork();
        if (grandchild != 0)
            ::_exit(0);

        const int devnull = ::open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            ::dup2(devnull, STDIN_FILENO);
            ::dup2(devnull, STDOUT_FILENO);
            ::dup2(devnull, STDERR_FILENO);
            if (devnull > STDERR_FILENO)
                ::close(devnull);
        }

        // Close every inherited FD >= 3 (including non-CLOEXEC pipes from callers
        // such as xdg-desktop-portal-hyprland's Hyprutils::OS::CProcess::runSync).
        bool closedRange = false;
#ifdef SYS_close_range
        if (::syscall(SYS_close_range, 3u, ~0u, 0u) == 0)
            closedRange = true;
#endif
        if (!closedRange) {
            long maxFd = ::sysconf(_SC_OPEN_MAX);
            if (maxFd < 0 || maxFd > 65536)
                maxFd = 4096;
            for (int fd = 3; fd < static_cast<int>(maxFd); ++fd)
                ::close(fd);
        }

        ::execv(argv[0], argv.data());
        ::_exit(127);
    }

    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    return true;
}

StopResult stopActiveShares(const QString &statePath, const QString &hyprSocketPath, const QString &pwDumpCmd,
                            const QString &pwCliCmd) {
    StopResult result;
    const auto saved = load(statePath);

    QVector<PortalStream> streams = queryActivePortalStreams(pwDumpCmd);

    // Step 1 (Chromium/Brave/Electron): close the browser's hidden "... is sharing ..."
    // ScreenCaptureNotificationUIViews window. Closing it fires Chromium's own
    // `HandleStopped()` -> `stop_callback_`, cleanly ending the WebRTC MediaStreamTrack,
    // telling Google Meet/etc. to stop presenting, and letting the browser close its
    // xdg-desktop-portal session cleanly without leaving a frozen share behind.
    const Hypr::Snapshot snap = Hypr::queryLiveSnapshot(hyprSocketPath);
    const quint64 targetAddr = saved.has_value() ? saved->windowAddress : 0;
    const quint64 callerAddr = saved.has_value() ? saved->callerWindowAddress : 0;
    const qint64 callerPid = saved.has_value() ? saved->callerPid : 0;
    QVector<quint64> indicatorAddrs;
    QVector<quint64> fallbackIndicatorAddrs;
    for (const Hypr::ClientInfo &c : snap.clients) {
        if (!Hypr::isBrowserSharingIndicatorClient(c))
            continue;
        if (c.address == targetAddr || c.address == callerAddr)
            continue;
        if (callerPid > 0 && c.pid > 0 && c.pid == callerPid)
            indicatorAddrs.push_back(c.address);
        else
            fallbackIndicatorAddrs.push_back(c.address);
    }
    const QVector<quint64> &toClose = !indicatorAddrs.isEmpty() ? indicatorAddrs : fallbackIndicatorAddrs;
    for (quint64 addr : toClose) {
        if (Hypr::closeWindow(addr, hyprSocketPath))
            ++result.closedBrowserIndicators;
    }

    // Wait briefly for the browser to tear down its portal session cleanly before
    // falling back to closing the backend portal session directly.
    if (result.closedBrowserIndicators > 0 && pwDumpCmd.isEmpty()) {
        for (int attempt = 0; attempt < 8; ++attempt) {
            QThread::msleep(50);
            streams = queryActivePortalStreams(pwDumpCmd);
            if (streams.isEmpty())
                break;
        }
    }

    // Step 2 (non-Chromium apps or fallback): ask xdg-desktop-portal-hyprland itself
    // to close any remaining active portal session(s) over D-Bus.
    if (pwDumpCmd.isEmpty() && (!streams.isEmpty() || (result.closedBrowserIndicators == 0 && saved.has_value()))) {
        result.closedPortalSessions = closeXdphPortalSessions(streams, callerPid);
        if (result.closedPortalSessions > 0) {
            QThread::msleep(120);
            streams = queryActivePortalStreams(pwDumpCmd);
        }
    }

    const QString pwCli = resolvedCommand(pwCliCmd, QStringLiteral("pw-cli"));
    if (!pwCli.isEmpty()) {
        for (const PortalStream &stream : streams) {
            QProcess proc;
            proc.start(pwCli, {QStringLiteral("destroy"), QString::number(stream.nodeId)});
            if (proc.waitForFinished(2500) && proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0) {
                const QByteArray errOut = proc.readAllStandardError();
                const QByteArray stdOut = proc.readAllStandardOutput();
                if (!errOut.contains("Error:") && !stdOut.contains("Error:"))
                    ++result.destroyedStreams;
            } else {
                proc.kill();
                proc.waitForFinished(300);
            }
        }
    }

    const quint64 addr = saved.has_value() ? saved->windowAddress : 0;
    result.clearedHighlight = Hypr::clearWindowHighlight(addr, hyprSocketPath);
    Hypr::setIndicatorNoScreenShare(false, hyprSocketPath);

    if (saved.has_value() && saved->indicatorPid > 0)
        terminateIndicatorProcess(saved->indicatorPid);

    result.clearedState = clear(statePath);

    if (saved.has_value())
        result.returnedToCaller = focusCaller(*saved, hyprSocketPath);

    return result;
}

QJsonObject buildStatusJson(const QString &statePath, const QString &pwDumpCmd) {
    const QVector<PortalStream> streams = queryActivePortalStreams(pwDumpCmd);
    const auto saved = load(statePath);

    QJsonObject out;
    out.insert(QStringLiteral("active"), !streams.isEmpty());
    out.insert(QStringLiteral("streamCount"), static_cast<int>(streams.size()));

    QJsonArray ids;
    for (const PortalStream &s : streams)
        ids.push_back(static_cast<qint64>(s.nodeId));
    out.insert(QStringLiteral("streamNodeIds"), ids);

    if (saved.has_value()) {
        out.insert(QStringLiteral("share"), saved->toJson());
        out.insert(QStringLiteral("type"), saved->type);
        out.insert(QStringLiteral("label"), saved->label);
        out.insert(QStringLiteral("appLabel"), saved->appLabel);
        out.insert(QStringLiteral("windowClass"), saved->windowClass);
        out.insert(QStringLiteral("workspaceName"), saved->workspaceName);
        out.insert(QStringLiteral("monitorName"), saved->monitorName);
        out.insert(QStringLiteral("startedAtMs"), saved->startedAtMs);
    }
    return out;
}

} // namespace ShareSession
