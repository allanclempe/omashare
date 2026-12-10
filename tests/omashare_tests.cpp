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

#include <memory>

#include "backend.h"
#include "hyprland_state.h"
#include "preview_capture.h"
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

        // Expected window order:
        // WS 2 (active) first, with group [0x200 (tab 1/2), 0x201 (hidden tab 2/2)]
        // kept contiguous before zed (focus 1), then WS 1 (inactive), then special:qconsole.
        QCOMPARE(catalog.windows.size(), 5);
        QCOMPARE(catalog.windows[0].title, QString("Tab One"));
        QVERIFY(catalog.windows[0].isActiveWorkspace);
        QVERIFY(catalog.windows[0].isGrouped);
        QCOMPARE(catalog.windows[0].groupIndex, 1);
        QCOMPARE(catalog.windows[0].groupSize, 2);
        QVERIFY(!catalog.windows[0].isHiddenInGroup);

        QCOMPARE(catalog.windows[1].title, QString("Hidden Terminal"));
        QVERIFY(catalog.windows[1].isGrouped);
        QCOMPARE(catalog.windows[1].groupIndex, 2);
        QCOMPARE(catalog.windows[1].groupSize, 2);
        QVERIFY(catalog.windows[1].isHiddenInGroup);

        QCOMPARE(catalog.windows[2].title, QString("Editor"));
        QVERIFY(!catalog.windows[2].isGrouped);

        QCOMPARE(catalog.windows[3].title, QString("Signal"));
        QCOMPARE(catalog.windows[3].workspaceName, QString("1"));
        QVERIFY(!catalog.windows[3].isActiveWorkspace);

        QCOMPARE(catalog.windows[4].title, QString("Notes"));
        QVERIFY(catalog.windows[4].isSpecialWorkspace);

        // Workspaces sort: active WS 2 first, WS 1 second, special:qconsole last.
        QCOMPARE(catalog.workspaces.size(), 3);
        QCOMPARE(catalog.workspaces[0].name, QString("2"));
        QVERIFY(catalog.workspaces[0].isActive);
        QCOMPARE(catalog.workspaces[1].name, QString("1"));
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
};

QTEST_MAIN(OmashareTests)
#include "omashare_tests.moc"
