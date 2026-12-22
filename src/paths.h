#ifndef PATHS_H
#define PATHS_H

#include <QDir>
#include <QString>

// Fixed paths: the systemd user unit (systemd/harbour-fernablage-rclone.service)
// uses the same ones, so they must not depend on QStandardPaths. They are the
// folders QStandardPaths gives our other apps (github/CLAUDE.md, "Folders").
namespace Paths {
inline QString dataDir() { return QDir::homePath() + QStringLiteral("/.local/share/io.github.trullof/harbour-fernablage"); }
// up to 0.1.20, see migrateFolders() in harbour-fernablage.cpp
inline QString oldDataDir() { return QDir::homePath() + QStringLiteral("/.local/share/harbour-fernablage"); }
inline QString rcloneBin() { return dataDir() + QStringLiteral("/rclone"); }
inline QString versionFile() { return dataDir() + QStringLiteral("/rclone.version"); }
inline QString shimDir() { return dataDir() + QStringLiteral("/bin"); }
inline QString envFile() { return dataDir() + QStringLiteral("/rcd.env"); }
inline QString configFile() { return dataDir() + QStringLiteral("/rclone.conf"); }
// holds files that are not uploaded yet: never delete it automatically, and
// so not in ~/.cache, which cleaners may empty
inline QString cacheDir() { return dataDir() + QStringLiteral("/cache"); }
inline QString settingsFile() { return QDir::homePath() + QStringLiteral("/.config/io.github.trullof/harbour-fernablage/harbour-fernablage.conf"); }
inline QString unitName() { return QStringLiteral("harbour-fernablage-rclone.service"); }
// runs the app with FERNABLAGE_AUTOMOUNT=1 after login; enabled while a remote wants it
inline QString autoMountUnit() { return QStringLiteral("harbour-fernablage-automount.service"); }
}

#endif
