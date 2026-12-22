#include <QDir>
#include <QFile>
#include <QFutureWatcher>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtConcurrent>
#include <QtTest>

#include <csignal>
#include <memory>
#include <poll.h>
#include <unistd.h>

#include "backend.h"
#include "hyprland_state.h"
#include "indicator_backend.h"
#include "preview_capture.h"
#include "share_session.h"
#include "theme.h"
#include "translator.h"
#include "xdph.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QString fakeScript(const QString &path, const QByteArray &body) {
    write(path, body);
    QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return path;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

} // namespace

class OmashareTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

    void xdphParsesWindowsOutputsAndWorkspaces() {
        const QByteArray winRaw = "101[HC>]chromium[HT>]Docs — Tab 1[HE>]94003503215712[HA>]"
                                  "202[HC>]ghostty[HT>]nvim[HE>]94003503215800[HA>]";
        const auto windows = Xdph::parseWindowList(winRaw);
        QCOMPARE(windows.size(), 2);
        QCOMPARE(windows[0].handleLo, 101u);
        QCOMPARE(windows[0].windowClass, QString("chromium"));
        QCOMPARE(windows[0].title, QString("Docs — Tab 1"));
        QCOMPARE(windows[0].windowAddress, 94003503215712ull);
        QCOMPARE(windows[1].handleLo, 202u);

        const QByteArray outRaw = "4:DP-3:0:0:3840:2160;8:HDMI-A-1:-2560:360:2560:1440;";
        const auto outputs = Xdph::parseOutputList(outRaw);
        QCOMPARE(outputs.size(), 2);
        QCOMPARE(outputs[0].name, QString("DP-3"));
        QCOMPARE(outputs[0].width, 3840);
        QCOMPARE(outputs[1].name, QString("HDMI-A-1"));
        QCOMPARE(outputs[1].x, -2560);
        QCOMPARE(outputs[1].y, 360);

        const QByteArray wsV3 = "7[HN>]1:1[HM>]1:4:DP-3[HE>]9[HN>]16:special:qconsole[HM>]2:4:DP-38:HDMI-A-1[HE>]";
        const auto workspaces = Xdph::parseBestWorkspaceList(wsV3, {}, {});
        QCOMPARE(workspaces.size(), 2);
        QCOMPARE(workspaces[0].trackerId, 7ull);
        QCOMPARE(workspaces[0].name, QString("1"));
        QCOMPARE(workspaces[0].outputs, QStringList{"DP-3"});
        QCOMPARE(workspaces[1].trackerId, 9ull);
        QCOMPARE(workspaces[1].name, QString("special:qconsole"));
        QCOMPARE(workspaces[1].outputs, QStringList({"DP-3", "HDMI-A-1"}));

        const QByteArray wsV2 = "5:dev:1:42;";
        const auto v2 = Xdph::parseWorkspaceListV2(wsV2);
        QCOMPARE(v2.size(), 1);
        QCOMPARE(v2[0].name, QString("dev:1"));
        QCOMPARE(v2[0].trackerId, 42ull);

        const auto legacy = Xdph::parseWorkspaceListLegacy("1[HN>]2[HN>]");
        QCOMPARE(legacy.size(), 2);
        QCOMPARE(legacy[1].name, QString("2"));
        QCOMPARE(legacy[1].trackerId, 0ull);
    }

    void xdphFormatsSelectionsAndParsesSlurp() {
        Xdph::Selection winSel{Xdph::SelectionType::Window, 42, {}, 0, {}, 0, 0, 0, 0};
        QCOMPARE(Xdph::formatSelection(winSel, true), QString("[SELECTION]r/window:42"));
        QCOMPARE(Xdph::formatSelection(winSel, false), QString("[SELECTION]/window:42"));

        Xdph::Selection outSel{Xdph::SelectionType::Output, 0, "DP-3", 0, {}, 0, 0, 0, 0};
        QCOMPARE(Xdph::formatSelection(outSel, true), QString("[SELECTION]r/screen:DP-3"));

        Xdph::Selection wsIdSel{Xdph::SelectionType::Workspace, 0, {}, 19, "2", 0, 0, 0, 0};
        QCOMPARE(Xdph::formatSelection(wsIdSel, false), QString("[SELECTION]/workspace-id:19"));

        Xdph::Selection wsLegacySel{Xdph::SelectionType::Workspace, 0, {}, 0, "2", 0, 0, 0, 0};
        QCOMPARE(Xdph::formatSelection(wsLegacySel, true), QString("[SELECTION]r/workspace:2"));

        Xdph::Selection regSel{Xdph::SelectionType::Region, 0, "DP-3", 0, {}, 10, 20, 800, 600};
        QCOMPARE(Xdph::formatSelection(regSel, true), QString("[SELECTION]r/region:DP-3@10,20,800,600"));

        const auto region = Xdph::parseSlurpRegion("DP-3 120 40 1280 720\n", {"DP-3", "HDMI-A-1"});
        QVERIFY(region.has_value());
        QCOMPARE(region->output, QString("DP-3"));
        QCOMPARE(region->x, 120);
        QCOMPARE(region->y, 40);
        QCOMPARE(region->width, 1280);
        QCOMPARE(region->height, 720);

        QVERIFY(!Xdph::parseSlurpRegion("UNKNOWN 0 0 100 100", {"DP-3"}).has_value());
        QVERIFY(!Xdph::parseSlurpRegion("DP-3 -5 0 100 100", {"DP-3"}).has_value());
        QVERIFY(!Xdph::parseSlurpRegion("DP-3 0 0 0 100", {"DP-3"}).has_value());
    }

    void hyprlandEnrichesGroupsAndWorkspaces() {
        const QByteArray monitorsJson = R"([
            {"id":1,"name":"DP-3","description":"Samsung Odyssey G7","model":"Odyssey G7",
             "width":3840,"height":2160,"x":0,"y":0,"scale":1.0,"refreshRate":165.0,"transform":0,
             "activeWorkspace":{"id":2,"name":"2"},"specialWorkspace":{"name":""},"focused":true,"disabled":false}
        ])";
        const QByteArray workspacesJson = R"([
            {"id":1,"type":"normal","name":"1","monitor":"DP-3","monitorID":1,"windows":1},
            {"id":2,"type":"normal","name":"2","monitor":"DP-3","monitorID":1,"windows":3},
            {"address":"special:qconsole","type":"special","name":"special:qconsole","monitor":"DP-3","monitorID":1,"windows":1}
        ])";
        const QByteArray clientsJson = R"([
            {"address":"0x100","class":"signal","title":"Signal","workspace":{"id":1,"name":"1","type":"normal"},
             "monitor":1,"mapped":true,"hidden":false,"visible":false,"floating":false,"fullscreen":0,"focusHistoryID":5,"size":[1000,800],"grouped":[]},
            {"address":"0x200","class":"chromium","title":"Tab One","workspace":{"id":2,"name":"2","type":"normal"},
             "monitor":1,"mapped":true,"hidden":false,"visible":true,"floating":false,"fullscreen":0,"focusHistoryID":0,"size":[1920,1080],"grouped":["0x200","0x201"]},
            {"address":"0x201","class":"ghostty","title":"Hidden Terminal","workspace":{"id":2,"name":"2","type":"normal"},
             "monitor":1,"mapped":true,"hidden":false,"visible":false,"floating":false,"fullscreen":0,"focusHistoryID":4,"size":[1920,1080],"grouped":["0x200","0x201"]},
            {"address":"0x202","class":"zed","title":"Editor","workspace":{"id":2,"name":"2","type":"normal"},
             "monitor":1,"mapped":true,"hidden":false,"visible":true,"floating":false,"fullscreen":0,"focusHistoryID":1,"size":[1920,1080],"grouped":[]},
            {"address":"0x300","class":"obsidian","title":"Notes","workspace":{"address":"special:qconsole","type":"special","name":"special:qconsole"},
             "monitor":1,"mapped":true,"hidden":false,"visible":false,"floating":false,"fullscreen":0,"focusHistoryID":2,"size":[1920,1054],"grouped":[]}
        ])";

        const auto snap = Hypr::parseSnapshot(monitorsJson, workspacesJson, clientsJson);
        const QVector<Xdph::WindowEntry> xdphWin = {
            {1, "signal", "Signal", 0x100},
            {2, "obsidian", "Notes", 0x300},
            {3, "zed", "Editor", 0x202},
            {4, "ghostty", "Hidden Terminal", 0x201},
            {5, "chromium", "Tab One", 0x200},
        };
        const QVector<Xdph::WorkspaceEntry> xdphWs = {
            {10, "1", {"DP-3"}},
            {20, "2", {"DP-3"}},
            {30, "special:qconsole", {"DP-3"}},
        };

        // Leave xdphOutputs empty to verify fallback to Hyprland monitors.
        const auto catalog = Hypr::buildCatalog(xdphWin, {}, xdphWs, snap);
        QCOMPARE(catalog.focusedMonitorName, QString("DP-3"));
        QCOMPARE(catalog.outputs.size(), 1);
        QCOMPARE(catalog.outputs[0].displayName, QString("Odyssey G7"));

        // Expected window order (Hyprland workspace + opened order):
        // WS 1 first, then WS 2 with group [0x200 (tab 1/2), 0x201 (hidden tab 2/2)]
        // kept contiguous in opened order before zed (0x202), then special:qconsole.
        QCOMPARE(catalog.windows.size(), 5);
        QCOMPARE(catalog.windows[0].title, QString("Signal"));
        QCOMPARE(catalog.windows[0].workspaceName, QString("1"));
        QVERIFY(!catalog.windows[0].isActiveWorkspace);

        QCOMPARE(catalog.windows[1].title, QString("Tab One"));
        QVERIFY(catalog.windows[1].isActiveWorkspace);
        QVERIFY(catalog.windows[1].isGrouped);
        QCOMPARE(catalog.windows[1].groupIndex, 1);
        QCOMPARE(catalog.windows[1].groupSize, 2);
        QVERIFY(!catalog.windows[1].isHiddenInGroup);

        QCOMPARE(catalog.windows[2].title, QString("Hidden Terminal"));
        QVERIFY(catalog.windows[2].isGrouped);
        QCOMPARE(catalog.windows[2].groupIndex, 2);
        QCOMPARE(catalog.windows[2].groupSize, 2);
        QVERIFY(catalog.windows[2].isHiddenInGroup);

        QCOMPARE(catalog.windows[3].title, QString("Editor"));
        QVERIFY(!catalog.windows[3].isGrouped);

        QCOMPARE(catalog.windows[4].title, QString("Notes"));
        QVERIFY(catalog.windows[4].isSpecialWorkspace);

        // Workspaces sort: natural Hyprland order WS 1, WS 2, then special:qconsole.
        QCOMPARE(catalog.workspaces.size(), 3);
        QCOMPARE(catalog.workspaces[0].name, QString("1"));
        QCOMPARE(catalog.workspaces[1].name, QString("2"));
        QVERIFY(catalog.workspaces[1].isActive);
        QCOMPARE(catalog.workspaces[2].name, QString("special:qconsole"));
        QVERIFY(catalog.workspaces[2].isSpecial);
    }

    void backendQueriesMockHyprlandSocket() {
        QTemporaryDir dir;
        QLocalServer server;
        QVERIFY(server.listen(dir.filePath("hypr.sock")));
        connect(&server, &QLocalServer::newConnection, this, [&] {
            while (auto *sock = server.nextPendingConnection()) {
                connect(sock, &QLocalSocket::readyRead, this, [sock] {
                    const QByteArray cmd = sock->readAll();
                    if (cmd == "j/monitors")
                        sock->write(R"([{"id":0,"name":"eDP-1","width":2560,"height":1600,"x":0,"y":0,"scale":2.0,"activeWorkspace":{"name":"1"},"focused":true}])");
                    else if (cmd == "j/workspaces")
                        sock->write(R"([{"id":1,"name":"1","type":"normal","monitor":"eDP-1","monitorID":0,"windows":0}])");
                    else
                        sock->write("[]");
                    sock->flush();
                    sock->disconnectFromServer();
                });
            }
        });

        const QString sockName = server.fullServerName();
        QFutureWatcher<Hypr::Snapshot> watcher;
        watcher.setFuture(QtConcurrent::run([sockName]() { return Hypr::queryLiveSnapshot(sockName); }));
        QTRY_VERIFY(watcher.isFinished());
        const auto snap = watcher.result();
        QCOMPARE(snap.monitors.size(), 1);
        QCOMPARE(snap.monitors[0].name, QString("eDP-1"));
        QCOMPARE(snap.workspaces.size(), 1);

        // Verify Backend computes monitor-local caller anchor from the focused window.
        const QString anchorSock = dir.filePath("anchor.sock");
        QAtomicInt anchorReady{0};
        class MockAnchorThread : public QThread {
        public:
            ~MockAnchorThread() override {
                quit();
                wait();
            }
            QString path;
            QAtomicInt *ready = nullptr;
            void run() override {
                QLocalServer srv;
                if (!srv.listen(path))
                    return;
                QObject::connect(&srv, &QLocalServer::newConnection, &srv, [&srv]() {
                    while (auto *s = srv.nextPendingConnection()) {
                        QObject::connect(s, &QLocalSocket::readyRead, s, [s]() {
                            const QByteArray cmd = s->readAll();
                            if (cmd == "j/monitors")
                                s->write(R"([{"id":0,"name":"DP-3","width":3840,"height":2160,"x":100,"y":0,"scale":1.0,"reserved":[0,26,0,0],"activeWorkspace":{"name":"2"},"focused":true}])");
                            else if (cmd == "j/workspaces")
                                s->write(R"([{"id":2,"name":"2","type":"normal","monitor":"DP-3","monitorID":0,"windows":1}])");
                            else if (cmd == "j/clients")
                                s->write(R"([{"address":"0x56416cdca7e0","class":"brave-browser","title":"Meet - Brave","workspace":{"id":2,"name":"2","type":"normal"},"monitor":0,"at":[2027,38],"size":[1900,2110],"floating":false,"fullscreen":0,"mapped":true,"hidden":false,"visible":true,"grouped":[],"focusHistoryID":0,"pid":3926}])");
                            else
                                s->write("ok");
                            s->flush();
                            s->disconnectFromServer();
                        });
                        QObject::connect(s, &QLocalSocket::disconnected, s, &QObject::deleteLater);
                    }
                });
                ready->storeRelease(1);
                exec();
            }
        } anchorThread;
        anchorThread.path = anchorSock;
        anchorThread.ready = &anchorReady;
        anchorThread.start();
        QTRY_VERIFY(anchorReady.loadAcquire() == 1);

        Backend anchorBackend;
        anchorBackend.loadFromEnvironment(true, false, anchorSock);
        QVERIFY(anchorBackend.hasCallerAnchor());
        // Caller x=2027, mon x=100 -> local x=1927; width=1900 -> center = 1927 + 950 = 2877.
        QCOMPARE(anchorBackend.callerCenterX(), 2877);
        // Caller y=38, mon y=0; height=2110 -> center = 38 + 1055 = 1093.
        QCOMPARE(anchorBackend.callerCenterY(), 1093);
        QCOMPARE(anchorBackend.monitorReservedTop(), 26);
        QCOMPARE(anchorBackend.focusedMonitorName(), QString("DP-3"));

        anchorThread.quit();
        anchorThread.wait();
    }

    void backendFiltersAndRunsSlurp() {
        auto store = std::make_shared<PreviewStore>();
        Backend backend(store);
        backend.loadDemo(true, QColor("#1a1b26"), QColor("#c0caf5"), QColor("#7aa2f7"));

        QCOMPARE(backend.totalWindowCount(), 8);
        QCOMPARE(backend.groupedWindowCount(), 5);
        QCOMPARE(backend.activeTab(), 0);

        backend.setWorkspaceFilter("__grouped__");
        QCOMPARE(backend.filteredWindows().size(), 5);

        backend.setWorkspaceFilter("");
        backend.setSearchQuery("hidden");
        // Demo has 3 hidden grouped tabs (102, 103, 106).
        QCOMPARE(backend.filteredWindows().size(), 3);

        // Fuzzy subsequence match ("obsdn" -> Obsidian).
        backend.setSearchQuery("obsdn");
        QCOMPARE(backend.filteredWindows().size(), 1);
        QCOMPARE(backend.filteredWindows()[0].toMap().value("handleLo").toUInt(), 106u);

        backend.setSearchQuery("scratchpad");
        QCOMPARE(backend.filteredWindows().size(), 1);
        QCOMPARE(backend.filteredWindows()[0].toMap().value("handleLo").toUInt(), 108u);

        QSignalSpy committed(&backend, &Backend::selectionCommitted);
        backend.activateSelected();
        QCOMPARE(committed.count(), 1);
        QCOMPARE(backend.selectionOutput(), QString("[SELECTION]r/window:108"));

        // Workspace selection via section header shortcut.
        backend.setAllowRestoreToken(false);
        backend.selectWorkspaceByName("2");
        QCOMPARE(backend.selectionOutput(), QString("[SELECTION]/workspace-id:12"));

        // Region selection via fake slurp script.
        QTemporaryDir dir;
        const QString okSlurp = fakeScript(dir.filePath("slurp-ok"), "#!/bin/bash\necho 'DP-3 100 200 1280 720'\n");
        backend.setSlurpCommand(okSlurp, {});
        backend.setRegionDelayMs(0);
        QSignalSpy hideSpy(&backend, &Backend::hideWindowForRegion);
        backend.setAllowRestoreToken(true);
        backend.startRegionSelection();
        QCOMPARE(hideSpy.count(), 1);
        QTRY_COMPARE(backend.selectionOutput(), QString("[SELECTION]r/region:DP-3@100,200,1280,720"));

        // Canceled slurp restores the window cleanly without committing.
        const QString cancelSlurp = fakeScript(dir.filePath("slurp-cancel"), "#!/bin/bash\nexit 1\n");
        backend.setSlurpCommand(cancelSlurp, {});
        QSignalSpy restoreSpy(&backend, &Backend::restoreWindowAfterRegion);
        backend.startRegionSelection();
        QTRY_COMPARE(restoreSpy.count(), 1);
        QVERIFY(!backend.regionBusy());
    }

    void regionSelectionDoesNotBlockSlurpOnStdin() {
        // Real slurp checks `!isatty(STDIN_FILENO)` and reads stdin until EOF for
        // predefined selection boxes before opening its Wayland overlay. If omashare
        // leaves QProcess's default stdin pipe open, slurp blocks forever in read(0).
        Hypr::Catalog catalog;
        Hypr::EnrichedOutput mon;
        mon.name = QStringLiteral("DP-3");
        mon.width = 3840;
        mon.height = 2160;
        mon.focused = true;
        catalog.outputs.push_back(mon);

        Backend backend;
        backend.loadCatalog(catalog, true, false, false);
        backend.setRegionDelayMs(0);

        QTemporaryDir dir;
        const QString stdinReadingSlurp = fakeScript(
            dir.filePath("slurp-stdin-ok"),
            "#!/bin/bash\n"
            "if [ ! -t 0 ]; then\n"
            "  cat >/dev/null\n"
            "fi\n"
            "echo 'DP-3 100 200 1280 720'\n");
        backend.setSlurpCommand(stdinReadingSlurp, {});
        QSignalSpy committed(&backend, &Backend::selectionCommitted);
        backend.startRegionSelection();
        QTRY_COMPARE_WITH_TIMEOUT(committed.count(), 1, 1500);
        QCOMPARE(backend.selectionOutput(), QString("[SELECTION]r/region:DP-3@100,200,1280,720"));
        QVERIFY(!backend.regionBusy());

        const QString stdinReadingCancel = fakeScript(
            dir.filePath("slurp-stdin-cancel"),
            "#!/bin/bash\n"
            "if [ ! -t 0 ]; then\n"
            "  cat >/dev/null\n"
            "fi\n"
            "exit 1\n");
        backend.setSlurpCommand(stdinReadingCancel, {});
        QSignalSpy restoreSpy(&backend, &Backend::restoreWindowAfterRegion);
        backend.startRegionSelection();
        QTRY_COMPARE_WITH_TIMEOUT(restoreSpy.count(), 1, 1500);
        QVERIFY(!backend.regionBusy());
        QVERIFY(backend.regionErrorKey().isEmpty());
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                   "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void englishCatalogListsEveryString() {
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void windowLoadsAndAnswersTheKeyboard() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        auto store = std::make_shared<PreviewStore>();
        Backend backend(store);
        backend.loadDemo(true, theme.background(), theme.foreground(), theme.accent());

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.addImageProvider(QStringLiteral("preview"), new PreviewImageProvider(store));
        engine.addImageProvider(QStringLiteral("appicon"), new AppIconProvider());
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        // Search field focuses on launch; typing filters down to a hidden grouped
        // tab ("nvim src/backend.cpp — omashare") and Enter selects it cleanly.
        auto *search = item(window->contentItem(), "searchField");
        QVERIFY(search);
        QTRY_VERIFY(search->hasActiveFocus());

        for (const char ch : {'n', 'v', 'i', 'm'})
            QTest::keyClick(window, ch);
        QCOMPARE(backend.searchQuery(), QString("nvim"));
        QCOMPARE(backend.filteredWindows().size(), 1);
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(backend.selectionOutput(), QString("[SELECTION]r/window:102"));

        // Escape clears search first rather than canceling immediately.
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY(backend.searchQuery().isEmpty());
        QVERIFY(!backend.canceled());

        // Switch tabs via Ctrl+2 (Screens) and Ctrl+3 (Workspaces).
        QTest::keyClick(window, Qt::Key_2, Qt::ControlModifier);
        QCOMPARE(backend.activeTab(), 1);
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(backend.selectionOutput(), QString("[SELECTION]r/screen:DP-3"));

        QTest::keyClick(window, Qt::Key_3, Qt::ControlModifier);
        QCOMPARE(backend.activeTab(), 2);
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(backend.selectionOutput(), QString("[SELECTION]r/workspace-id:11"));

        // Highlighted Share button keeps readable accentForeground text.
        auto *shareBtn = item(window->contentItem(), "shareButton");
        QVERIFY(shareBtn);
        QCOMPARE(shareBtn->property("contentItem").value<QQuickItem *>()->property("color").value<QColor>(),
                 theme.accentForeground());

        // F1 opens keyboard shortcut help, Escape closes it without canceling.
        auto *help = window->findChild<QObject *>("help");
        QVERIFY(help);
        QTest::keyClick(window, Qt::Key_F1);
        QTRY_VERIFY(help->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());
        QVERIFY(!backend.canceled());

        // Next Escape cancels cleanly.
        QTest::keyClick(window, Qt::Key_Escape);
        QVERIFY(backend.canceled());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }

    void hyprlandFocusAndHighlightLuaCommands() {
        QCOMPARE(Hypr::luaQuote("a\"b\\c\nd"), QString("\"a\\\"b\\\\c\\nd\""));
        QCOMPARE(Hypr::formatAddress(0x10ab), QString("0x10ab"));

        QTemporaryDir dir;
        QLocalServer server;
        QVERIFY(server.listen(dir.filePath("hypr.sock")));

        QStringList received;
        bool specialAlreadyOpen = false;
        connect(&server, &QLocalServer::newConnection, this, [&] {
            while (auto *sock = server.nextPendingConnection()) {
                connect(sock, &QLocalSocket::readyRead, this, [sock, &received, &specialAlreadyOpen] {
                    const QByteArray cmd = sock->readAll();
                    received << QString::fromUtf8(cmd);
                    if (cmd == "j/monitors") {
                        const QByteArray spec = specialAlreadyOpen ? R"("special:scratchpad")" : R"("")";
                        sock->write(R"([{"id":0,"name":"DP-3","width":3840,"height":2160,"x":0,"y":0,"scale":1.0,"reserved":[0,26,0,0],"activeWorkspace":{"name":"1"},"specialWorkspace":{"name":)"
                                    + spec + R"(},"focused":true}])");
                    } else if (cmd == "j/workspaces") {
                        sock->write("[]");
                    } else if (cmd == "j/clients") {
                        sock->write(R"([{"address":"0x9999","class":"foo","title":"Stale","tags":["omashare-active"]}])");
                    } else {
                        sock->write("ok");
                    }
                    sock->flush();
                    sock->disconnectFromServer();
                });
            }
        });

        const QString sockName = server.fullServerName();
        auto runInWorker = [](auto fn) -> bool {
            QFutureWatcher<bool> w;
            QEventLoop loop;
            QObject::connect(&w, &QFutureWatcher<bool>::finished, &loop, &QEventLoop::quit);
            w.setFuture(QtConcurrent::run(fn));
            if (!w.isFinished())
                loop.exec();
            return w.result();
        };

        QVERIFY(runInWorker([sockName] { return Hypr::focusWindow(0x1001, sockName); }));
        QVERIFY(received.last().contains("hl.dsp.focus({ window = \"address:0x1001\" })"));

        QVERIFY(runInWorker([sockName] { return Hypr::focusWorkspace("2", false, sockName); }));
        QVERIFY(received.last().contains("hl.dsp.focus({ workspace = \"2\" })"));

        // Special workspace closed -> toggles it open.
        QVERIFY(runInWorker([sockName] { return Hypr::focusWorkspace("special:scratchpad", true, sockName); }));
        QVERIFY(received.last().contains("hl.dsp.workspace.toggle_special(\"scratchpad\")"));

        // Special workspace already open on focused monitor -> no toggle_special call.
        const int beforeCount = received.size();
        specialAlreadyOpen = true;
        QVERIFY(runInWorker([sockName] { return Hypr::focusWorkspace("special:scratchpad", true, sockName); }));
        for (int i = beforeCount; i < received.size(); ++i)
            QVERIFY(!received[i].contains("toggle_special"));

        QVERIFY(runInWorker([sockName] { return Hypr::focusMonitor("DP-3", sockName); }));
        QVERIFY(received.last().contains("hl.dsp.focus({ monitor = \"DP-3\" })"));

        received.clear();
        QVERIFY(runInWorker([sockName] { return Hypr::applyWindowHighlight(0x1001, "#ff4d6d", "#7aa2f7", sockName); }));
        QCOMPARE(received.size(), 3);
        QVERIFY(received[0].contains("omashare-highlight-active") && received[0].contains("focus = true")
                && received[0].contains("rgba(ff4d6dff)") && !received[0].contains("border_size"));
        QVERIFY(received[1].contains("omashare-highlight-inactive") && received[1].contains("focus = false")
                && !received[1].contains("border_size"));
        QVERIFY(received[2].contains("tag = \"+omashare-active\"") && received[2].contains("address:0x1001"));

        received.clear();
        QVERIFY(runInWorker([sockName] { return Hypr::clearWindowHighlight(0x1001, sockName); }));
        QVERIFY(received[0].contains("omashare-highlight-active") && received[0].contains("enabled = false"));
        QVERIFY(received[1].contains("omashare-highlight-inactive") && received[1].contains("enabled = false"));
        QVERIFY(received.contains(QStringLiteral("eval hl.dispatch(hl.dsp.window.tag({ tag = \"-omashare-active\", window = \"address:0x1001\" }))")));
        QVERIFY(received.contains(QStringLiteral("eval hl.dispatch(hl.dsp.window.tag({ tag = \"-omashare-active\", window = \"address:0x9999\" }))")));

        received.clear();
        QVERIFY(runInWorker([sockName] { return Hypr::setIndicatorNoScreenShare(true, sockName); }));
        QVERIFY(received.last().contains("omashare-indicator-noshare") && received.last().contains("no_screen_share = true"));
        QVERIFY(runInWorker([sockName] { return Hypr::setIndicatorNoScreenShare(false, sockName); }));
        QVERIFY(received.last().contains("omashare-indicator-noshare") && received.last().contains("enabled = false"));
    }

    void shareSessionPersistsParsesAndStopsStreams() {
        QTemporaryDir dir;
        const QString stateFile = dir.filePath("runtime/active.json");

        ShareSession::ActiveShare share;
        share.type = "window";
        share.label = "Design Review";
        share.appLabel = "Chromium";
        share.windowClass = "chromium";
        share.windowAddress = 0x557eed287460ull;
        share.workspaceName = "2";
        share.monitorName = "DP-3";
        share.startedAtMs = 1700000000000ll;
        share.indicatorPid = 0;

        QVERIFY(ShareSession::save(share, stateFile));
        const auto loaded = ShareSession::load(stateFile);
        QVERIFY(loaded.has_value());
        QCOMPARE(loaded->type, share.type);
        QCOMPARE(loaded->label, share.label);
        QCOMPARE(loaded->appLabel, share.appLabel);
        QCOMPARE(loaded->windowAddress, share.windowAddress);
        QCOMPARE(loaded->workspaceName, share.workspaceName);

        const QByteArray pwDumpJson = R"([
            {"id":29,"type":"PipeWire:Interface:Node","info":{"state":"suspended","props":{"node.name":"Dummy-Driver"}}},
            {"id":34,"type":"PipeWire:Interface:Node","info":{"state":"running","props":{"node.name":"xdph-streaming-audio","media.class":"Audio/Source"}}},
            {"id":93,"type":"PipeWire:Interface:Node","info":{"state":"running","props":{"node.name":"xdg-desktop-portal-hyprland","media.class":"Video/Source","media.name":"xdph-streaming-809654"}}},
            {"id":105,"type":"PipeWire:Interface:Node","info":{"state":"running","props":{"node.name":"xdph-streaming-12345","media.class":"Video/Source","media.name":"xdph"}}},
            {"id":108,"type":"PipeWire:Interface:Node","info":{"state":"paused","props":{"node.name":"xdph-streaming-67890","media.class":"Video/Source"}}}
        ])";
        const auto streams = ShareSession::parsePortalStreams(pwDumpJson);
        QCOMPARE(streams.size(), 3);
        QCOMPARE(streams[0].nodeId, 93u);
        QCOMPARE(streams[1].nodeId, 105u);
        QCOMPARE(streams[2].nodeId, 108u);

        const QString fakeDump = fakeScript(dir.filePath("pw-dump"), "#!/bin/bash\ncat <<'EOF'\n" + pwDumpJson + "\nEOF\n");
        const QString destroyedLog = dir.filePath("destroyed.log");
        const QString fakeCli = fakeScript(dir.filePath("pw-cli"),
                                           "#!/bin/bash\necho \"$@\" >> '" + destroyedLog.toUtf8() + "'\n");

        const QJsonObject status = ShareSession::buildStatusJson(stateFile, fakeDump);
        QCOMPARE(status.value("active").toBool(), true);
        QCOMPARE(status.value("streamCount").toInt(), 3);
        QCOMPARE(status.value("label").toString(), QString("Design Review"));

        QLocalServer server;
        QVERIFY(server.listen(dir.filePath("hypr.sock")));
        connect(&server, &QLocalServer::newConnection, this, [&] {
            while (auto *sock = server.nextPendingConnection()) {
                connect(sock, &QLocalSocket::readyRead, this, [sock] {
                    const QByteArray cmd = sock->readAll();
                    sock->write(cmd == "j/clients" ? "[]" : "ok");
                    sock->flush();
                    sock->disconnectFromServer();
                });
            }
        });

        const QString sockName = server.fullServerName();
        QFutureWatcher<ShareSession::StopResult> stopWatcher;
        stopWatcher.setFuture(QtConcurrent::run([stateFile, sockName, fakeDump, fakeCli] {
            return ShareSession::stopActiveShares(stateFile, sockName, fakeDump, fakeCli);
        }));
        QTRY_VERIFY(stopWatcher.isFinished());
        const auto res = stopWatcher.result();
        QCOMPARE(res.destroyedStreams, 3);
        QVERIFY(res.clearedState);
        QVERIFY(res.clearedHighlight);
        QVERIFY(!ShareSession::load(stateFile).has_value());

        QFile logFile(destroyedLog);
        QVERIFY(logFile.open(QIODevice::ReadOnly));
        const QString logText = QString::fromUtf8(logFile.readAll());
        QVERIFY(logText.contains("destroy 93"));
        QVERIFY(logText.contains("destroy 105"));
        QVERIFY(logText.contains("destroy 108"));
    }

    void indicatorComputesPlacementForAllShareTypes() {
        Hypr::Snapshot snap;
        // Primary 2x scaled monitor at x=0 (logical 1920x1080) with 26px top bar.
        Hypr::MonitorInfo m0;
        m0.id = 0;
        m0.name = "eDP-1";
        m0.width = 3840;
        m0.height = 2160;
        m0.scale = 2.0;
        m0.x = 0;
        m0.y = 0;
        m0.reservedTop = 26;
        m0.activeWorkspaceName = "1";
        m0.focused = true;
        // Secondary monitor at x=1920 (logical 2560x1440).
        Hypr::MonitorInfo m1;
        m1.id = 1;
        m1.name = "DP-3";
        m1.width = 2560;
        m1.height = 1440;
        m1.scale = 1.0;
        m1.x = 1920;
        m1.y = 0;
        m1.reservedTop = 26;
        m1.activeWorkspaceName = "2";
        m1.focused = false;
        snap.monitors = {m0, m1};

        Hypr::ClientInfo visWin;
        visWin.address = 0x1001;
        visWin.title = "Roadmap";
        visWin.workspaceName = "1";
        visWin.monitorId = 0;
        visWin.mapped = true;
        visWin.hidden = false;
        visWin.visible = true;
        visWin.x = 400;
        visWin.y = 40;
        visWin.width = 1000;
        visWin.height = 900;

        Hypr::ClientInfo hiddenTab;
        hiddenTab.address = 0x1002;
        hiddenTab.title = "Hidden Tab";
        hiddenTab.workspaceName = "1";
        hiddenTab.monitorId = 0;
        hiddenTab.mapped = true;
        hiddenTab.hidden = false;
        hiddenTab.visible = false;
        hiddenTab.x = 400;
        hiddenTab.y = 40;
        hiddenTab.width = 1000;
        hiddenTab.height = 900;

        Hypr::ClientInfo otherWsWin;
        otherWsWin.address = 0x2001;
        otherWsWin.title = "Other WS";
        otherWsWin.workspaceName = "3";
        otherWsWin.monitorId = 0;
        otherWsWin.mapped = true;
        otherWsWin.visible = true;
        otherWsWin.x = 0;
        otherWsWin.y = 26;
        otherWsWin.width = 1920;
        otherWsWin.height = 1054;
        snap.clients = {visWin, hiddenTab, otherWsWin};

        // Visible shared window: hugs top-center of window (400 + (1000 - 300)/2 = 750, y = 40 + 8 = 48).
        ShareSession::ActiveShare winShare;
        winShare.type = "window";
        winShare.windowAddress = 0x1001;
        winShare.label = "Roadmap";
        const auto pVis = IndicatorBackend::computePillPlacement(winShare, snap, 300, 36);
        QVERIFY(!pVis.isAway);
        QCOMPARE(pVis.monitorName, QString("eDP-1"));
        QCOMPARE(pVis.x, 750);
        QCOMPARE(pVis.y, 48);

        // Hidden grouped tab on active workspace -> away, docks top-center of focused monitor below bar.
        winShare.windowAddress = 0x1002;
        const auto pHidden = IndicatorBackend::computePillPlacement(winShare, snap, 300, 36);
        QVERIFY(pHidden.isAway);
        QCOMPARE(pHidden.monitorName, QString("eDP-1"));
        QCOMPARE(pHidden.x, (1920 - 300) / 2);
        QCOMPARE(pHidden.y, 34); // reservedTop(26) + margin(8)

        // Window on inactive workspace -> away with awayWorkspaceName="3".
        winShare.windowAddress = 0x2001;
        const auto pOtherWs = IndicatorBackend::computePillPlacement(winShare, snap, 300, 36);
        QVERIFY(pOtherWs.isAway);
        QCOMPARE(pOtherWs.awayWorkspaceName, QString("3"));

        // Workspace share active on DP-3 -> not away, docks on DP-3.
        ShareSession::ActiveShare wsShare;
        wsShare.type = "workspace";
        wsShare.workspaceName = "2";
        const auto pWsActive = IndicatorBackend::computePillPlacement(wsShare, snap, 300, 36);
        QVERIFY(!pWsActive.isAway);
        QCOMPARE(pWsActive.monitorName, QString("DP-3"));

        // Workspace share inactive ("4") -> away on focused monitor eDP-1.
        wsShare.workspaceName = "4";
        const auto pWsAway = IndicatorBackend::computePillPlacement(wsShare, snap, 300, 36);
        QVERIFY(pWsAway.isAway);
        QCOMPARE(pWsAway.monitorName, QString("eDP-1"));

        // Screen share on unfocused DP-3 -> away on focused eDP-1 so user can Jump.
        ShareSession::ActiveShare scrShare;
        scrShare.type = "screen";
        scrShare.monitorName = "DP-3";
        const auto pScrAway = IndicatorBackend::computePillPlacement(scrShare, snap, 300, 36);
        QVERIFY(pScrAway.isAway);
        QCOMPARE(pScrAway.monitorName, QString("eDP-1"));

        // Region share on focused eDP-1 with space above -> sits cleanly above the region.
        ShareSession::ActiveShare regShare;
        regShare.type = "region";
        regShare.monitorName = "eDP-1";
        regShare.regionX = 200;
        regShare.regionY = 200;
        regShare.regionW = 800;
        regShare.regionH = 500;
        const auto pReg = IndicatorBackend::computePillPlacement(regShare, snap, 300, 36);
        QVERIFY(!pReg.isAway);
        QCOMPARE(pReg.monitorName, QString("eDP-1"));
        QCOMPARE(pReg.x, 200 + (800 - 300) / 2);
        QCOMPARE(pReg.y, 200 - 36 - 8);
    }

    void indicatorTracksEventsAndStopsWhenStreamEnds() {
        QTemporaryDir dir;
        const QString stateFile = dir.filePath("active.json");
        const QString dumpPayload = dir.filePath("pw-dump.json");
        // Start with a suspended (unconnected) node: indicator must stay hidden and
        // must NOT focus or highlight until the stream actually starts running.
        QVERIFY(write(dumpPayload,
                      R"([{"id":77,"type":"PipeWire:Interface:Node","info":{"state":"suspended","props":{"node.name":"xdph-streaming-live","media.class":"Video/Source"}}}])"));
        const QString fakeDump = fakeScript(dir.filePath("pw-dump"), "#!/bin/bash\ncat '" + dumpPayload.toUtf8() + "'\n");
        const QString fakeCli = fakeScript(dir.filePath("pw-cli"), "#!/bin/bash\nexit 0\n");

        // Host the mock Hyprland command socket in its own thread so synchronous
        // QLocalSocket queries from IndicatorBackend receive immediate responses.
        QAtomicInt highlightApplyCount{0};
        QAtomicInt focusCount{0};
        QAtomicInt serverReady{0};
        const QString cmdSockPath = dir.filePath("cmd.sock");
        class MockCmdThread : public QThread {
        public:
            ~MockCmdThread() override {
                quit();
                wait();
            }
            QString path;
            QAtomicInt *count = nullptr;
            QAtomicInt *focus = nullptr;
            QAtomicInt *ready = nullptr;
            void run() override {
                QLocalServer server;
                if (!server.listen(path))
                    return;
                QObject::connect(&server, &QLocalServer::newConnection, &server, [&server, this]() {
                    while (auto *sock = server.nextPendingConnection()) {
                        QObject::connect(sock, &QLocalSocket::readyRead, sock, [sock, this]() {
                            const QByteArray cmd = sock->readAll();
                            if (cmd.contains("omashare-highlight-") && cmd.contains("enabled = true"))
                                count->fetchAndAddRelaxed(1);
                            if (cmd.contains("hl.dsp.focus"))
                                focus->fetchAndAddRelaxed(1);
                            if (cmd == "j/monitors")
                                sock->write(R"([{"id":0,"name":"DP-3","width":1920,"height":1080,"x":0,"y":0,"scale":1.0,"reserved":[0,26,0,0],"activeWorkspace":{"name":"1"},"focused":true}])");
                            else if (cmd == "j/workspaces" || cmd == "j/clients")
                                sock->write("[]");
                            else
                                sock->write("ok");
                            sock->flush();
                            sock->disconnectFromServer();
                        });
                        QObject::connect(sock, &QLocalSocket::disconnected, sock, &QObject::deleteLater);
                    }
                });
                ready->storeRelease(1);
                exec();
            }
        } serverThread;
        serverThread.path = cmdSockPath;
        serverThread.count = &highlightApplyCount;
        serverThread.focus = &focusCount;
        serverThread.ready = &serverReady;
        serverThread.start();
        QTRY_VERIFY(serverReady.loadAcquire() == 1);

        QLocalServer eventServer;
        QVERIFY(eventServer.listen(dir.filePath("events.sock")));

        ShareSession::ActiveShare share;
        share.type = "window";
        share.label = "Editor";
        share.appLabel = "Zed";
        share.windowAddress = 0x1003;
        share.workspaceName = "1";
        share.monitorName = "DP-3";
        share.autoFocus = true;
        QVERIFY(ShareSession::save(share, stateFile));

        {
            IndicatorBackend indicator;
            indicator.setPathsForTesting(stateFile, cmdSockPath, eventServer.fullServerName(), fakeDump, fakeCli);
            indicator.setPollIntervalMs(80);
            indicator.setGracePeriodMs(2000);
            indicator.setEmptyGraceMs(200);

            QSignalSpy finishedSpy(&indicator, &IndicatorBackend::finished);
            QVERIFY(indicator.startLive());
            QTRY_VERIFY(eventServer.hasPendingConnections());
            QLocalSocket *eventPeer = eventServer.nextPendingConnection();

            // Suspended stream must NOT trigger focus, highlight, or pill reveal.
            QTest::qWait(150);
            QVERIFY(!indicator.streamActive());
            QCOMPARE(highlightApplyCount.loadRelaxed(), 0);
            QCOMPARE(focusCount.loadRelaxed(), 0);

            // Once PipeWire reports the stream running, highlight + focus + pill activate.
            QVERIFY(write(dumpPayload,
                          R"([{"id":77,"type":"PipeWire:Interface:Node","info":{"state":"running","props":{"node.name":"xdph-streaming-live","media.class":"Video/Source"}}}])"));
            QTRY_VERIFY_WITH_TIMEOUT(indicator.streamActive(), 1500);
            QVERIFY(highlightApplyCount.loadRelaxed() >= 2);
            QCOMPARE(focusCount.loadRelaxed(), 1);

            // Sending configreloaded re-applies the highlight rules.
            const int beforeReload = highlightApplyCount.loadRelaxed();
            eventPeer->write("configreloaded>>\n");
            eventPeer->flush();
            QTRY_VERIFY(highlightApplyCount.loadRelaxed() > beforeReload);

            // Dropping the PipeWire node ends the indicator and clears state.
            QCOMPARE(finishedSpy.count(), 0);
            QVERIFY(write(dumpPayload, "[]"));
            QTRY_COMPARE_WITH_TIMEOUT(finishedSpy.count(), 1, 2000);
            QVERIFY(!ShareSession::load(stateFile).has_value());
        }

        serverThread.quit();
        serverThread.wait();
    }

    void hyprlandBuildCatalogUsesCanonicalClientAddress() {
        // xdg-desktop-portal-hyprland 1.5 puts its own internal toplevel handle pointer
        // (from xdph's heap) in [HA>], which differs from Hyprland's client->address.
        // Matching by class+title must replace w.windowAddress with Hyprland's canonical
        // client address so focus, highlight, and pill tracking target the real window.
        const QByteArray monitorsJson = R"([
            {"id":1,"name":"DP-3","description":"Monitor","model":"Monitor",
             "width":3840,"height":2160,"x":0,"y":0,"scale":1.0,"refreshRate":60.0,"transform":0,
             "activeWorkspace":{"id":2,"name":"2"},"specialWorkspace":{"name":""},"focused":true,"disabled":false}
        ])";
        const QByteArray workspacesJson = R"([
            {"id":2,"type":"normal","name":"2","monitor":"DP-3","monitorID":1,"windows":1},
            {"id":3,"type":"normal","name":"3","monitor":"DP-3","monitorID":1,"windows":1}
        ])";
        const QByteArray clientsJson = R"([
            {"address":"0x56416ceac760","class":"brave-browser","title":"Pull Request #93 - Brave",
             "workspace":{"id":2,"name":"2","type":"normal"},"monitor":1,"at":[0,26],"size":[1920,1054],
             "floating":false,"fullscreen":0,"mapped":true,"hidden":false,"visible":true,"grouped":[],"focusHistoryID":0},
            {"address":"0x56416ca22c00","class":"md.obsidian.Obsidian","title":"Goals - Obsidian",
             "workspace":{"id":3,"name":"3","type":"normal"},"monitor":1,"at":[0,26],"size":[1920,1054],
             "floating":false,"fullscreen":0,"mapped":true,"hidden":false,"visible":true,"grouped":[],"focusHistoryID":1}
        ])";

        const Hypr::Snapshot snap = Hypr::parseSnapshot(monitorsJson, workspacesJson, clientsJson);
        const QVector<Xdph::WindowEntry> xdphWindows{
            // Non-zero xdph heap pointer (does not match Hyprland's 0x5641... heap):
            {0x095d4be0u, "brave-browser", "Pull Request #93 - Brave", 0x55ac095d4be0ull},
            // Truncated lower-32-bit Hyprland address:
            {0x6ca22c00u, "md.obsidian.Obsidian", "Goals - Obsidian", 0x6ca22c00ull},
        };

        const Hypr::Catalog catalog = Hypr::buildCatalog(xdphWindows, {}, {}, snap);
        QCOMPARE(catalog.windows.size(), 2);
        QCOMPARE(catalog.windows[0].windowAddress, 0x56416ceac760ull);
        QCOMPARE(catalog.windows[1].windowAddress, 0x56416ca22c00ull);
    }

    void indicatorSurvivesTransientBrowserSessionHandoff() {
        // Chromium/Brave opens an initial portal session to obtain a restore token,
        // destroys that stream immediately, and starts the real sharing session with
        // the restore token. Rapid empty polls during that handoff must NOT kill the
        // indicator, and focus/highlight must be re-applied once the second stream starts.
        QTemporaryDir dir;
        const QString stateFile = dir.filePath("active.json");
        const QString dumpPayload = dir.filePath("pw-dump.json");
        QVERIFY(write(dumpPayload,
                      R"([{"id":100,"type":"PipeWire:Interface:Node","info":{"state":"running","props":{"node.name":"xdph-streaming-100","media.class":"Video/Source"}}}])"));
        const QString fakeDump = fakeScript(dir.filePath("pw-dump"), "#!/bin/bash\ncat '" + dumpPayload.toUtf8() + "'\n");
        const QString fakeCli = fakeScript(dir.filePath("pw-cli"), "#!/bin/bash\nexit 0\n");

        QAtomicInt highlightApplyCount{0};
        QAtomicInt focusCount{0};
        QAtomicInt serverReady{0};
        const QString cmdSockPath = dir.filePath("cmd.sock");
        class MockCmdThread : public QThread {
        public:
            ~MockCmdThread() override {
                quit();
                wait();
            }
            QString path;
            QAtomicInt *count = nullptr;
            QAtomicInt *focus = nullptr;
            QAtomicInt *ready = nullptr;
            void run() override {
                QLocalServer server;
                if (!server.listen(path))
                    return;
                QObject::connect(&server, &QLocalServer::newConnection, &server, [&server, this]() {
                    while (auto *sock = server.nextPendingConnection()) {
                        QObject::connect(sock, &QLocalSocket::readyRead, sock, [sock, this]() {
                            const QByteArray cmd = sock->readAll();
                            if (cmd.contains("omashare-highlight-") && cmd.contains("enabled = true"))
                                count->fetchAndAddRelaxed(1);
                            if (cmd.contains("hl.dsp.focus"))
                                focus->fetchAndAddRelaxed(1);
                            if (cmd == "j/monitors")
                                sock->write(R"([{"id":0,"name":"DP-3","width":3840,"height":2160,"x":0,"y":0,"scale":1.0,"reserved":[0,26,0,0],"activeWorkspace":{"name":"2"},"focused":true}])");
                            else if (cmd == "j/workspaces" || cmd == "j/clients")
                                sock->write("[]");
                            else
                                sock->write("ok");
                            sock->flush();
                            sock->disconnectFromServer();
                        });
                        QObject::connect(sock, &QLocalSocket::disconnected, sock, &QObject::deleteLater);
                    }
                });
                ready->storeRelease(1);
                exec();
            }
        } serverThread;
        serverThread.path = cmdSockPath;
        serverThread.count = &highlightApplyCount;
        serverThread.focus = &focusCount;
        serverThread.ready = &serverReady;
        serverThread.start();
        QTRY_VERIFY(serverReady.loadAcquire() == 1);

        QLocalServer eventServer;
        QVERIFY(eventServer.listen(dir.filePath("events.sock")));

        ShareSession::ActiveShare share;
        share.type = "window";
        share.label = "Obsidian";
        share.appLabel = "Obsidian";
        share.windowAddress = 0x56416ca22c00ull;
        share.workspaceName = "3";
        share.monitorName = "DP-3";
        share.autoFocus = true;
        QVERIFY(ShareSession::save(share, stateFile));

        {
            IndicatorBackend indicator;
            indicator.setPathsForTesting(stateFile, cmdSockPath, eventServer.fullServerName(), fakeDump, fakeCli);
            indicator.setPollIntervalMs(80);
            indicator.setGracePeriodMs(2000);

            QSignalSpy finishedSpy(&indicator, &IndicatorBackend::finished);
            QVERIFY(indicator.startLive());
            QTRY_VERIFY(eventServer.hasPendingConnections());
            QLocalSocket *eventPeer = eventServer.nextPendingConnection();

            // Session 1 activates immediately.
            QTRY_VERIFY_WITH_TIMEOUT(indicator.streamActive(), 1500);
            const int focusAfterSession1 = focusCount.loadRelaxed();
            const int highlightAfterSession1 = highlightApplyCount.loadRelaxed();
            QCOMPARE(focusAfterSession1, 1);

            // Chrome tears down Session 1 before starting Session 2: rapid empty polls
            // over ~250ms must NOT terminate the indicator or delete active.json.
            QVERIFY(write(dumpPayload, "[]"));
            eventPeer->write("screencast>>0,1\n");
            eventPeer->flush();
            QTest::qWait(120);
            eventPeer->write("screencast>>0,1\n");
            eventPeer->flush();
            QTest::qWait(180);
            QCOMPARE(finishedSpy.count(), 0);
            QVERIFY(ShareSession::load(stateFile).has_value());

            // Session 2 starts with the restore token: indicator stays alive and
            // re-applies highlight + focus.
            QVERIFY(write(dumpPayload,
                          R"([{"id":101,"type":"PipeWire:Interface:Node","info":{"state":"running","props":{"node.name":"xdph-streaming-101","media.class":"Video/Source"}}}])"));
            eventPeer->write("screencast>>1,1\n");
            eventPeer->flush();
            QTRY_VERIFY_WITH_TIMEOUT(focusCount.loadRelaxed() > focusAfterSession1, 1500);
            QVERIFY(highlightApplyCount.loadRelaxed() > highlightAfterSession1);
            QCOMPARE(finishedSpy.count(), 0);

            // Once the real stream actually ends and stays gone past emptyGraceMs, it exits cleanly.
            indicator.setEmptyGraceMs(250);
            QVERIFY(write(dumpPayload, "[]"));
            QTRY_COMPARE_WITH_TIMEOUT(finishedSpy.count(), 1, 2000);
            QVERIFY(!ShareSession::load(stateFile).has_value());
        }

        serverThread.quit();
        serverThread.wait();
    }

    void indicatorWaitsForBrowserConfirmSession2() {
        // When a Chromium browser (Brave/Chrome) requests a share, Session 1 is only
        // a preview thumbnail inside the browser's Share dialog. IndicatorBackend must
        // stay quiet on Session 1 (so it doesn't yank focus away from the Share button)
        // and activate immediately once Session 2 (new PipeWire node ID) starts.
        QTemporaryDir dir;
        const QString stateFile = dir.filePath("active.json");
        const QString dumpPayload = dir.filePath("pw-dump.json");
        QVERIFY(write(dumpPayload,
                      R"([{"id":80,"type":"PipeWire:Interface:Node","info":{"state":"running","props":{"node.name":"xdg-desktop-portal-hyprland","media.class":"Video/Source","media.name":"xdph-streaming-80"}}}])"));
        const QString fakeDump = fakeScript(dir.filePath("pw-dump"), "#!/bin/bash\ncat '" + dumpPayload.toUtf8() + "'\n");
        const QString fakeCli = fakeScript(dir.filePath("pw-cli"), "#!/bin/bash\nexit 0\n");

        QAtomicInt highlightApplyCount{0};
        QAtomicInt focusCount{0};
        QAtomicInt serverReady{0};
        const QString cmdSockPath = dir.filePath("cmd.sock");
        class MockCmdThread : public QThread {
        public:
            ~MockCmdThread() override {
                quit();
                wait();
            }
            QString path;
            QAtomicInt *count = nullptr;
            QAtomicInt *focus = nullptr;
            QAtomicInt *ready = nullptr;
            void run() override {
                QLocalServer server;
                if (!server.listen(path))
                    return;
                QObject::connect(&server, &QLocalServer::newConnection, &server, [&server, this]() {
                    while (auto *sock = server.nextPendingConnection()) {
                        QObject::connect(sock, &QLocalSocket::readyRead, sock, [sock, this]() {
                            const QByteArray cmd = sock->readAll();
                            if (cmd.contains("omashare-highlight-") && cmd.contains("enabled = true"))
                                count->fetchAndAddRelaxed(1);
                            if (cmd.contains("hl.dsp.focus"))
                                focus->fetchAndAddRelaxed(1);
                            if (cmd == "j/monitors")
                                sock->write(R"([{"id":0,"name":"DP-3","width":3840,"height":2160,"x":0,"y":0,"scale":1.0,"reserved":[0,26,0,0],"activeWorkspace":{"name":"2"},"focused":true}])");
                            else if (cmd == "j/workspaces" || cmd == "j/clients")
                                sock->write("[]");
                            else
                                sock->write("ok");
                            sock->flush();
                            sock->disconnectFromServer();
                        });
                        QObject::connect(sock, &QLocalSocket::disconnected, sock, &QObject::deleteLater);
                    }
                });
                ready->storeRelease(1);
                exec();
            }
        } serverThread;
        serverThread.path = cmdSockPath;
        serverThread.count = &highlightApplyCount;
        serverThread.focus = &focusCount;
        serverThread.ready = &serverReady;
        serverThread.start();
        QTRY_VERIFY(serverReady.loadAcquire() == 1);

        QLocalServer eventServer;
        QVERIFY(eventServer.listen(dir.filePath("events.sock")));

        ShareSession::ActiveShare share;
        share.type = "window";
        share.label = "Obsidian";
        share.appLabel = "Obsidian";
        share.windowAddress = 0x56416ca22c00ull;
        share.workspaceName = "3";
        share.monitorName = "DP-3";
        share.autoFocus = true;
        share.waitForBrowserConfirm = true;
        QVERIFY(ShareSession::save(share, stateFile));

        {
            IndicatorBackend indicator;
            indicator.setPathsForTesting(stateFile, cmdSockPath, eventServer.fullServerName(), fakeDump, fakeCli);
            indicator.setPollIntervalMs(60);
            indicator.setGracePeriodMs(2000);
            indicator.setEmptyGraceMs(250);

            QSignalSpy finishedSpy(&indicator, &IndicatorBackend::finished);
            QVERIFY(indicator.startLive());
            QTRY_VERIFY(eventServer.hasPendingConnections());
            QLocalSocket *eventPeer = eventServer.nextPendingConnection();

            // Session 1 (preview): must NOT jump focus or show pill yet.
            QTest::qWait(220);
            QVERIFY(!indicator.streamActive());
            QCOMPARE(focusCount.loadRelaxed(), 0);
            QCOMPARE(highlightApplyCount.loadRelaxed(), 0);
            QCOMPARE(finishedSpy.count(), 0);

            // Browser hands off from Session 1 to Session 2 (new PipeWire node ID 84):
            // indicator activates immediately and focuses/highlights the shared window.
            QVERIFY(write(dumpPayload,
                          R"([{"id":84,"type":"PipeWire:Interface:Node","info":{"state":"running","props":{"node.name":"xdg-desktop-portal-hyprland","media.class":"Video/Source","media.name":"xdph-streaming-84"}}}])"));
            eventPeer->write("screencast>>1,1\n");
            eventPeer->flush();
            QTRY_VERIFY_WITH_TIMEOUT(indicator.streamActive(), 1500);
            QCOMPARE(focusCount.loadRelaxed(), 1);
            QVERIFY(highlightApplyCount.loadRelaxed() >= 2);
            QCOMPARE(finishedSpy.count(), 0);
        }

        serverThread.quit();
        serverThread.wait();
    }

    void ensureIndicatorResumesFromLastShareOnRestoreToken() {
        QTemporaryDir dir;
        const QString stateFile = dir.filePath("active.json");
        const QString lastFile = dir.filePath("last.json");
        const QString dumpPayload = dir.filePath("pw-dump.json");
        QVERIFY(write(dumpPayload,
                      R"([{"id":99,"type":"PipeWire:Interface:Node","info":{"state":"running","props":{"node.name":"xdg-desktop-portal-hyprland","media.class":"Video/Source","media.name":"xdph-streaming-99"}}}])"));
        const QString fakeDump = fakeScript(dir.filePath("pw-dump"), "#!/bin/bash\ncat '" + dumpPayload.toUtf8() + "'\n");

        const QString cmdSockPath = dir.filePath("cmd.sock");
        QAtomicInt serverReady{0};
        class MockHyprThread : public QThread {
        public:
            ~MockHyprThread() override {
                quit();
                wait();
            }
            QString path;
            QAtomicInt *ready = nullptr;
            void run() override {
                QLocalServer server;
                if (!server.listen(path))
                    return;
                QObject::connect(&server, &QLocalServer::newConnection, &server, [&server]() {
                    while (auto *sock = server.nextPendingConnection()) {
                        QObject::connect(sock, &QLocalSocket::readyRead, sock, [sock]() {
                            const QByteArray cmd = sock->readAll();
                            if (cmd == "j/clients")
                                sock->write(R"([{"address":"0x56416ca22c00","class":"md.obsidian.Obsidian","title":"Goals","workspace":{"id":3,"name":"3","type":"normal"},"monitor":1,"at":[0,26],"size":[1920,1054],"floating":false,"fullscreen":0,"mapped":true,"hidden":false,"visible":true,"grouped":[],"focusHistoryID":1}])");
                            else
                                sock->write("[]");
                            sock->flush();
                            sock->disconnectFromServer();
                        });
                        QObject::connect(sock, &QLocalSocket::disconnected, sock, &QObject::deleteLater);
                    }
                });
                ready->storeRelease(1);
                exec();
            }
        } hyprThread;
        hyprThread.path = cmdSockPath;
        hyprThread.ready = &serverReady;
        hyprThread.start();
        QTRY_VERIFY(serverReady.loadAcquire() == 1);

        ShareSession::ActiveShare last;
        last.type = "window";
        last.label = "Goals";
        last.appLabel = "Obsidian";
        last.windowAddress = 0x56416ca22c00ull;
        last.workspaceName = "3";
        last.monitorName = "DP-3";
        last.autoFocus = true;
        last.waitForBrowserConfirm = true;
        QVERIFY(ShareSession::saveLast(last, lastFile));

        // When no active.json exists and a live portal stream appears (restore-token re-share),
        // prepareResumeForLiveStream populates active.json with waitForBrowserConfirm=false.
        QVERIFY(ShareSession::prepareResumeForLiveStream(stateFile, lastFile, cmdSockPath, fakeDump));
        const auto resumed = ShareSession::load(stateFile);
        QVERIFY(resumed.has_value());
        QCOMPARE(resumed->windowAddress, 0x56416ca22c00ull);
        QCOMPARE(resumed->waitForBrowserConfirm, false);

        // Calling again right away (within 3s fresh active.json window) is a safe no-op.
        QVERIFY(!ShareSession::prepareResumeForLiveStream(stateFile, lastFile, cmdSockPath, fakeDump));

        // Also test Chromium class detection helper.
        QVERIFY(Hypr::isChromiumBrowserClass("brave-browser"));
        QVERIFY(Hypr::isChromiumBrowserClass("google-chrome"));
        QVERIFY(!Hypr::isChromiumBrowserClass("firefox"));
        QVERIFY(!Hypr::isChromiumBrowserClass("teams-for-linux"));

        hyprThread.quit();
        hyprThread.wait();
    }

    void stopActiveSharesReturnsToCallerAndParsesDbusIntrospect() {
        // Verify D-Bus Introspection XML child-node parsing and sender extraction.
        const QString xml = QStringLiteral(
            "<node>"
            "<interface name=\"org.freedesktop.DBus.Introspectable\"/>"
            "<node name=\"1_47\"/>"
            "<node name=\"1_3170\"/>"
            "</node>");
        QCOMPARE(ShareSession::parseIntrospectChildNodes(xml), (QStringList{"1_47", "1_3170"}));
        QCOMPARE(ShareSession::dbusSenderFromSessionPath(
                     QStringLiteral("/org/freedesktop/portal/desktop/session/1_47/webrtc_session128944655")),
                 QStringLiteral(":1.47"));
        QCOMPARE(ShareSession::dbusSenderFromSessionPath(QStringLiteral("/unrelated/path")), QString());

        // Verify stopActiveShares returns focus to the initiating caller window and
        // does not falsely count `pw-cli destroy` errors that exit 0.
        QTemporaryDir dir;
        const QString stateFile = dir.filePath("active.json");
        const QString fakeDump = fakeScript(
            dir.filePath("pw-dump"),
            "#!/bin/bash\necho '[{\"id\":91,\"type\":\"PipeWire:Interface:Node\",\"info\":{\"state\":\"running\",\"props\":{\"node.name\":\"xdg-desktop-portal-hyprland\",\"media.name\":\"xdph-streaming-91\",\"media.class\":\"Video/Source\"}}}]'\n");
        const QString fakeCliErr = fakeScript(
            dir.filePath("pw-cli"),
            "#!/bin/bash\necho 'Error: \"destroy: permission denied\"' >&2\nexit 0\n");

        const QString cmdSockPath = dir.filePath("cmd.sock");
        QAtomicInt serverReady{0};
        QStringList receivedCmds;
        QMutex cmdsMutex;
        class MockStopHyprThread : public QThread {
        public:
            ~MockStopHyprThread() override {
                quit();
                wait();
            }
            QString path;
            QAtomicInt *ready = nullptr;
            QStringList *cmds = nullptr;
            QMutex *mutex = nullptr;
            void run() override {
                QLocalServer server;
                if (!server.listen(path))
                    return;
                QObject::connect(&server, &QLocalServer::newConnection, &server, [&server, this]() {
                    while (auto *sock = server.nextPendingConnection()) {
                        QObject::connect(sock, &QLocalSocket::readyRead, sock, [sock, this]() {
                            const QByteArray cmd = sock->readAll();
                            {
                                QMutexLocker lock(mutex);
                                cmds->push_back(QString::fromUtf8(cmd));
                            }
                            if (cmd == "j/clients")
                                sock->write(R"([{"address":"0x56416cf6c650","class":"brave-browser","title":"BlueSky - Brave","workspace":{"id":1,"name":"1","type":"normal"},"monitor":0,"at":[0,26],"size":[1920,1054],"floating":false,"fullscreen":0,"mapped":true,"hidden":false,"visible":true,"grouped":[],"focusHistoryID":0,"pid":3926},{"address":"0x56416cdca7e0","class":"brave-browser","title":"Meet - Brave","workspace":{"id":2,"name":"2","type":"normal"},"monitor":0,"at":[0,26],"size":[1920,1054],"floating":false,"fullscreen":0,"mapped":true,"hidden":false,"visible":true,"grouped":[],"focusHistoryID":1,"pid":3926},{"address":"0x56416d999999","class":"brave-browser","title":"meet.google.com is sharing a window.","workspace":{"id":-99,"name":"special:special","type":"special"},"monitor":0,"at":[100,100],"size":[420,48],"floating":true,"fullscreen":0,"mapped":true,"hidden":false,"visible":false,"grouped":[],"focusHistoryID":2,"pid":3926},{"address":"0x56416d888888","class":"brave-browser","title":"Bob is sharing a doc - Brave","workspace":{"id":1,"name":"1","type":"normal"},"monitor":0,"at":[0,26],"size":[1920,1054],"floating":false,"fullscreen":0,"mapped":true,"hidden":false,"visible":true,"grouped":[],"focusHistoryID":3,"pid":3926}])");
                            else if (cmd == "j/monitors" || cmd == "j/workspaces")
                                sock->write("[]");
                            else
                                sock->write("ok");
                            sock->flush();
                            sock->disconnectFromServer();
                        });
                        QObject::connect(sock, &QLocalSocket::disconnected, sock, &QObject::deleteLater);
                    }
                });
                ready->storeRelease(1);
                exec();
            }
        } hyprThread;
        hyprThread.path = cmdSockPath;
        hyprThread.ready = &serverReady;
        hyprThread.cmds = &receivedCmds;
        hyprThread.mutex = &cmdsMutex;
        hyprThread.start();
        QTRY_VERIFY(serverReady.loadAcquire() == 1);

        ShareSession::ActiveShare share;
        share.type = "window";
        share.label = "BlueSky - Brave";
        share.appLabel = "Brave";
        share.windowAddress = 0x56416cf6c650ull;
        share.workspaceName = "1";
        share.monitorName = "DP-3";
        share.callerWindowAddress = 0x56416cdca7e0ull;
        share.callerWorkspaceName = "2";
        share.callerMonitorName = "DP-3";
        share.callerPid = 3926;
        QVERIFY(ShareSession::save(share, stateFile));

        const auto loaded = ShareSession::load(stateFile);
        QVERIFY(loaded.has_value());
        QCOMPARE(loaded->callerWindowAddress, 0x56416cdca7e0ull);
        QCOMPARE(loaded->callerWorkspaceName, QString("2"));
        QCOMPARE(loaded->callerPid, 3926);

        const auto stopRes = ShareSession::stopActiveShares(stateFile, cmdSockPath, fakeDump, fakeCliErr);
        QCOMPARE(stopRes.closedBrowserIndicators, 1);
        QCOMPARE(stopRes.destroyedStreams, 0);
        QVERIFY(stopRes.clearedHighlight);
        QVERIFY(stopRes.clearedState);
        QVERIFY(stopRes.returnedToCaller);

        {
            QMutexLocker lock(&cmdsMutex);
            bool focusedCaller = false;
            bool closedIndicator = false;
            bool closedRegularTab = false;
            for (const QString &c : receivedCmds) {
                if (c.contains("hl.dsp.focus") && c.contains("0x56416cdca7e0"))
                    focusedCaller = true;
                if (c.contains("hl.dsp.window.close") && c.contains("0x56416d999999"))
                    closedIndicator = true;
                if (c.contains("hl.dsp.window.close") && c.contains("0x56416d888888"))
                    closedRegularTab = true;
            }
            QVERIFY(focusedCaller);
            QVERIFY(closedIndicator);
            QVERIFY(!closedRegularTab);
        }

        hyprThread.quit();
        hyprThread.wait();
    }

    void spawnDetachedCleanClosesInheritedNonCloexecPipes() {
        QTemporaryDir dir;
        const QString pidFile = dir.filePath("child.pid");

        // Simulate Hyprutils::OS::CProcess::runSync(), which creates pipes WITHOUT
        // O_CLOEXEC and leaves the extra write FD >= 3 open across exec().
        int pipeFds[2] = {-1, -1};
        QCOMPARE(::pipe(pipeFds), 0);
        QVERIFY(pipeFds[1] >= 3);

        QVERIFY(ShareSession::spawnDetachedClean(
            QStringLiteral("/bin/bash"),
            {QStringLiteral("-c"),
             QStringLiteral("echo $$ > '%1'; exec sleep 5").arg(pidFile)}));

        // Close parent's write end. If the detached grandchild leaked pipeFds[1],
        // poll() on pipeFds[0] would block for 5 seconds instead of seeing immediate EOF.
        ::close(pipeFds[1]);

        struct pollfd pfd{};
        pfd.fd = pipeFds[0];
        pfd.events = POLLIN | POLLHUP;
        const int ready = ::poll(&pfd, 1, 300);
        ::close(pipeFds[0]);
        QVERIFY2(ready == 1 && (pfd.revents & POLLHUP), "Detached child leaked non-CLOEXEC pipe FD >= 3");

        // Clean up the test sleep process.
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(pidFile), 1000);
        QFile f(pidFile);
        if (f.open(QIODevice::ReadOnly)) {
            const pid_t childPid = static_cast<pid_t>(f.readAll().trimmed().toLongLong());
            if (childPid > 1)
                ::kill(childPid, SIGTERM);
        }
    }

    void indicatorWindowLoadsAndRespondsToClicks() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        IndicatorBackend indicator;
        indicator.loadDemo(true);

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("shareIndicator", &indicator);
        engine.load(QUrl("qrc:/Indicator.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));

        auto *jumpBtn = item(window->contentItem(), "jumpButton");
        auto *stopBtn = item(window->contentItem(), "stopButton");
        auto *sharingLabel = item(window->contentItem(), "sharingLabel");
        QVERIFY(jumpBtn);
        QVERIFY(stopBtn);
        QVERIFY(sharingLabel);
        QVERIFY(jumpBtn->isVisible());
        QCOMPARE(sharingLabel->property("text").toString(), QString("Sharing Chromium"));

        QMetaObject::invokeMethod(jumpBtn, "clicked");
        QVERIFY(!indicator.isAway());
        QVERIFY(!jumpBtn->isVisible());

        QSignalSpy finishedSpy(&indicator, &IndicatorBackend::finished);
        QMetaObject::invokeMethod(stopBtn, "clicked");
        QCOMPARE(finishedSpy.count(), 1);

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }

    void pluginShareModelNeutralizesMarkupAndParsesState() {
        const QString jsPath = QFileInfo(QFINDTESTDATA("../plugin/clempe.screen-share/ShareModel.js")).absoluteFilePath();
        QFile file(jsPath);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QString code = QString::fromUtf8(file.readAll());
        code.replace(QStringLiteral(".pragma library"), QStringLiteral("// .pragma library"));

        QJSEngine js;
        const QJSValue evalRes = js.evaluate(code, jsPath);
        QVERIFY2(!evalRes.isError(), qPrintable(evalRes.toString()));

        const QJSValue neutralize = js.globalObject().property("neutralizeMarkup");
        QVERIFY(neutralize.isCallable());
        const QString safe = neutralize.call({QStringLiteral("<img src=\"https://example.invalid/tracker\"><b>Tab</b>\n\x07")}).toString();
        QVERIFY(!safe.contains('<'));
        QVERIFY(!safe.contains('>'));
        QVERIFY(!safe.contains('\n'));
        QVERIFY(safe.contains(QStringLiteral("Tab")));

        const QJSValue parse = js.globalObject().property("parseShareState");
        QVERIFY(parse.isCallable());
        const QJSValue ok = parse.call({QStringLiteral(R"({"type":"window","label":"<b>Docs</b>","appLabel":"Chromium","workspaceName":"2","monitorName":"DP-3"})")});
        QCOMPARE(ok.property("valid").toBool(), true);
        QCOMPARE(ok.property("type").toString(), QStringLiteral("window"));
        QCOMPARE(ok.property("appLabel").toString(), QStringLiteral("Chromium"));
        QCOMPARE(ok.property("workspaceName").toString(), QStringLiteral("2"));

        const QJSValue badType = parse.call({QStringLiteral(R"({"type":"exec","label":"bad"})")});
        QCOMPARE(badType.property("valid").toBool(), false);

        const QJSValue oversized = parse.call({QString(20000, 'a')});
        QCOMPARE(oversized.property("valid").toBool(), false);

        const QJSValue isPortal = js.globalObject().property("isPortalStreamNode");
        QVERIFY(isPortal.isCallable());
        QJSValue matchNode = js.newObject();
        matchNode.setProperty("name", "xdph-streaming-90210");
        QCOMPARE(isPortal.call({matchNode}).toBool(), true);
        // Real xdg-desktop-portal-hyprland 1.5 sets node.name="xdg-desktop-portal-hyprland"
        // and media.name="xdph-streaming-<id>" (with node.properties empty until bound).
        QJSValue xdphNode = js.newObject();
        xdphNode.setProperty("name", "xdg-desktop-portal-hyprland");
        QCOMPARE(isPortal.call({xdphNode}).toBool(), true);
        QJSValue xdphBoundNode = js.newObject();
        xdphBoundNode.setProperty("name", "portal-video");
        QJSValue xdphProps = js.newObject();
        xdphProps.setProperty("media.name", "xdph-streaming-809654");
        xdphProps.setProperty("media.class", "Video/Source");
        xdphBoundNode.setProperty("properties", xdphProps);
        QCOMPARE(isPortal.call({xdphBoundNode}).toBool(), true);
        QJSValue xdphAudioNode = js.newObject();
        xdphAudioNode.setProperty("name", "xdg-desktop-portal-hyprland");
        QJSValue xdphAudioProps = js.newObject();
        xdphAudioProps.setProperty("media.class", "Audio/Source");
        xdphAudioNode.setProperty("properties", xdphAudioProps);
        QCOMPARE(isPortal.call({xdphAudioNode}).toBool(), false);
        QJSValue otherNode = js.newObject();
        otherNode.setProperty("name", "alsa_input.mic");
        QCOMPARE(isPortal.call({otherNode}).toBool(), false);
    }
};

QTEST_MAIN(OmashareTests)
#include "omashare_tests.moc"
