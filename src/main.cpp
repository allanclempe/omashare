// omashare — Hyprland screen, workspace, window, and region share picker for Omarchy.

#include <LayerShellQt/Window>

#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QGuiApplication>
#include <QIcon>
#include <QJsonDocument>
#include <QKeySequence>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QScreen>
#include <QSocketNotifier>
#include <QTimer>
#include <QUrl>

#include <csignal>
#include <cstdio>
#include <cstring>
#include <memory>
#include <sys/socket.h>
#include <unistd.h>

#include "backend.h"
#include "hyprland_state.h"
#include "indicator_backend.h"
#include "preview_capture.h"
#include "share_session.h"
#include "theme.h"
#include "translator.h"

namespace {

int g_sigFd[2] = {-1, -1};

void handleUnixSignal(int) {
    if (g_sigFd[0] >= 0) {
        const char b = 1;
        const ssize_t ignored = ::write(g_sigFd[0], &b, sizeof(b));
        (void)ignored;
    }
}

void installSignalQuitHandler(QCoreApplication &app) {
    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, g_sigFd) != 0)
        return;
    auto *notifier = new QSocketNotifier(g_sigFd[1], QSocketNotifier::Read, &app);
    QObject::connect(notifier, &QSocketNotifier::activated, &app, [notifier]() {
        notifier->setEnabled(false);
        char b = 0;
        const ssize_t ignored = ::read(g_sigFd[1], &b, sizeof(b));
        (void)ignored;
        QCoreApplication::quit();
    });
    std::signal(SIGTERM, handleUnixSignal);
    std::signal(SIGINT, handleUnixSignal);
}

bool isHeadlessFlag(int argc, char *argv[]) {
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0
            || std::strcmp(argv[i], "--version") == 0 || std::strcmp(argv[i], "-v") == 0
            || std::strcmp(argv[i], "--stop") == 0 || std::strcmp(argv[i], "--focus-active") == 0
            || std::strcmp(argv[i], "--status") == 0 || std::strcmp(argv[i], "--ensure-indicator") == 0) {
            return true;
        }
    }
    return false;
}

QScreen *findTargetScreen(const QString &monitorName) {
    if (!monitorName.isEmpty()) {
        for (QScreen *screen : QGuiApplication::screens()) {
            if (screen && screen->name() == monitorName)
                return screen;
        }
    }
    return QGuiApplication::primaryScreen();
}

bool isVividRed(const QColor &c) {
    if (!c.isValid())
        return false;
    const int hue = c.hsvHue();
    const bool redHue = (hue >= 0 && (hue <= 22 || hue >= 335));
    return redHue && c.hsvSaturationF() >= 0.45 && c.valueF() >= 0.55;
}

QColor themeRedColor(const Theme &theme) {
    const QColor red = theme.colors().value(QStringLiteral("red")).value<QColor>();
    if (isVividRed(red))
        return red;
    const QColor brightRed = theme.colors().value(QStringLiteral("bright_red")).value<QColor>();
    if (isVividRed(brightRed))
        return brightRed;
    return QColor(QStringLiteral("#ff3b30"));
}

void setupLookCapture(QGuiApplication &app, QQmlApplicationEngine &engine, QQuickWindow *window,
                      const QString &lookShot) {
    const QStringList size = qEnvironmentVariable("OMARCHY_LOOK_SIZE").split('x');
    if (size.size() == 2)
        window->resize(size[0].toInt(), size[1].toInt());
    const QStringList keys = qEnvironmentVariable("OMARCHY_LOOK_KEYS").split(' ', Qt::SkipEmptyParts);
    for (int i = 0; i < keys.size(); ++i) {
        QTimer::singleShot(800 + i * 300, &app, [&engine, key = QKeySequence(keys[i])] {
            for (QObject *shortcut : engine.rootObjects().constFirst()->findChildren<QObject *>()) {
                if (qstrcmp(shortcut->metaObject()->className(), "QQuickShortcut") == 0
                    && shortcut->property("enabled").toBool()
                    && QKeySequence(shortcut->property("sequence").toString()) == key) {
                    QMetaObject::invokeMethod(shortcut, "activated");
                    break;
                }
            }
        });
    }
    const int delay = qEnvironmentVariableIsSet("OMARCHY_LOOK_DELAY_MS")
        ? qEnvironmentVariableIntValue("OMARCHY_LOOK_DELAY_MS")
        : 1500;
    QTimer::singleShot(800 + keys.size() * 300 + delay, &app, [window, lookShot] {
        window->grabWindow().save(lookShot);
        QCoreApplication::quit();
    });
}

