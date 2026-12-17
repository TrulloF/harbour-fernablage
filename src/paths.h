#ifndef PATHS_H
#define PATHS_H

#include <QDir>
#include <QString>

// Fixed paths: the systemd user unit (systemd/harbour-fernablage-rclone.service)
// uses the same ones, so they must not depend on QStandardPaths.
namespace Paths {
inline QString dataDir() { return QDir::homePath() + QStringLiteral("/.local/share/harbour-fernablage"); }
inline QString rcloneBin() { return dataDir() + QStringLiteral("/rclone"); }
inline QString versionFile() { return dataDir() + QStringLiteral("/rclone.version"); }
inline QString shimDir() { return dataDir() + QStringLiteral("/bin"); }
inline QString envFile() { return dataDir() + QStringLiteral("/rcd.env"); }
inline QString configFile() { return dataDir() + QStringLiteral("/rclone.conf"); }
// holds files that are not uploaded yet: never delete it automatically
inline QString cacheDir() { return dataDir() + QStringLiteral("/cache"); }
inline QString settingsFile() { return dataDir() + QStringLiteral("/fernablage.ini"); }
inline QString unitName() { return QStringLiteral("harbour-fernablage-rclone.service"); }
// runs the app with FERNABLAGE_AUTOMOUNT=1 after login; enabled while a remote wants it
inline QString autoMountUnit() { return QStringLiteral("harbour-fernablage-automount.service"); }
}

#endif
