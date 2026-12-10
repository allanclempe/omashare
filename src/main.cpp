// omashare — Hyprland screen, workspace, window, and region share picker for Omarchy.

#include <LayerShellQt/Window>

#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QGuiApplication>
#include <QIcon>
#include <QKeySequence>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QScreen>
#include <QTimer>
#include <QUrl>

#include <cstdio>
#include <cstring>
#include <memory>

#include "backend.h"
#include "preview_capture.h"
#include "theme.h"
#include "translator.h"

namespace {

bool isHeadlessFlag(int argc, char *argv[]) {
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0
            || std::strcmp(argv[i], "--version") == 0 || std::strcmp(argv[i], "-v") == 0) {
            return true;
        }
    }
    return false;
}

QScreen *findTargetScreen(const QString &focusedMonitorName) {
    if (!focusedMonitorName.isEmpty()) {
        for (QScreen *screen : QGuiApplication::screens()) {
            if (screen && screen->name() == focusedMonitorName)
                return screen;
        }
    }
    return QGuiApplication::primaryScreen();
}

} // namespace

int main(int argc, char *argv[]) {
    if (isHeadlessFlag(argc, argv) && !qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");

    QGuiApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("omashare"));
    app.setApplicationVersion(QStringLiteral("0.1.0"));
    app.setDesktopFileName(QStringLiteral("omashare"));
    app.setWindowIcon(QIcon::fromTheme(QStringLiteral("omashare"), QIcon(QStringLiteral(":/omashare.svg"))));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Hyprland screen share picker for Omarchy"));
    parser.addHelpOption();
    parser.addVersionOption();

    QCommandLineOption allowTokenOpt(QStringLiteral("allow-token"),
                                     QStringLiteral("Enable restore token sharing by default."));
    QCommandLineOption demoOpt(QStringLiteral("demo"),
                               QStringLiteral("Populate with synthetic windows, monitors, and workspaces."));
    QCommandLineOption windowedOpt(QStringLiteral("windowed"),
                                   QStringLiteral("Open as a regular window instead of a Wayland layer-shell overlay."));
    parser.addOption(allowTokenOpt);
    parser.addOption(demoOpt);
    parser.addOption(windowedOpt);
    parser.process(app);

    QQuickStyle::setStyle(QStringLiteral("Material"));

    Translator translator;
    app.installTranslator(&translator);

    Theme theme;
    auto previewStore = std::make_shared<PreviewStore>();
    Backend backend(previewStore);

    const QString lookShot = qEnvironmentVariable("OMARCHY_LOOK_SCREENSHOT");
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

    if (lookShot.isEmpty()) {
        QObject::connect(&backend, &Backend::selectionCommitted, &app, [](const QString &line) {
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

    return app.exec();
}