int runIndicatorMode(QGuiApplication &app, bool useDemo, bool demoAway, bool windowed, const QString &lookShot) {
    installSignalQuitHandler(app);
    // Keep the event loop alive across any layer-shell hide/reconfigure;
    // exit is driven explicitly by IndicatorBackend::finished or Unix signals.
    app.setQuitOnLastWindowClosed(false);
    QQuickStyle::setStyle(QStringLiteral("Material"));

    Translator translator;
    app.installTranslator(&translator);

    Theme theme;
    IndicatorBackend indicator;

    const bool useLayerShell = app.platformName().startsWith(QStringLiteral("wayland")) && !windowed && lookShot.isEmpty();
    indicator.setLayerShellMode(useLayerShell);

    auto syncHighlightColors = [&theme, &indicator]() {
        const QColor red = themeRedColor(theme);
        indicator.setHighlightColors(red, red.lighter(118));
    };
    syncHighlightColors();
    QObject::connect(&theme, &Theme::changed, &indicator, syncHighlightColors);

    const bool loadDemoState = useDemo || (!lookShot.isEmpty() && !ShareSession::load().has_value());
    if (loadDemoState) {
        indicator.loadDemo(demoAway);
    } else if (!indicator.startLive()) {
        return 0;
    }

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    engine.rootContext()->setContextProperty(QStringLiteral("translator"), &translator);
    engine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
    engine.rootContext()->setContextProperty(QStringLiteral("shareIndicator"), &indicator);
    engine.load(QUrl(QStringLiteral("qrc:/Indicator.qml")));
    if (engine.rootObjects().isEmpty())
        return 1;

    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    if (!window)
        return 1;

    if (useLayerShell) {
        auto *layer = LayerShellQt::Window::get(window);
        QScreen *currentScreen = findTargetScreen(indicator.targetMonitorName());
        if (currentScreen)
            window->setScreen(currentScreen);

        if (layer) {
            layer->setLayer(LayerShellQt::Window::LayerOverlay);
            layer->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityNone);
            layer->setActivateOnShow(false);
            layer->setCloseOnDismissed(false);
            layer->setScope(QStringLiteral("omashare-indicator"));
            layer->setExclusiveZone(-1);
            layer->setAnchors(LayerShellQt::Window::Anchors(LayerShellQt::Window::AnchorTop
                                                            | LayerShellQt::Window::AnchorLeft));
            layer->setDesiredSize(window->size());
            layer->setMargins(QMargins(indicator.pillX(), indicator.pillY(), 0, 0));
            if (currentScreen)
                layer->setScreen(currentScreen);
            else
                layer->setWantsToBeOnActiveScreen(true);
        }

        auto applyPlacement = [window, layer, &indicator, currentScreen]() mutable {
            if (!layer)
                return;
            QScreen *nextScreen = findTargetScreen(indicator.targetMonitorName());
            const bool screenChanged = nextScreen && nextScreen != currentScreen;
            const QMargins nextMargins(indicator.pillX(), indicator.pillY(), 0, 0);
            const QSize nextSize = window->size();

            if (screenChanged && window->isVisible()) {
                window->hide();
                currentScreen = nextScreen;
                window->setScreen(nextScreen);
                layer->setScreen(nextScreen);
                layer->setDesiredSize(nextSize);
                layer->setMargins(nextMargins);
                window->show();
                return;
            }
            if (screenChanged) {
                currentScreen = nextScreen;
                window->setScreen(nextScreen);
                layer->setScreen(nextScreen);
            }
            if (layer->desiredSize() != nextSize)
                layer->setDesiredSize(nextSize);
            if (layer->margins() != nextMargins)
                layer->setMargins(nextMargins);
            window->requestUpdate();
        };

        QObject::connect(&indicator, &IndicatorBackend::placementChanged, window, applyPlacement);
        QObject::connect(window, &QWindow::widthChanged, window, applyPlacement);
        QObject::connect(window, &QWindow::heightChanged, window, applyPlacement);

        auto showWhenActive = [window, &indicator, applyPlacement]() mutable {
            if (indicator.streamActive() && !window->isVisible()) {
                applyPlacement();
                window->show();
            }
        };
        QObject::connect(&indicator, &IndicatorBackend::streamActiveChanged, window, showWhenActive);
        showWhenActive();
    }

    if (lookShot.isEmpty()) {
        QObject::connect(&indicator, &IndicatorBackend::finished, &app, &QCoreApplication::quit);
    } else {
        setupLookCapture(app, engine, window, lookShot);
    }

    return app.exec();
}

} // namespace

