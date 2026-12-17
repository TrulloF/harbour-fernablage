#ifdef QT_QML_DEBUG
#include <QtQuick>
#endif

#include <sailfishapp.h>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QQmlEngine>
#include <QQuickView>
#include <QtQml>
#include <sys/stat.h>
#include <QDateTime>
#include <QFile>
#include "paths.h"

// automount runs without a terminal and the journal is not readable for the
// user: keep its messages in a small log file (overwritten on each run)
static void automountLog(QtMsgType, const QMessageLogContext&, const QString& msg)
{
    QFile f(Paths::dataDir() + QStringLiteral("/automount.log"));
    if (f.open(QIODevice::Append)) {
        f.write(QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss ")).toUtf8() + msg.toUtf8() + '\n');
    }
}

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

    if (qgetenv("FERNABLAGE_AUTOMOUNT") == "1") {
        // Run by harbour-fernablage-automount.service after login, without a
        // window. Sailfish Secrets on the J2 identifies an app by its command
        // line: an argument like "--automount" made it a different app that
        // was refused the config key (tested 2026-12-17). So the mode comes
        // from the environment and the command line stays
        // "/usr/bin/harbour-fernablage", exactly as when the app is opened.
        QFile::remove(Paths::dataDir() + QStringLiteral("/automount.log"));
        qInstallMessageHandler(automountLog);
        qInfo("fernablage automount: started");
        // No display: at boot the automount unit starts before lipstick and
        // the boosters ("Failed to create display" with the silica booster,
        // 2026-12-17). Under a booster an application object exists already.
        QScopedPointer<QCoreApplication> own;
        QCoreApplication* app = QCoreApplication::instance();
        if (!app) {
            own.reset(new QCoreApplication(argc, argv));
            app = own.data();
        }
        RcloneInstaller installer;
        RcloneManager manager(&installer);
        QObject::connect(&manager, &RcloneManager::autoMountFinished, app, &QCoreApplication::quit,
                         Qt::QueuedConnection);
        QObject::connect(&manager, &RcloneManager::lastErrorChanged, [&manager]() {
            if (!manager.lastError().isEmpty())
                qWarning("fernablage automount: %s", qPrintable(manager.lastError()));
        });
        QObject::connect(&manager, &RcloneManager::configStateChanged, [&manager]() {
            qInfo("fernablage automount: credentials %s", qPrintable(manager.configState()));
        });
        manager.runAutoMount();
        return app->exec();
    }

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
