#pragma once

#include "hyprland_state.h"

#include <QColor>
#include <QHash>
#include <QImage>
#include <QMutex>
#include <QObject>
#include <QQuickImageProvider>
#include <QString>
#include <QThread>
#include <QVector>
#include <atomic>
#include <memory>

class PreviewStore {
public:
    void setImage(const QString &key, const QImage &image);
    QImage image(const QString &key) const;
    bool hasImage(const QString &key) const;
    void clear();

private:
    mutable QMutex m_mutex;
    QHash<QString, QImage> m_images;
};

// Serves captured thumbnails to QML as `image://preview/<key>?v=<revision>`.
class PreviewImageProvider : public QQuickImageProvider {
public:
    explicit PreviewImageProvider(std::shared_ptr<PreviewStore> store);
    QImage requestImage(const QString &id, QSize *size, const QSize &requestedSize) override;

private:
    std::shared_ptr<PreviewStore> m_store;
};

// Resolves application icons from installed .desktop files and the active icon
// theme, served to QML as `image://appicon/<windowClass>`.
class AppIconProvider : public QQuickImageProvider {
public:
    AppIconProvider();
    QImage requestImage(const QString &id, QSize *size, const QSize &requestedSize) override;

    static QString resolveIconName(const QString &windowClass);

private:
    QMutex m_mutex;
    QHash<QString, QString> m_iconCache;
};

struct CaptureRequest {
    enum class Kind { Window, Output, Workspace };
    Kind kind = Kind::Window;
    QString previewKey;
    quint64 windowAddress = 0;
    QString windowClass;
    QString windowTitle;
    QString name; // output name or workspace name
};

// Runs Wayland ext-image-copy-capture-v1 preview captures off the GUI thread,
// with strict per-frame timeouts so a hidden or stalled window never blocks
// other thumbnails.
class PreviewCaptureManager : public QObject {
    Q_OBJECT

public:
    explicit PreviewCaptureManager(std::shared_ptr<PreviewStore> store, QObject *parent = nullptr);
    ~PreviewCaptureManager() override;

    void startCapture(const Hypr::Catalog &catalog);
    void cancel();

    static void populateDemoPreviews(PreviewStore &store, const Hypr::Catalog &catalog, const QColor &background,
                                     const QColor &foreground, const QColor &accent);

signals:
    void previewReady(const QString &key);
    void finished();

private:
    std::shared_ptr<PreviewStore> m_store;
    std::shared_ptr<std::atomic_bool> m_cancelToken;
    QThread *m_thread = nullptr;
};