int main(int argc, char *argv[]) {
    const bool hadOriginalQpa = qEnvironmentVariableIsSet("QT_QPA_PLATFORM");
    const QByteArray originalQpa = qgetenv("QT_QPA_PLATFORM");
    if (isHeadlessFlag(argc, argv))
        qputenv("QT_QPA_PLATFORM", "offscreen");

    QGuiApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("omashare"));
    app.setApplicationVersion(QStringLiteral("0.2.0"));
    app.setDesktopFileName(QStringLiteral("omashare"));
    app.setWindowIcon(QIcon::fromTheme(QStringLiteral("omashare"), QIcon(QStringLiteral(":/omashare.svg"))));
    // Static UI chrome has no zoomed or rotated text; use FreeType-hinted native
    // glyph rasterization instead of Qt Quick's distance-field (SDF) renderer,
    // which blurs small bold labels (especially variable fonts at 1x display scale).
    QQuickWindow::setTextRenderType(QQuickWindow::NativeTextRendering);

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Hyprland screen share picker and active-share controller for Omarchy"));
    parser.addHelpOption();
    parser.addVersionOption();

    QCommandLineOption allowTokenOpt(QStringLiteral("allow-token"),
                                     QStringLiteral("Enable restore token sharing by default."));
    QCommandLineOption demoOpt(QStringLiteral("demo"),
                               QStringLiteral("Populate with synthetic windows, monitors, and workspaces."));
    QCommandLineOption windowedOpt(QStringLiteral("windowed"),
                                   QStringLiteral("Open as a regular window instead of a Wayland layer-shell overlay."));
    QCommandLineOption indicatorOpt(QStringLiteral("indicator"),
                                    QStringLiteral("Run the floating active screen-share indicator pill."));
    QCommandLineOption awayOpt(QStringLiteral("away"),
                               QStringLiteral("With --indicator --demo, show the away state with Jump button."));
    QCommandLineOption noFocusOpt(QStringLiteral("no-focus"),
                                  QStringLiteral("Do not auto-focus the shared target in Hyprland after selection."));
    QCommandLineOption noIndicatorOpt(QStringLiteral("no-indicator"),
                                      QStringLiteral("Do not launch the highlight and floating indicator after selection."));
    QCommandLineOption stopOpt(QStringLiteral("stop"),
                               QStringLiteral("Stop all active portal screen shares and clear highlights."));
    QCommandLineOption focusActiveOpt(QStringLiteral("focus-active"),
                                      QStringLiteral("Jump to the currently shared window, workspace, or display."));
    QCommandLineOption statusOpt(QStringLiteral("status"),
                                 QStringLiteral("Report whether a portal screen share is active."));
    QCommandLineOption ensureIndicatorOpt(QStringLiteral("ensure-indicator"),
                                          QStringLiteral("Start the indicator from the last selected target if a portal share resumed via restore token."));
    QCommandLineOption jsonOpt(QStringLiteral("json"),
                               QStringLiteral("Format --status or --stop output as JSON."));

    parser.addOption(allowTokenOpt);
    parser.addOption(demoOpt);
    parser.addOption(windowedOpt);
    parser.addOption(indicatorOpt);
    parser.addOption(awayOpt);
    parser.addOption(noFocusOpt);
    parser.addOption(noIndicatorOpt);
    parser.addOption(stopOpt);
    parser.addOption(focusActiveOpt);
    parser.addOption(statusOpt);
    parser.addOption(ensureIndicatorOpt);
    parser.addOption(jsonOpt);
    parser.process(app);

    if (parser.isSet(ensureIndicatorOpt)) {
        if (ShareSession::prepareResumeForLiveStream()) {
            // Restore original QT_QPA_PLATFORM so the detached indicator connects
            // to Wayland instead of inheriting our headless "offscreen" override.
            if (hadOriginalQpa)
                qputenv("QT_QPA_PLATFORM", originalQpa);
            else
                qunsetenv("QT_QPA_PLATFORM");
            ShareSession::spawnDetachedClean(QCoreApplication::applicationFilePath(),
                                             {QStringLiteral("--indicator")});
        }
        return 0;
    }

    if (parser.isSet(stopOpt)) {
        const auto res = ShareSession::stopActiveShares();
        if (parser.isSet(jsonOpt)) {
            QJsonObject obj;
            obj.insert(QStringLiteral("closedBrowserIndicators"), res.closedBrowserIndicators);
            obj.insert(QStringLiteral("closedPortalSessions"), res.closedPortalSessions);
            obj.insert(QStringLiteral("destroyedStreams"), res.destroyedStreams);
            obj.insert(QStringLiteral("clearedState"), res.clearedState);
            obj.insert(QStringLiteral("clearedHighlight"), res.clearedHighlight);
            obj.insert(QStringLiteral("returnedToCaller"), res.returnedToCaller);
            const QByteArray out = QJsonDocument(obj).toJson(QJsonDocument::Compact) + '\n';
            std::fwrite(out.constData(), 1, static_cast<size_t>(out.size()), stdout);
        }
        return 0;
    }

    if (parser.isSet(focusActiveOpt)) {
        const auto saved = ShareSession::load();
        if (!saved.has_value())
            return 1;
        return ShareSession::focusTarget(*saved) ? 0 : 1;
    }

    if (parser.isSet(statusOpt)) {
        const QJsonObject status = ShareSession::buildStatusJson();
        const bool active = status.value(QStringLiteral("active")).toBool(false);
        if (parser.isSet(jsonOpt)) {
            const QByteArray out = QJsonDocument(status).toJson(QJsonDocument::Compact) + '\n';
            std::fwrite(out.constData(), 1, static_cast<size_t>(out.size()), stdout);
            return 0;
        }
        const QString label = status.value(QStringLiteral("label")).toString();
        const QByteArray out = active
            ? (label.isEmpty() ? QByteArrayLiteral("active\n")
                               : (QStringLiteral("active: ") + label + QLatin1Char('\n')).toUtf8())
            : QByteArrayLiteral("inactive\n");
        std::fwrite(out.constData(), 1, static_cast<size_t>(out.size()), stdout);
        return active ? 0 : 1;
    }

    const QString lookShot = qEnvironmentVariable("OMARCHY_LOOK_SCREENSHOT");
    if (parser.isSet(indicatorOpt))
        return runIndicatorMode(app, parser.isSet(demoOpt), parser.isSet(awayOpt), parser.isSet(windowedOpt), lookShot);

    installSignalQuitHandler(app);
    QQuickStyle::setStyle(QStringLiteral("Material"));

    Translator translator;
    app.installTranslator(&translator);

    Theme theme;
    auto previewStore = std::make_shared<PreviewStore>();
    Backend backend(previewStore);

    const bool useDemo = parser.isSet(demoOpt)
        || (!lookShot.isEmpty() && !qEnvironmentVariableIsSet("XDPH_WINDOW_SHARING_LIST"));
    const bool useLayerShell = app.platformName().startsWith(QStringLiteral("wayland"))
        && !parser.isSet(windowedOpt) && lookShot.isEmpty();

    backend.setLayerShellMode(useLayerShell);
    if (useDemo) {
        backend.loadDemo(parser.isSet(allowTokenOpt), theme.background(), theme.foreground(), theme.accent());
    } else {
        const bool enableCapture = app.platformName().startsWith(QStringLiteral("wayland"));
        backend.loadFromEnvironment(parser.isSet(allowTokenOpt), enableCapture);
    }

    QQmlApplicationEngine engine;
    QObject::connect(&translator, &Translator::changed, &engine, &QQmlEngine::retranslate);
    engine.addImageProvider(QStringLiteral("preview"), new PreviewImageProvider(previewStore));
    engine.addImageProvider(QStringLiteral("appicon"), new AppIconProvider());
    engine.rootContext()->setContextProperty(QStringLiteral("translator"), &translator);
    engine.rootContext()->setContextProperty(QStringLiteral("theme"), &theme);
    engine.rootContext()->setContextProperty(QStringLiteral("backend"), &backend);
    engine.load(QUrl(QStringLiteral("qrc:/Main.qml")));
    if (engine.rootObjects().isEmpty())
        return 1;

    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    if (!window)
        return 1;

    if (useLayerShell) {
        QScreen *targetScreen = findTargetScreen(backend.focusedMonitorName());
        if (targetScreen)
            window->setScreen(targetScreen);

        if (auto *layer = LayerShellQt::Window::get(window)) {
            layer->setLayer(LayerShellQt::Window::LayerOverlay);
            layer->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityExclusive);
            layer->setScope(QStringLiteral("omashare"));
            layer->setExclusiveZone(-1);
            layer->setAnchors(LayerShellQt::Window::Anchors(LayerShellQt::Window::AnchorTop
                                                            | LayerShellQt::Window::AnchorBottom
                                                            | LayerShellQt::Window::AnchorLeft
                                                            | LayerShellQt::Window::AnchorRight));
            if (targetScreen)
                layer->setScreen(targetScreen);
            else
                layer->setWantsToBeOnActiveScreen(true);
        }
        window->show();
        window->requestActivate();
    }

    QObject::connect(&backend, &Backend::hideWindowForRegion, window, [window]() { window->hide(); });
    QObject::connect(&backend, &Backend::restoreWindowAfterRegion, window, [window]() {
        window->show();
        window->requestActivate();
    });

    const bool autoFocus = !parser.isSet(noFocusOpt);
    const bool launchIndicator = !parser.isSet(noIndicatorOpt);

    if (lookShot.isEmpty()) {
        QObject::connect(&backend, &Backend::selectionCommitted, &app,
                         [&backend, window, useDemo, autoFocus, launchIndicator](const QString &line) {
                             if (!useDemo) {
                                 window->hide();
                                 ShareSession::ActiveShare share = backend.lastCommittedShare();
                                 share.autoFocus = autoFocus;
                                 if (share.isValid()) {
                                     if (const auto previous = ShareSession::load()) {
                                         if (previous->indicatorPid > 0)
                                             ShareSession::terminateIndicatorProcess(previous->indicatorPid);
                                         Hypr::clearWindowHighlight(previous->windowAddress);
                                     }
                                     ShareSession::save(share);
                                     ShareSession::saveLast(share);

                                     if (launchIndicator) {
                                         // Close all inherited FDs >= 3 (including pipes leaked by
                                         // xdg-desktop-portal-hyprland's Hyprutils::CProcess::runSync)
                                         // so the portal receives our stdout EOF immediately.
                                         // Focus, highlight, and the pill activate once the real
                                         // PipeWire stream starts running.
                                         ShareSession::spawnDetachedClean(QCoreApplication::applicationFilePath(),
                                                                          {QStringLiteral("--indicator")});
                                     } else if (autoFocus) {
                                         ShareSession::focusTarget(share);
                                     }
                                 }
                             }

                             const QByteArray bytes = (line + QLatin1Char('\n')).toUtf8();
                             std::fwrite(bytes.constData(), 1, static_cast<size_t>(bytes.size()), stdout);
                             std::fflush(stdout);
                             QCoreApplication::quit();
                         });
        QObject::connect(&backend, &Backend::canceledChanged, &app, [&backend]() {
            if (backend.canceled())
                QCoreApplication::quit();
        });
    } else {
        setupLookCapture(app, engine, window, lookShot);
    }

    return app.exec();
}
