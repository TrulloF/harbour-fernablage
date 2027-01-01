#ifndef RCLONEMANAGER_H
#define RCLONEMANAGER_H

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QSet>
#include <QSettings>
#include <QTimer>
#include <QVariantList>

#include "rcclient.h"
#include "secretstore.h"

class RcloneInstaller;

// QML singleton "Rclone": runs "rclone rcd" as a systemd user unit and
// manages the remotes and their FUSE mounts through its rc API.
class RcloneManager : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool installed READ installed NOTIFY installedChanged)
    Q_PROPERTY(QString version READ version NOTIFY installedChanged)
    Q_PROPERTY(bool daemonRunning READ daemonRunning NOTIFY daemonRunningChanged)
    Q_PROPERTY(bool starting READ starting NOTIFY startingChanged)
    Q_PROPERTY(QVariantList remotes READ remotes NOTIFY remotesChanged)
    Q_PROPERTY(int mountedCount READ mountedCount NOTIFY remotesChanged)
    Q_PROPERTY(int pendingUploads READ pendingUploads NOTIFY remotesChanged)
    Q_PROPERTY(int failedUploads READ failedUploads NOTIFY remotesChanged)
    Q_PROPERTY(QString mountBase READ mountBase WRITE setMountBase NOTIFY mountBaseChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
    Q_PROPERTY(bool authorizing READ authorizing NOTIFY authorizingChanged)
    // "" (not known yet), "encrypted", "locked" (key not readable),
    // "pending" (plain, encrypted once nothing is mounted), "unavailable" (no Secrets)
    Q_PROPERTY(QString configState READ configState NOTIFY configStateChanged)
    Q_PROPERTY(int autoMountCount READ autoMountCount NOTIFY remotesChanged)

public:
    explicit RcloneManager(RcloneInstaller* installer, QObject* parent = nullptr);

    bool installed() const;
    QString version() const { return m_version; }
    bool daemonRunning() const { return m_daemonRunning; }
    bool starting() const { return m_starting; }
    QVariantList remotes() const { return m_remotes; }
    int mountedCount() const;
    int pendingUploads() const;
    int failedUploads() const;
    QString mountBase() const;
    void setMountBase(const QString& path);
    QString lastError() const { return m_lastError; }
    bool active() const { return m_active; }
    void setActive(bool a);
    bool authorizing() const { return m_authProc != nullptr; }
    QString configState() const { return m_configState; }
    int autoMountCount() const;

    // headless run at login (FERNABLAGE_AUTOMOUNT=1): wait for the first unlock, mount the
    // remotes marked autoMount, then emit autoMountFinished()
    void runAutoMount();

    Q_INVOKABLE void startDaemon();
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void clearError();
    // only in state "locked": moves the unreadable rclone.conf aside and starts over
    Q_INVOKABLE void resetCredentials();

    Q_INVOKABLE void mount(const QString& name);
    // force: unmount even though uploads are still waiting (they stay in the
    // cache and continue at the next mount)
    Q_INVOKABLE void unmount(const QString& name, bool force = false);
    // unmount as soon as the uploads of this remote are done
    Q_INVOKABLE void unmountWhenDone(const QString& name);
    Q_INVOKABLE void cancelUnmountWhenDone(const QString& name);
    // ends the programs from unmountInUse() and unmounts
    Q_INVOKABLE void endProgramsAndUnmount(const QString& name, const QVariantList& programs, bool force);
    // opens the mounted folder in File Browser
    Q_INVOKABLE void openFolder(const QString& name);
    // forgets the remembered folder lists of a mount and reads them again
    Q_INVOKABLE void rereadFolders(const QString& name);
    // mount this remote after login (enables/disables the automount unit)
    Q_INVOKABLE void setAutoMount(const QString& name, bool on);

    Q_INVOKABLE QString mountPointFor(const QString& name) const;
    Q_INVOKABLE QVariantMap remoteByName(const QString& name) const;
    Q_INVOKABLE bool isValidName(const QString& name) const;

    // isNew: config/create, else config/update. Empty password fields keep the
    // stored password. appOpts: subPath, cacheMode, readOnly.
    Q_INVOKABLE void saveRemote(bool isNew, const QString& name, const QString& type,
                                const QVariantMap& params, const QVariantMap& appOpts);
    Q_INVOKABLE void deleteRemote(const QString& name);
    // drops waiting uploads (paths from "waitingFiles") from the cache, not mounted only
    Q_INVOKABLE void discardPending(const QString& name, const QStringList& files);
    Q_INVOKABLE void testRemote(const QString& name);
    // SFTP: accept the server's new key after "hostKeyChanged"
    Q_INVOKABLE void trustHostKey(const QString& name);
    Q_INVOKABLE void queryAbout(const QString& name);

    // OAuth login for onedrive, drive, dropbox through "rclone authorize"
    Q_INVOKABLE void startAuthorize(const QString& type);
    Q_INVOKABLE void cancelAuthorize();

    // called when the app quits: stops rcd if nothing is mounted
    void shutdown();

signals:
    void installedChanged();
    void daemonRunningChanged();
    void startingChanged();
    void remotesChanged();
    void mountBaseChanged();
    void lastErrorChanged();
    void activeChanged();
    void authorizingChanged();
    void configStateChanged();
    void autoMountFinished();

    // pending -1: rclone did not answer, unknown
    void unmountBlocked(const QString& name, int pending, int failed);
    // The folder is in use. programs: pid, start, name; canEnd is false if one
    // of them is a system service. force: as in unmount()
    void unmountInUse(const QString& name, const QVariantList& programs, const QString& names, bool canEnd, bool force);
    void testFinished(const QString& name, bool ok, const QString& message);
    void aboutResult(const QString& name, bool ok, double total, double used, double free, const QString& message);
    void remoteSaved(const QString& name);
    void authUrl(const QString& url);
    void authToken(const QString& token);
    void authFailed(const QString& message);

private:
    void onDaemonUp();
    void waitUnlockThenPrepare();
    // 1 unlocked, 0 locked, -1 lock service not reachable (yet)
    int deviceLockState() const;
    void autoMountStep();
    void updateAutostartUnit();
    void prepareConfig();
    void encryptConfig(const QString& key);
    void setConfigState(const QString& s);
    bool configUsable() const;
    void fixPermissions();
    static QString friendlyError(const QString& err);
    void onInstalled(bool ok, const QString& message, const QString& version);
    void loadVersion();
    bool ensureEnvFile(bool regenerate);
    void ensureShim();
    void setDaemonRunning(bool r);
    void setStarting(bool s);
    void setError(const QString& e);
    void pingThenStart(int attempt);
    void waitForDaemon(int triesLeft, bool retried);
    void cleanupStaleMounts(const QSet<QString>& liveMountPoints);
    void runSystemctl(const QStringList& args, std::function<void(int)> done);
    void warmUp(const QString& name);
    void warmStep(const QString& name, const QString& fs, const QStringList& dirs, int i, int gen);
    void stopWarmUp(const QString& name);
    void doUnmount(const QString& name, const QString& mountPoint, bool force = false, bool ask = false);
    void whenStuck(const QString& conn, std::function<void(bool)> done, int checks = 30);
    void releaseMount(const QString& name, const QString& mountPoint, const QString& conn);
    void noteResponse(const QString& name, const QVariantMap& reply, const QString& err);
    static void patientLimits(QVariantMap& params);
    void refuseEnding(const QString& name);
    void discardFiles(const QString& name, const QStringList& files);
    void limitWaiting(const QString& name, QVariantMap& params) const;
    void continueConfig(const QString& name, const QVariantMap& resp, int round);
    void finishSave(const QString& name, const QString& error);
    void saveOptions(const QString& name, const QVariantMap& appOpts);
    void ensureHostKey(const QString& name, std::function<void(const QString&)> done);
    void noteHostKey(const QString& name, const QString& err);
    int dirtyFilesInCache(const QString& name) const;
    QStringList dirtyFileNames(const QString& name) const;
    static bool unitFileChanged();
    QString fsFor(const QString& name) const;
    void setBusy(const QString& name, const QString& text);
    void rebuild();
    void updatePolling();
    static QString typeLabel(const QString& type);

    RcloneInstaller* m_installer;
    RcClient m_rc;
    QSettings m_settings;
    QTimer m_poll;
    QString m_version;
    bool m_daemonRunning = false;
    bool m_starting = false;
    bool m_active = true;
    bool m_refreshing = false;
    bool m_refreshAgain = false;
    QString m_lastError;

    // raw state from the last refresh
    QVariantMap m_config;                   // name -> params (config/dump)
    QHash<QString, QString> m_mountPoints;  // name -> mount point
    QHash<QString, QString> m_mountFs;      // name -> fs string
    QHash<QString, QVariantMap> m_stats;    // name -> diskCache stats
    QHash<QString, QString> m_busy;         // name -> what is going on
    QHash<QString, QString> m_remoteError;  // name -> last error
    QSet<QString> m_unmountWhenDone;
    QSet<QString> m_unresponsive;           // mounts whose rclone does not answer (server hangs)
    QSet<QString> m_ending;                 // unmounted, but still in rclone's list
    QSet<QString> m_hostKeyChanged;         // SFTP servers that answered with another key
    QHash<QString, QVariantMap> m_pendingOpts; // app options of a connection being saved
    QSet<QString> m_triedDrives;            // OneDrive drive ids tried in the current setup
    QHash<QString, QString> m_warmup;       // name -> progress text while folders are read ahead
    QHash<QString, int> m_warmGen;          // name -> generation, so a stale warm-up stops
    QVariantList m_remotes;

    SecretStore m_secrets;
    QString m_configState;
    bool m_encryptTried = false;

    // headless automount
    bool m_autoMount = false;
    bool m_autoRetryScheduled = false;
    bool m_autoDone = false;
    int m_autoRound = 0;
    int m_unlockPolls = 0;
    int m_keyTries = 0;
    bool m_loggedMounts = false;
    bool m_toldAppSupport = false;
    qint64 m_appSupportUpAt = 0;
    qint64 m_watchEnd = 0;
    qint64 m_autoDeadline = 0;
    int m_autoStartFailures = 0;
    int m_remounts = 0;
    QHash<QString, qint64> m_remountAt;     // name -> time of the last try
    bool appSupportStarting();
    QString who() const;
    QSet<QString> m_autoTried;

    QPointer<QProcess> m_authProc;
    QString m_authOutput;
};

#endif
