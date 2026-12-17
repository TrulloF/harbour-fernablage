#ifdef QT_QML_DEBUG
#include <QtQuick>
#endif

#include <sailfishapp.h>
#include <QGuiApplication>
#include <QQmlEngine>
#include <QQuickView>
#include <QtQml>
#include <sys/stat.h>

#include "rcloneinstaller.h"
#include "rclonemanager.h"

static RcloneInstaller* s_installer = nullptr;
static RcloneManager* s_manager = nullptr;

static QObject* installerProvider(QQmlEngine*, QJSEngine*)
{
    QQmlEngine::setObjectOwnership(s_installer, QQmlEngine::CppOwnership);
    return s_installer;
}

static QObject* managerProvider(QQmlEngine*, QJSEngine*)
{
    QQmlEngine::setObjectOwnership(s_manager, QQmlEngine::CppOwnership);
    return s_manager;
}

Q_DECL_EXPORT int main(int argc, char* argv[])
{
    // the launcher hands the app umask 0: keep keys, config and cache private
    umask(077);
    QScopedPointer<QGuiApplication> app(SailfishApp::application(argc, argv));
    s_installer = new RcloneInstaller(app.data());
    s_manager = new RcloneManager(s_installer, app.data());
    qmlRegisterSingletonType<RcloneInstaller>("harbour.fernablage", 1, 0, "Installer", installerProvider);
    qmlRegisterSingletonType<RcloneManager>("harbour.fernablage", 1, 0, "Rclone", managerProvider);

    // mounts stay after the app closes; an idle rclone service is stopped
    QObject::connect(app.data(), &QCoreApplication::aboutToQuit, s_manager, &RcloneManager::shutdown);

    QScopedPointer<QQuickView> view(SailfishApp::createView());
    view->setSource(SailfishApp::pathToMainQml());
    view->show();
    return app->exec();
}
