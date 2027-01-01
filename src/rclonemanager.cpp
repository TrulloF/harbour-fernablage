#include "rclonemanager.h"
#include <QCoreApplication>
#include "paths.h"
#include "rcloneinstaller.h"

#include <sys/stat.h>
#include <dirent.h>
#include <errno.h>
#include <signal.h>
#include <unistd.h>

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

#include <QCryptographicHash>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusReply>
#include <QDateTime>
#include <QEventLoop>
#include <QDir>
#include <QProcessEnvironment>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSharedPointer>

namespace {

const int kPollMs = 2000;
// name of the secret that holds the rclone.conf key
const QString kKeyName = QStringLiteral("configkey");

bool configIsEncrypted()
{
    QFile f(Paths::configFile());
    return f.open(QIODevice::ReadOnly) && f.readLine().startsWith("# Encrypted rclone configuration File");
}

void setMode(const QString& path, QFileDevice::Permissions mode)
{
    if (QFileInfo::exists(path))
        QFile::setPermissions(path, mode);
}

// fields that hold secrets: never shown, never sent back unchanged
const QStringList kSecretKeys = {
    QStringLiteral("pass"), QStringLiteral("key_file_pass"), QStringLiteral("key_pem"),
    QStringLiteral("token"), QStringLiteral("client_secret"), QStringLiteral("bearer_token"),
};

QString randomHex(int bytes)
{
    QFile f(QStringLiteral("/dev/urandom"));
    const QByteArray b = f.open(QIODevice::ReadOnly) ? f.read(bytes) : QByteArray();
    // no weak replacement: callers treat an empty result as an error
    return b.size() == bytes ? QString::fromLatin1(b.toHex()) : QString();
}

int countPending(const QVariantMap& s) { return s.value(QStringLiteral("uploadsQueued")).toInt() + s.value(QStringLiteral("uploadsInProgress")).toInt(); }
int countFailed(const QVariantMap& s) { return s.value(QStringLiteral("erroredFiles")).toInt(); }
// rclone did not answer: the counts are the last known ones, not "nothing to do"
bool statsUnknown(const QVariantMap& s) { return s.value(QStringLiteral("unknown")).toBool(); }

QString knownHostsDir() { return Paths::dataDir() + QStringLiteral("/known_hosts"); }
QString knownHostsFile(const QString& name) { return knownHostsDir() + QLatin1Char('/') + name; }

// first line of our known_hosts file: which server its keys belong to
QString knownHostsTag(const QString& host, const QString& port)
{
    return QStringLiteral("# fernablage %1 %2").arg(host, port);
}

// SHA256 fingerprint of the remembered server key, as ssh shows it
QString hostKeyFingerprint(const QString& name)
{
    QFile f(knownHostsFile(name));
    if (!f.open(QIODevice::ReadOnly))
        return QString();
    QString result;
    for (const QByteArray& line : f.readAll().split('\n')) {
        const QList<QByteArray> p = line.split(' ');
        if (line.startsWith('#') || p.size() < 3)
            continue;
        const QByteArray h = QCryptographicHash::hash(QByteArray::fromBase64(p.at(2)), QCryptographicHash::Sha256);
        const QString fp = QStringLiteral("SHA256:") + QString::fromLatin1(h.toBase64(QByteArray::OmitTrailingEquals));
        if (result.isEmpty() || p.at(1) == "ssh-ed25519")
            result = fp;
    }
    return result;
}

// The path as the kernel lists it: the folder above may be a symbolic link.
// Never looks at mp itself, which can block while the server does not answer.
QString systemPath(const QString& mp)
{
    const QFileInfo fi(mp);
    const QString parent = QFileInfo(fi.path()).canonicalFilePath();
    return parent.isEmpty() ? mp : parent + QLatin1Char('/') + fi.fileName();
}

// Number of the kernel's FUSE connection behind an rclone mount, "" if it is
// not mounted (/proc/self/mountinfo: id parent major:minor root mountpoint ...)
QString fuseConnection(const QString& mp)
{
    QFile f(QStringLiteral("/proc/self/mountinfo"));
    if (!f.open(QIODevice::ReadOnly))
        return QString();
    const QString path = systemPath(mp);
    QString id;
    for (const QByteArray& line : f.readAll().split('\n')) {
        const QList<QByteArray> p = line.split(' ');
        if (p.size() < 5 || !line.contains(" - fuse.rclone ") || !p.at(2).startsWith("0:"))
            continue;
        QString at = QString::fromUtf8(p.at(4));
        at.replace(QStringLiteral("\\040"), QStringLiteral(" "));
        if (at == path)
            id = QString::fromLatin1(p.at(2).mid(2)); // the last one is on top
    }
    return id;
}

QString fuseControl(const QString& id, const char* file)
{
    return QStringLiteral("/sys/fs/fuse/connections/%1/%2").arg(id, QLatin1String(file));
}

// Requests to a FUSE connection that have no answer yet; 0 if it is gone
int fuseWaiting(const QString& id)
{
    QFile f(fuseControl(id, "waiting"));
    return !id.isEmpty() && f.open(QIODevice::ReadOnly) ? f.readAll().trimmed().toInt() : 0;
}

// The server stopped answering, in contrast to an error that came at once
bool isTimeout(const QVariantMap& reply, const QString& err)
{
    return reply.value(QStringLiteral("timedOut")).toBool() // our own limit, see RcClient
        || err.contains(QStringLiteral("timeout"), Qt::CaseInsensitive)
        || err.contains(QStringLiteral("timed out"), Qt::CaseInsensitive)
        || err.contains(QStringLiteral("deadline exceeded"), Qt::CaseInsensitive);
}

// Ends a FUSE connection: every program waiting for an answer from the mount
// gets an error at once. A lazy unmount alone leaves them waiting.
bool abortFuse(const QString& id)
{
    if (id.isEmpty())
        return false;
    QFile f(fuseControl(id, "abort"));
    return f.open(QIODevice::WriteOnly | QIODevice::Unbuffered) && f.write("1") == 1;
}

// A fuse mount whose rclone is gone answers every access with ENOTCONN
// ("Transport endpoint is not connected"). A working mount is never dead, and
// neither is one that does not answer: looking at that one blocks for minutes,
// so it happens in a thread that is left alone after 1.5 s.
bool isDeadMount(const QString& mp)
{
    if (fuseWaiting(fuseConnection(mp)) > 0)
        return false; // others are waiting already
    struct Probe {
        std::mutex m;
        std::condition_variable cv;
        bool done = false;
        bool dead = false;
    };
    auto probe = std::make_shared<Probe>();
    const std::string path = QFile::encodeName(mp).toStdString();
    std::thread([probe, path]() {
        struct stat st;
        const bool dead = ::stat(path.c_str(), &st) != 0 && errno == ENOTCONN;
        std::lock_guard<std::mutex> lock(probe->m);
        probe->dead = dead;
        probe->done = true;
        probe->cv.notify_one();
    }).detach();
    std::unique_lock<std::mutex> lock(probe->m);
    probe->cv.wait_for(lock, std::chrono::milliseconds(1500), [probe]() { return probe->done; });
    return probe->done && probe->dead;
}

// What the app removed or stopped, and why: kept so that a lost mount can be
// explained afterwards (the journal is not readable for the user)
void actionLog(const QString& msg)
{
    const QString path = Paths::dataDir() + QStringLiteral("/fernablage.log");
    if (QFileInfo(path).size() > 64 * 1024)
        QFile::remove(path);
    QFile f(path);
    if (f.open(QIODevice::Append))
        f.write((QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss ")) + msg + QLatin1Char('\n')).toUtf8());
}

// A running program. The start time tells it from a later one that got the
// same process id.
struct Program {
    int pid = 0;
    QString start;
    QString name;
};

// Start time from /proc/PID/stat, "" if the process has ended. The name in
// the second field can hold spaces and brackets, so count after the last ')'.
QString processStart(int pid)
{
    QFile f(QStringLiteral("/proc/%1/stat").arg(pid));
    if (!f.open(QIODevice::ReadOnly))
        return QString();
    const QByteArray s = f.readAll();
    const QList<QByteArray> p = s.mid(s.lastIndexOf(')') + 2).split(' ');
    if (p.size() < 20 || p.at(0) == "Z" || p.at(0) == "X")
        return QString();
    return QString::fromLatin1(p.at(19));
}

bool stillRuns(const Program& p) { return !p.start.isEmpty() && processStart(p.pid) == p.start; }

// Ending one of these would take the home screen, the sound or the mounts
// along, so the app never offers it.
bool mayEnd(const Program& p)
{
    static const QStringList keep = {
        QStringLiteral("systemd"), QStringLiteral("dbus-daemon"), QStringLiteral("dbus-broker"),
        QStringLiteral("lipstick"), QStringLiteral("pulseaudio"), QStringLiteral("rclone"),
    };
    return p.pid > 1 && p.pid != QCoreApplication::applicationPid() && !p.start.isEmpty() && !keep.contains(p.name);
}

QStringList programNames(const QList<Program>& programs)
{
    QStringList names;
    for (const Program& p : programs)
        if (!names.contains(p.name))
            names << p.name;
    return names;
}

// Programs of this user with a file, folder or library open below mp
QList<Program> programsUsing(const QString& mountPoint)
{
    const QString mp = systemPath(mountPoint);
    QList<Program> programs;
    const QString prefix = mp + QLatin1Char('/');
    auto inside = [&](const QString& t) { return t == mp || t.startsWith(prefix); };
    const QStringList pids = QDir(QStringLiteral("/proc")).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString& pid : pids) {
        bool ok = false;
        Program program;
        program.pid = pid.toInt(&ok);
        if (!ok)
            continue;
        program.start = processStart(program.pid);
        const QString base = QStringLiteral("/proc/") + pid;
        // readlink only: a stat of an open file can block on the mount
        auto target = [](const QByteArray& link) {
            char buf[4096];
            const ssize_t n = ::readlink(link.constData(), buf, sizeof buf);
            return n > 0 ? QFile::decodeName(QByteArray(buf, int(n))) : QString();
        };
        bool hit = inside(target(base.toLatin1() + "/cwd"));
        if (DIR* d = hit ? nullptr : ::opendir((base.toLatin1() + "/fd").constData())) {
            while (const dirent* e = ::readdir(d)) {
                if (e->d_name[0] != '.' && inside(target(base.toLatin1() + "/fd/" + e->d_name))) {
                    hit = true;
                    break;
                }
            }
            ::closedir(d);
        }
        if (!hit)
            continue;
        QFile cl(base + QStringLiteral("/cmdline"));
        if (cl.open(QIODevice::ReadOnly)) {
            program.name = QFileInfo(QString::fromLocal8Bit(cl.readAll().split('\0').value(0))).fileName();
            if (program.name.startsWith(QLatin1Char('-')))
                program.name.remove(0, 1); // a login shell
            if (!program.name.isEmpty())
                programs << program;
        }
    }
    return programs;
}

// fuse.rclone mount points from /proc/mounts (spaces come escaped as \040)
QStringList rcloneMountsInSystem()
{
    QStringList result;
    QFile f(QStringLiteral("/proc/mounts"));
    if (!f.open(QIODevice::ReadOnly))
        return result;
    const QList<QByteArray> lines = f.readAll().split('\n');
    for (const QByteArray& line : lines) {
        const QList<QByteArray> parts = line.split(' ');
        if (parts.size() < 3 || parts.at(2) != "fuse.rclone")
            continue;
        QString mp = QString::fromUtf8(parts.at(1));
        mp.replace(QStringLiteral("\\040"), QStringLiteral(" "));
        result << mp;
    }
    return result;
}

bool mountedInSystem(const QString& mp)
{
    return rcloneMountsInSystem().contains(systemPath(mp));
}

} // namespace

RcloneManager::RcloneManager(RcloneInstaller* installer, QObject* parent)
    : QObject(parent)
    , m_installer(installer)
    , m_settings(Paths::settingsFile(), QSettings::IniFormat)
{
    QDir().mkpath(Paths::dataDir());
    fixPermissions();
    loadVersion();
    connect(m_installer, &RcloneInstaller::finished, this, &RcloneManager::onInstalled);
    m_poll.setInterval(kPollMs);
    connect(&m_poll, &QTimer::timeout, this, &RcloneManager::refresh);
    if (installed())
        QTimer::singleShot(0, this, &RcloneManager::startDaemon);
}

bool RcloneManager::installed() const
{
    return QFileInfo(Paths::rcloneBin()).isExecutable();
}

void RcloneManager::loadVersion()
{
    QFile vf(Paths::versionFile());
    m_version = vf.open(QIODevice::ReadOnly) ? QString::fromUtf8(vf.readAll()).trimmed() : QString();
}

void RcloneManager::onInstalled(bool ok, const QString&, const QString&)
{
    loadVersion();
    emit installedChanged();
    if (!ok)
        return;
    if (m_daemonRunning && mountedCount() == 0) {
        // load the new binary, but only when rclone itself says that nothing
        // is mounted: our own list can be old
        m_rc.call(QStringLiteral("mount/listmounts"), QVariantMap(), [this](const QVariantMap& r, const QString& err) {
            if (!err.isEmpty() || !r.value(QStringLiteral("mountPoints")).toList().isEmpty()) {
                refresh();
                return;
            }
            setDaemonRunning(false);
            setStarting(true);
            actionLog(QStringLiteral("app: rclone service restarted (new binary)"));
            runSystemctl({ QStringLiteral("--user"), QStringLiteral("restart"), Paths::unitName() },
                         [this](int) { waitForDaemon(30, true); });
        }, 10000);
    } else if (!m_daemonRunning) {
        startDaemon();
    }
}

// ---------------------------------------------------------------- properties

int RcloneManager::mountedCount() const
{
    return m_mountPoints.size();
}

int RcloneManager::pendingUploads() const
{
    int n = 0;
    for (const QVariantMap& s : m_stats)
        n += countPending(s);
    return n;
}

int RcloneManager::failedUploads() const
{
    int n = 0;
    for (const QVariantMap& s : m_stats)
        n += countFailed(s);
    return n;
}

QString RcloneManager::mountBase() const
{
    return m_settings.value(QStringLiteral("mountBase"), QDir::homePath() + QStringLiteral("/Remote")).toString();
}

void RcloneManager::setMountBase(const QString& path)
{
    QString p = path.trimmed();
    if (p == QLatin1String("~") || p.startsWith(QLatin1String("~/")))
        p = QDir::homePath() + p.mid(1);
    p = QDir::cleanPath(p);
    if (p.isEmpty() || p == mountBase())
        return;
    if (mountedCount() > 0) {
        setError(QCoreApplication::translate("RcloneManager", "Erst alle Verbindungen trennen, dann den Ordner ändern"));
        emit mountBaseChanged();
        return;
    }
    if (!p.startsWith(QLatin1Char('/')))
        p = QDir::homePath() + QLatin1Char('/') + p;
    m_settings.setValue(QStringLiteral("mountBase"), p);
    emit mountBaseChanged();
    rebuild();
}

void RcloneManager::setActive(bool a)
{
    if (a == m_active)
        return;
    m_active = a;
    emit activeChanged();
    if (a)
        refresh();
    updatePolling();
}

void RcloneManager::setDaemonRunning(bool r)
{
    if (r == m_daemonRunning)
        return;
    m_daemonRunning = r;
    actionLog(QStringLiteral("%1: rclone service %2").arg(who(), r ? QStringLiteral("reachable") : QStringLiteral("not reachable")));
    emit daemonRunningChanged();
    updatePolling();
}

void RcloneManager::setStarting(bool s)
{
    if (s == m_starting)
        return;
    m_starting = s;
    emit startingChanged();
}

void RcloneManager::setError(const QString& e)
{
    if (e == m_lastError)
        return;
    m_lastError = e;
    emit lastErrorChanged();
}

void RcloneManager::clearError()
{
    setError(QString());
}

void RcloneManager::updatePolling()
{
    const bool on = m_daemonRunning
        && ((m_active && (mountedCount() > 0 || !m_ending.isEmpty())) || !m_unmountWhenDone.isEmpty() || pendingUploads() > 0);
    if (on && !m_poll.isActive())
        m_poll.start();
    else if (!on && m_poll.isActive())
        m_poll.stop();
}

// ---------------------------------------------------------------- daemon

bool RcloneManager::ensureEnvFile(bool regenerate)
{
    QString addr, user, pass;
    QFile f(Paths::envFile());
    if (!regenerate && f.open(QIODevice::ReadOnly)) {
        const QList<QByteArray> lines = f.readAll().split('\n');
        for (const QByteArray& l : lines) {
            const int eq = l.indexOf('=');
            if (eq < 0)
                continue;
            const QByteArray k = l.left(eq).trimmed();
            const QString v = QString::fromUtf8(l.mid(eq + 1).trimmed());
            if (k == "RCLONE_RC_ADDR")
                addr = v;
            else if (k == "RCLONE_RC_USER")
                user = v;
            else if (k == "RCLONE_RC_PASS")
                pass = v;
        }
        f.close();
    }
    int port = addr.section(QLatin1Char(':'), -1).toInt();
    if (port <= 0 || user.isEmpty() || pass.isEmpty()) {
        port = 20000 + int(randomHex(2).toUInt(nullptr, 16) % 30000);
        user = QStringLiteral("fernablage");
        pass = randomHex(24);
        if (pass.isEmpty()) {
            setError(QCoreApplication::translate("RcloneManager", "Das Telefon liefert keine Zufallszahlen (/dev/urandom)."));
            return false;
        }
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            setError(QCoreApplication::translate("RcloneManager", "Kann %1 nicht schreiben").arg(f.fileName()));
            return false;
        }
        // owner only, before the password goes in
        f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
        f.write(QStringLiteral("RCLONE_RC_ADDR=127.0.0.1:%1\nRCLONE_RC_USER=%2\nRCLONE_RC_PASS=%3\n")
                    .arg(port).arg(user, pass).toUtf8());
        f.close();
    }
    m_rc.setEndpoint(port, user, pass);
    return true;
}

void RcloneManager::ensureShim()
{
    QDir().mkpath(Paths::shimDir());
    QString target;
    for (const QString& c : { QStringLiteral("/usr/bin/fusermount3"), QStringLiteral("/bin/fusermount3"),
                              QStringLiteral("/usr/bin/fusermount"), QStringLiteral("/bin/fusermount") }) {
        if (QFileInfo(c).isExecutable()) {
            target = c;
            break;
        }
    }
    if (target.isEmpty())
        return;
    const QString link = Paths::shimDir() + QStringLiteral("/fusermount3");
    if (QFileInfo(link).symLinkTarget() == target)
        return;
    QFile::remove(link);
    QFile::link(target, link);
}

void RcloneManager::runSystemctl(const QStringList& args, std::function<void(int)> done)
{
    QProcess* p = new QProcess(this);
    connect(p, static_cast<void (QProcess::*)(int, QProcess::ExitStatus)>(&QProcess::finished), this,
            [p, done](int code, QProcess::ExitStatus st) {
                p->deleteLater();
                done(st == QProcess::NormalExit ? code : -1);
            });
    connect(p, &QProcess::errorOccurred, this, [p, done](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart) {
            p->deleteLater();
            done(-1);
        }
    });
    p->start(QStringLiteral("systemctl"), args);
}

bool RcloneManager::unitFileChanged()
{
    QProcess p;
    p.start(QStringLiteral("systemctl"), { QStringLiteral("--user"), QStringLiteral("show"), Paths::unitName(),
                                           QStringLiteral("-p"), QStringLiteral("NeedDaemonReload") });
    return p.waitForFinished(3000) && p.readAllStandardOutput().contains("NeedDaemonReload=yes");
}

QString RcloneManager::who() const
{
    return m_autoMount ? QStringLiteral("automount") : QStringLiteral("app");
}

void RcloneManager::startDaemon()
{
    if (!installed() || m_starting)
        return;
    actionLog(QStringLiteral("%1: starting").arg(who()));
    if (!ensureEnvFile(false))
        return;
    ensureShim();
    QDir().mkpath(Paths::cacheDir());
    setStarting(true);
    pingThenStart(0);
}

void RcloneManager::pingThenStart(int attempt)
{
    m_rc.call(QStringLiteral("core/pid"), QVariantMap(), [this, attempt](const QVariantMap&, const QString& err) {
        if (err.isEmpty()) {
            onDaemonUp();
            return;
        }
        const QStringList start = { QStringLiteral("--user"), QStringLiteral("start"), Paths::unitName() };
        auto startUnit = [this, attempt, start](int) {
        runSystemctl(start, [this, attempt](int code) {
            if (code == 0) {
                waitForDaemon(30, false);
            } else if (attempt == 0) {
                // a freshly installed unit file may need a reload of the user manager
                runSystemctl({ QStringLiteral("--user"), QStringLiteral("daemon-reload") },
                             [this](int) { pingThenStart(1); });
            } else {
                setStarting(false);
                setError(QCoreApplication::translate("RcloneManager", "rclone-Dienst lässt sich nicht starten (systemctl --user start %1)").arg(Paths::unitName()));
            }
        });
        };
        // Reload only when an update changed the unit file: a reload makes
        // systemd 238 start other apps' finished login services again, which
        // brought Whisperfish to the front on every start (2026-12-21).
        if (unitFileChanged())
            runSystemctl({ QStringLiteral("--user"), QStringLiteral("daemon-reload") }, startUnit);
        else
            startUnit(0);
    }, 2000);
}

void RcloneManager::waitForDaemon(int triesLeft, bool retried)
{
    m_rc.call(QStringLiteral("core/pid"), QVariantMap(), [this, triesLeft, retried](const QVariantMap&, const QString& err) {
        if (err.isEmpty()) {
            clearError();
            onDaemonUp();
            return;
        }
        if (triesLeft > 0) {
            QTimer::singleShot(300, this, [this, triesLeft, retried]() { waitForDaemon(triesLeft - 1, retried); });
            return;
        }
        // A slow answer must not cost working mounts: a restart would
        // unmount them. A taken port means that rclone is not running at all.
        bool live = false;
        for (const QString& mp : rcloneMountsInSystem())
            live = live || (mp.startsWith(mountBase() + QLatin1Char('/')) && !isDeadMount(mp));
        if (live) {
            actionLog(QStringLiteral("%1: rclone does not answer, but its mounts work: not restarted").arg(who()));
            setStarting(false);
            setError(QCoreApplication::translate("RcloneManager", "Der rclone-Dienst antwortet gerade nicht. Die eingebundenen Ordner laufen weiter."));
            return;
        }
        if (!retried) {
            // maybe the port is taken: pick a new one and restart
            ensureEnvFile(true);
            actionLog(QStringLiteral("%1: rclone service restarted (%2)").arg(who(), QLatin1String(Q_FUNC_INFO)));
            runSystemctl({ QStringLiteral("--user"), QStringLiteral("restart"), Paths::unitName() },
                         [this](int) { waitForDaemon(30, true); });
            return;
        }
        setStarting(false);
        setError(QCoreApplication::translate("RcloneManager", "rclone-Dienst antwortet nicht. Details: journalctl --user -u %1").arg(Paths::unitName()));
    }, 1000);
}

void RcloneManager::cleanupStaleMounts(const QSet<QString>& liveMountPoints)
{
    // left behind when rclone died: "Transport endpoint is not connected"
    const QString base = mountBase() + QLatin1Char('/');
    for (const QString& mp : rcloneMountsInSystem()) {
        // only mounts that are really dead: a working one may belong to the
        // automount run, or rcd's answer may simply be incomplete (2026-12-17
        // a live mount was removed here right after boot)
        if (mp.startsWith(base) && !liveMountPoints.contains(mp) && isDeadMount(mp)) {
            actionLog(QStringLiteral("removed dead mount %1").arg(mp));
            QProcess::execute(Paths::shimDir() + QStringLiteral("/fusermount3"),
                              { QStringLiteral("-u"), QStringLiteral("-z"), mp });
        }
    }
}

void RcloneManager::shutdown()
{
    cancelAuthorize();
    if (!m_daemonRunning || mountedCount() > 0)
        return;
    // Our own list can be old: the automount run (or a second app instance)
    // may have mounted something meanwhile. Ask rcd itself and stop it only
    // when it confirms that nothing is mounted.
    QEventLoop loop;
    bool idle = false;
    m_rc.call(QStringLiteral("mount/listmounts"), QVariantMap(), [&loop, &idle](const QVariantMap& r, const QString& err) {
        idle = err.isEmpty() && r.contains(QStringLiteral("mountPoints"))
            && r.value(QStringLiteral("mountPoints")).toList().isEmpty();
        loop.quit();
    }, 3000);
    loop.exec();
    if (idle)
        actionLog(QStringLiteral("app closed with nothing mounted: rclone service stopped"));
    if (idle)
        QProcess::execute(QStringLiteral("systemctl"), { QStringLiteral("--user"), QStringLiteral("stop"), Paths::unitName() });
}

// ---------------------------------------------------------------- credentials

void RcloneManager::fixPermissions()
{
    // 0.1.0 ran without a umask and left everything world-writable
    const QFileDevice::Permissions dir = QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner;
    const QFileDevice::Permissions file = QFileDevice::ReadOwner | QFileDevice::WriteOwner;
    setMode(Paths::dataDir(), dir);
    setMode(Paths::shimDir(), dir);
    setMode(Paths::cacheDir(), dir);
    setMode(Paths::rcloneBin(), dir);
    for (const QString& f : { Paths::settingsFile(), Paths::versionFile(), Paths::configFile(), Paths::envFile() })
        setMode(f, file);
    // repair only what others could write to: the user may have set it stricter
    if (QFileInfo(mountBase()).permissions() & (QFileDevice::WriteGroup | QFileDevice::WriteOther))
        setMode(mountBase(), dir | QFileDevice::ReadGroup | QFileDevice::ExeGroup | QFileDevice::ReadOther | QFileDevice::ExeOther);
}

QString RcloneManager::friendlyError(const QString& err)
{
    if (err.contains(QStringLiteral("x509")) || err.contains(QStringLiteral("certificate"), Qt::CaseInsensitive))
        return err + QStringLiteral("\n\n") + tr("Der Server hat ein selbst ausgestelltes Zertifikat (üblich bei Fritz!Box und NAS). "
                                                  "Bei FTP: „Bearbeiten“ → „Zertifikat nicht prüfen“ einschalten.");
    if (err.contains(QStringLiteral("knownhosts: key")))
        return tr("Der Server meldet sich mit einem anderen Schlüssel als beim ersten Mal. Es wurde kein Passwort gesendet.\n\n"
                              "Nach einer Neuinstallation des Servers ist das normal: dann den neuen Schlüssel auf der Seite der Verbindung annehmen. "
                              "Sonst könnte sich jemand als der Server ausgeben.");
    if (err.contains(QStringLiteral("Failed to read line")))
        return QCoreApplication::translate("RcloneManager", "Die Zugangsdaten sind noch gesperrt (nicht entschlüsselt).");
    return err;
}

void RcloneManager::setConfigState(const QString& st)
{
    if (st == m_configState)
        return;
    m_configState = st;
    actionLog(QStringLiteral("%1: credentials %2").arg(who(), st.isEmpty() ? QStringLiteral("-") : st));
    emit configStateChanged();
}

bool RcloneManager::configUsable() const
{
    return m_configState == QLatin1String("encrypted") || m_configState == QLatin1String("pending")
        || m_configState == QLatin1String("unavailable");
}

void RcloneManager::onDaemonUp()
{
    setStarting(false);
    setDaemonRunning(true);
    // The short limits of limitWaiting() for every request: rclone's SMB
    // backend connects again for each one and forgets those of the mount.
    m_rc.call(QStringLiteral("options/set"),
              { { QStringLiteral("main"), QVariantMap { { QStringLiteral("Timeout"), QStringLiteral("60s") },
                                                       { QStringLiteral("ConnectTimeout"), QStringLiteral("20s") } } } },
              [this](const QVariantMap&, const QString& err) {
                  if (!err.isEmpty())
                      actionLog(QStringLiteral("%1: time limits not set: %2").arg(who(), err));
                  waitUnlockThenPrepare();
              }, 5000);
}

int RcloneManager::deviceLockState() const
{
    QDBusInterface lock(QStringLiteral("org.nemomobile.devicelock"), QStringLiteral("/devicelock"),
                        QStringLiteral("org.nemomobile.lipstick.devicelock"), QDBusConnection::systemBus());
    const QDBusReply<int> state = lock.call(QStringLiteral("state"));
    if (!state.isValid())
        return -1;
    return state.value() == 0 ? 1 : 0;
}

void RcloneManager::waitUnlockThenPrepare()
{
    // At boot the Secrets collection (and so the config key) opens only with
    // the first unlock; asking earlier could also pop up an authentication prompt.
    if (m_autoMount) {
        const int st = deviceLockState();
        // not reachable at all: early in the boot; give it 2 minutes, then go on
        const bool wait = st == 0 || (st < 0 && m_unlockPolls < 24);
        if (wait) {
            if (m_unlockPolls == 0)
                qInfo("fernablage automount: waiting for the first unlock");
            ++m_unlockPolls;
            QTimer::singleShot(5000, this, &RcloneManager::waitUnlockThenPrepare);
            return;
        }
    }
    if (m_autoMount) {
        qInfo("fernablage automount: rclone service up, reading the key");
        if (m_autoDeadline == 0) // unlocked: from here on the run must come to an end
            m_autoDeadline = QDateTime::currentMSecsSinceEpoch() + 40 * 60 * 1000;
    }
    prepareConfig();
}

// rclone.conf is encrypted with a random key that lives only in Sailfish
// Secrets; the running rcd gets it through config/unlock.
void RcloneManager::prepareConfig()
{
    QString key = m_secrets.load(kKeyName);
    if (m_autoMount)
        qInfo("fernablage automount: key %s%s", key.isEmpty() ? "not readable: " : "read",
              key.isEmpty() ? qPrintable(m_secrets.lastError()) : "");
    if (configIsEncrypted()) {
        if (key.isEmpty() && m_autoMount && m_keyTries < 60) {
            // right after boot the Secrets daemon may not be ready, or the
            // confirmation is still open: try again for 10 minutes
            ++m_keyTries;
            QTimer::singleShot(10000, this, &RcloneManager::prepareConfig);
            return;
        }
        if (key.isEmpty()) {
            setConfigState(QStringLiteral("locked"));
            setError(QCoreApplication::translate("RcloneManager", "Der Schlüssel für die Zugangsdaten ist in Sailfish Secrets nicht lesbar (%1).")
                         .arg(m_secrets.lastError()));
            rebuild();
            return;
        }
        m_rc.call(QStringLiteral("config/unlock"), { { QStringLiteral("configPassword"), key } },
                  [this](const QVariantMap&, const QString& err) {
                      if (!err.isEmpty()) {
                          setConfigState(QStringLiteral("locked"));
                          setError(QCoreApplication::translate("RcloneManager", "Die Zugangsdaten lassen sich nicht entschlüsseln: %1").arg(err));
                          rebuild();
                          return;
                      }
                      setConfigState(QStringLiteral("encrypted"));
                      refresh();
                  }, 30000);
        return;
    }

    // still plain (new install or 0.1.0)
    if (key.isEmpty()) {
        const QString fresh = randomHex(32);
        if (!m_secrets.store(kKeyName, fresh) || m_secrets.load(kKeyName) != fresh) {
            setConfigState(QStringLiteral("unavailable"));
            setError(QCoreApplication::translate("RcloneManager", "Sailfish Secrets ist nicht erreichbar (%1). Die vorhandenen Zugangsdaten bleiben unverschlüsselt, neue lassen sich nicht speichern.")
                         .arg(m_secrets.lastError()));
            refresh();
            return;
        }
        key = fresh;
    }
    if (m_encryptTried) {
        // encryptConfig failed in this session: do not loop
        setConfigState(QStringLiteral("unavailable"));
        refresh();
        return;
    }
    m_rc.call(QStringLiteral("mount/listmounts"), QVariantMap(), [this, key](const QVariantMap& res, const QString& err) {
        if (!err.isEmpty() || !res.value(QStringLiteral("mountPoints")).toList().isEmpty()) {
            // rcd must restart to encrypt: wait until nothing is mounted
            // (no answer is not "nothing mounted")
            setConfigState(QStringLiteral("pending"));
            refresh();
            return;
        }
        encryptConfig(key);
    }, 10000);
}

void RcloneManager::encryptConfig(const QString& key)
{
    m_encryptTried = true;
    setDaemonRunning(false);
    setStarting(true);
    actionLog(QStringLiteral("%1: rclone service stopped to encrypt the config").arg(who()));
    runSystemctl({ QStringLiteral("--user"), QStringLiteral("stop"), Paths::unitName() }, [this, key](int) {
        QProcess p;
        // the key reaches rclone through the environment, never the command line
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("FERNABLAGE_KEY"), key);
        p.setProcessEnvironment(env);
        p.setProcessChannelMode(QProcess::MergedChannels);
        p.setStandardInputFile(QProcess::nullDevice());
        p.start(Paths::rcloneBin(), { QStringLiteral("config"), QStringLiteral("encryption"), QStringLiteral("set"),
                                      QStringLiteral("--config"), Paths::configFile(),
                                      QStringLiteral("--password-command"), QStringLiteral("printenv FERNABLAGE_KEY") });
        const bool finished = p.waitForFinished(30000);
        const QString out = QString::fromUtf8(p.readAll()).trimmed();
        if (!finished || p.exitCode() != 0 || !configIsEncrypted()) {
            p.kill();
            setError(QCoreApplication::translate("RcloneManager", "Verschlüsseln der Zugangsdaten fehlgeschlagen: %1").arg(out.section(QLatin1Char('\n'), -1)));
        }
        QFile::setPermissions(Paths::configFile(), QFileDevice::ReadOwner | QFileDevice::WriteOwner);
        runSystemctl({ QStringLiteral("--user"), QStringLiteral("start"), Paths::unitName() },
                     [this](int) { waitForDaemon(30, true); });
    });
}

void RcloneManager::resetCredentials()
{
    if (m_configState != QLatin1String("locked"))
        return;
    m_rc.call(QStringLiteral("mount/listmounts"), QVariantMap(), [this](const QVariantMap& res, const QString& err) {
        if (!err.isEmpty()) {
            setError(QCoreApplication::translate("RcloneManager", "Der rclone-Dienst antwortet nicht, es wurde nichts geändert: %1").arg(err));
            return;
        }
        if (!res.value(QStringLiteral("mountPoints")).toList().isEmpty()) {
            setError(QCoreApplication::translate("RcloneManager", "Es ist noch etwas eingebunden – erst neu starten"));
            return;
        }
        const QString aside = Paths::configFile() + QStringLiteral(".unlesbar-")
            + QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
        QFile::rename(Paths::configFile(), aside);
        m_secrets.remove(kKeyName);
        m_encryptTried = false;
        clearError();
        setConfigState(QString());
        setDaemonRunning(false);
        setStarting(true);
        actionLog(QStringLiteral("%1: rclone service restarted (%2)").arg(who(), QLatin1String(Q_FUNC_INFO)));
        runSystemctl({ QStringLiteral("--user"), QStringLiteral("restart"), Paths::unitName() },
                     [this](int) { waitForDaemon(30, true); });
    }, 10000);
}

// ---------------------------------------------------------------- state

void RcloneManager::refresh()
{
    if (!m_daemonRunning || !configUsable())
        return;
    if (m_refreshing) {
        m_refreshAgain = true;
        return;
    }
    m_refreshing = true;

    m_rc.call(QStringLiteral("config/dump"), QVariantMap(), [this](const QVariantMap& dump, const QString& err) {
        if (!err.isEmpty()) {
            m_refreshing = false;
            m_mountPoints.clear();
            m_mountFs.clear();
            m_stats.clear();
            setDaemonRunning(false);
            setError(QCoreApplication::translate("RcloneManager", "Verbindung zum rclone-Dienst verloren: %1").arg(err));
            rebuild();
            return;
        }
        m_config = dump;
        m_rc.call(QStringLiteral("mount/listmounts"), QVariantMap(), [this](const QVariantMap& res, const QString& err) {
            if (!err.isEmpty()) {
                // no answer is not "nothing mounted": keep the last known state
                m_refreshing = false;
                actionLog(QStringLiteral("mount/listmounts failed: %1").arg(err));
                rebuild();
                return;
            }
            QHash<QString, QString> mps, fss;
            QSet<QString> live;
            m_ending.clear();
            {
                for (const QVariant& v : res.value(QStringLiteral("mountPoints")).toList()) {
                    const QVariantMap m = v.toMap();
                    const QString fs = m.value(QStringLiteral("Fs")).toString();
                    const QString mp = m.value(QStringLiteral("MountPoint")).toString();
                    const QString name = fs.section(QLatin1Char(':'), 0, 0);
                    // rclone keeps a mount in its list until its last request
                    // to the server is over, even if the folder is gone
                    if (!mountedInSystem(mp)) {
                        m_ending.insert(name);
                        continue;
                    }
                    mps.insert(name, mp);
                    fss.insert(name, fs);
                    live.insert(mp);
                }
            }
            if (QStringList(mps.keys()) != QStringList(m_mountPoints.keys()) || !m_loggedMounts) {
                QStringList names = mps.keys();
                names.sort();
                actionLog(QStringLiteral("%1: rclone reports mounted: %2").arg(who(), names.isEmpty() ? QStringLiteral("nothing") : names.join(QStringLiteral(", "))));
                m_loggedMounts = true;
            }
            m_mountPoints = mps;
            m_mountFs = fss;
            cleanupStaleMounts(live);

            if (fss.isEmpty()) {
                m_stats.clear();
                m_refreshing = false;
                rebuild();
                // not while an old mount is ending: rclone still lists it, and
                // prepareConfig() would come straight back here
                if (m_configState == QLatin1String("pending") && m_busy.isEmpty() && m_ending.isEmpty())
                    QTimer::singleShot(0, this, &RcloneManager::prepareConfig);
                return;
            }
            // collect the upload state of every mount
            QSharedPointer<int> left(new int(fss.size()));
            QSharedPointer<QHash<QString, QVariantMap>> stats(new QHash<QString, QVariantMap>());
            for (auto it = fss.constBegin(); it != fss.constEnd(); ++it) {
                const QString name = it.key();
                m_rc.call(QStringLiteral("vfs/stats"), { { QStringLiteral("fs"), it.value() } },
                          [this, name, left, stats](const QVariantMap& r, const QString& err) {
                              QVariantMap s = r.value(QStringLiteral("diskCache")).toMap();
                              if (!err.isEmpty()) {
                                  // no answer is not "everything uploaded"
                                  s = m_stats.value(name);
                                  s.insert(QStringLiteral("unknown"), true);
                              }
                              noteResponse(name, r, err);
                              stats->insert(name, s);
                              if (--(*left) > 0)
                                  return;
                              m_stats = *stats;
                              m_refreshing = false;

                              // pending "disconnect when uploads are done"
                              for (const QString& n : m_unmountWhenDone.toList()) {
                                  if (!m_mountPoints.contains(n)) {
                                      m_unmountWhenDone.remove(n);
                                      continue;
                                  }
                                  const QVariantMap s = m_stats.value(n);
                                  if (statsUnknown(s) || countPending(s) > 0)
                                      continue;
                                  m_unmountWhenDone.remove(n);
                                  if (countFailed(s) > 0) {
                                      m_remoteError.insert(n, QCoreApplication::translate("RcloneManager", "%1 Uploads fehlgeschlagen – nicht getrennt").arg(countFailed(s)));
                                      continue;
                                  }
                                  doUnmount(n, m_mountPoints.value(n));
                              }
                              rebuild();
                              if (m_refreshAgain) {
                                  m_refreshAgain = false;
                                  refresh();
                              }
                          }, 10000);
            }
        }, 10000);
    }, 10000);
}

QString RcloneManager::typeLabel(const QString& type)
{
    if (type == QLatin1String("sftp")) return QStringLiteral("SFTP");
    if (type == QLatin1String("smb")) return QStringLiteral("SMB");
    if (type == QLatin1String("webdav")) return QStringLiteral("WebDAV");
    if (type == QLatin1String("ftp")) return QStringLiteral("FTP");
    if (type == QLatin1String("onedrive")) return QStringLiteral("OneDrive");
    if (type == QLatin1String("drive")) return QStringLiteral("Google Drive");
    if (type == QLatin1String("dropbox")) return QStringLiteral("Dropbox");
    return type;
}

int RcloneManager::dirtyFilesInCache(const QString& name) const
{
    return dirtyFileNames(name).size();
}

QStringList RcloneManager::dirtyFileNames(const QString& name) const
{
    // rclone marks files that are not uploaded yet with "Dirty": true
    const QString dir = Paths::cacheDir() + QStringLiteral("/vfsMeta/") + name;
    QStringList names;
    if (!QFileInfo(dir).isDir())
        return names;
    QDirIterator it(dir, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        QFile f(it.next());
        const QString rel = f.fileName().mid(dir.size() + 1);
        // what cannot be checked counts as not uploaded
        if (f.size() > 32 * 1024 * 1024 || !f.open(QIODevice::ReadOnly)) {
            names << rel;
            continue;
        }
        const QByteArray b = f.readAll();
        if (b.contains("\"Dirty\": true") || b.contains("\"Dirty\":true"))
            names << rel;
    }
    names.sort();
    return names;
}

void RcloneManager::discardPending(const QString& name, const QStringList& files)
{
    // while mounted, rclone itself holds these files
    if (m_mountPoints.contains(name) || m_busy.contains(name) || mountedInSystem(mountPointFor(name))) {
        setError(QCoreApplication::translate("RcloneManager", "„%1“ ist eingebunden – erst trennen").arg(name));
        return;
    }
    if (!m_daemonRunning) {
        discardFiles(name, files);
        return;
    }
    // Unmounted is not enough: rclone may still work on these files, for the
    // old mount or for an upload that waits for the server. Ask it.
    setBusy(name, QCoreApplication::translate("RcloneManager", "Verwerfe …"));
    m_rc.call(QStringLiteral("mount/listmounts"), QVariantMap(), [this, name, files](const QVariantMap& r, const QString& err) {
        bool used = !err.isEmpty();
        for (const QVariant& v : r.value(QStringLiteral("mountPoints")).toList())
            used = used || v.toMap().value(QStringLiteral("Fs")).toString().section(QLatin1Char(':'), 0, 0) == name;
        if (used) {
            setBusy(name, QString());
            refuseEnding(name);
            return;
        }
        m_rc.call(QStringLiteral("core/stats"), QVariantMap(), [this, name, files](const QVariantMap& r, const QString& err) {
            bool used = !err.isEmpty();
            for (const QVariant& v : r.value(QStringLiteral("transferring")).toList()) {
                const QString fs = v.toMap().value(QStringLiteral("dstFs")).toString();
                used = used || fs.startsWith(name + QLatin1Char(':')) || fs.startsWith(name + QLatin1Char('{'));
            }
            if (used)
                refuseEnding(name);
            else
                discardFiles(name, files);
            setBusy(name, QString());
        }, 5000);
    }, 5000);
}

void RcloneManager::refuseEnding(const QString& name)
{
    setError(QCoreApplication::translate("RcloneManager", "„%1“: rclone beendet die alte Verbindung noch. Bitte in einer Minute noch einmal versuchen.").arg(name));
    refresh(); // for the next try
}

void RcloneManager::discardFiles(const QString& name, const QStringList& files)
{
    // only what the user has seen and confirmed, and only if still waiting
    const QStringList waiting = dirtyFileNames(name);
    for (const QString& f : files) {
        if (!waiting.contains(f))
            continue;
        const QString data = Paths::cacheDir() + QStringLiteral("/vfs/") + name + QLatin1Char('/') + f;
        const QString meta = Paths::cacheDir() + QStringLiteral("/vfsMeta/") + name + QLatin1Char('/') + f;
        // the metadata last: if the data stays, the file still counts as waiting
        if ((QFile::exists(data) && !QFile::remove(data)) || !QFile::remove(meta)) {
            setError(QCoreApplication::translate("RcloneManager", "„%1“ ließ sich nicht verwerfen").arg(f));
            continue;
        }
        actionLog(QStringLiteral("discarded waiting upload %1/%2 (by the user)").arg(name, f));
    }
    rebuild();
}

void RcloneManager::rebuild()
{
    QVariantList list;
    for (auto it = m_config.constBegin(); it != m_config.constEnd(); ++it) {
        const QString name = it.key();
        QVariantMap params = it.value().toMap();
        const QString type = params.value(QStringLiteral("type")).toString();
        QVariantMap e;
        e[QStringLiteral("name")] = name;
        e[QStringLiteral("type")] = type;
        e[QStringLiteral("typeLabel")] = typeLabel(type);
        e[QStringLiteral("hasPassword")] = !params.value(QStringLiteral("pass")).toString().isEmpty();
        e[QStringLiteral("hasToken")] = !params.value(QStringLiteral("token")).toString().isEmpty();
        for (const QString& k : kSecretKeys)
            params.remove(k);
        e[QStringLiteral("params")] = params;
        e[QStringLiteral("server")] = type == QLatin1String("webdav") ? params.value(QStringLiteral("url")).toString()
                                                                     : params.value(QStringLiteral("host")).toString();
        e[QStringLiteral("user")] = params.value(QStringLiteral("user")).toString();

        m_settings.beginGroup(QStringLiteral("remote/") + name);
        e[QStringLiteral("subPath")] = m_settings.value(QStringLiteral("subPath")).toString();
        e[QStringLiteral("cacheMode")] = m_settings.value(QStringLiteral("cacheMode"), QStringLiteral("writes")).toString();
        e[QStringLiteral("readOnly")] = m_settings.value(QStringLiteral("readOnly"), false).toBool();
        e[QStringLiteral("autoMount")] = m_settings.value(QStringLiteral("autoMount"), false).toBool();
        e[QStringLiteral("dirCacheTime")] = m_settings.value(QStringLiteral("dirCacheTime"), QStringLiteral("1m")).toString();
        m_settings.endGroup();

        const bool mounted = m_mountPoints.contains(name);
        const QVariantMap s = m_stats.value(name);
        e[QStringLiteral("mounted")] = mounted;
        e[QStringLiteral("mountPoint")] = mounted ? m_mountPoints.value(name) : mountPointFor(name);
        e[QStringLiteral("busy")] = m_busy.contains(name);
        e[QStringLiteral("busyText")] = m_busy.value(name);
        e[QStringLiteral("warmText")] = mounted ? m_warmup.value(name) : QString();
        e[QStringLiteral("ending")] = !mounted && m_ending.contains(name);
        e[QStringLiteral("unresponsive")] = mounted && m_unresponsive.contains(name);
        e[QStringLiteral("error")] = m_remoteError.value(name);
        e[QStringLiteral("hostKey")] = type == QLatin1String("sftp") ? hostKeyFingerprint(name) : QString();
        e[QStringLiteral("hostKeyChanged")] = m_hostKeyChanged.contains(name);
        e[QStringLiteral("uploadsQueued")] = s.value(QStringLiteral("uploadsQueued")).toInt();
        e[QStringLiteral("uploadsInProgress")] = s.value(QStringLiteral("uploadsInProgress")).toInt();
        e[QStringLiteral("erroredFiles")] = countFailed(s);
        e[QStringLiteral("waitingUnmount")] = m_unmountWhenDone.contains(name);
        const QStringList waiting = mounted ? QStringList() : dirtyFileNames(name);
        e[QStringLiteral("cachePending")] = waiting.size();
        e[QStringLiteral("waitingFiles")] = waiting;
        list << e;
    }
    if (list != m_remotes) {
        m_remotes = list;
        emit remotesChanged();
    }
    updatePolling();
    if (m_autoMount && !m_autoDone)
        QTimer::singleShot(0, this, &RcloneManager::autoMountStep);
}

// ---------------------------------------------------------------- mount at login

int RcloneManager::autoMountCount() const
{
    int n = 0;
    for (const QVariant& v : m_remotes)
        if (v.toMap().value(QStringLiteral("autoMount")).toBool())
            ++n;
    return n;
}

void RcloneManager::setAutoMount(const QString& name, bool on)
{
    if (!m_config.contains(name))
        return;
    m_settings.setValue(QStringLiteral("remote/") + name + QStringLiteral("/autoMount"), on);
    m_settings.sync();
    rebuild();
    updateAutostartUnit();
}

void RcloneManager::updateAutostartUnit()
{
    // the unit file is in the RPM; enabling only links it into
    // ~/.config/systemd/user/user-session.target.wants
    bool any = false;
    m_settings.beginGroup(QStringLiteral("remote"));
    for (const QString& g : m_settings.childGroups())
        any = any || m_settings.value(g + QStringLiteral("/autoMount"), false).toBool();
    m_settings.endGroup();
    // --no-reload: only the link for the next login matters, see pingThenStart()
    runSystemctl({ QStringLiteral("--user"), QStringLiteral("--no-reload"), any ? QStringLiteral("enable") : QStringLiteral("disable"),
                   Paths::autoMountUnit() },
                 [this, any](int code) {
                     if (code != 0)
                         setError(any ? QCoreApplication::translate("RcloneManager", "Automatisches Einbinden ließ sich nicht einschalten (systemctl --user enable %1)").arg(Paths::autoMountUnit())
                                      : QCoreApplication::translate("RcloneManager", "Automatisches Einbinden ließ sich nicht ausschalten (systemctl --user disable %1)").arg(Paths::autoMountUnit()));
                 });
}

// true while Android App Support is (probably) still coming up after boot
bool RcloneManager::appSupportStarting()
{
    const QString unit = QStringLiteral("appsupport@%1.service").arg(QDir::home().dirName());
    QProcess p;
    p.start(QStringLiteral("systemctl"), { QStringLiteral("show"), unit, QStringLiteral("-p"), QStringLiteral("LoadState"),
                                           QStringLiteral("-p"), QStringLiteral("ActiveState") });
    if (!p.waitForFinished(5000))
        return false;
    const QString out = QString::fromUtf8(p.readAllStandardOutput());
    if (!out.contains(QStringLiteral("LoadState=loaded")))
        return false; // no Android App Support
    if (out.contains(QStringLiteral("ActiveState=active"))) {
        // give its mounts a few seconds to settle
        if (m_appSupportUpAt == 0)
            m_appSupportUpAt = QDateTime::currentMSecsSinceEpoch();
        return QDateTime::currentMSecsSinceEpoch() - m_appSupportUpAt < 10000;
    }
    if (out.contains(QStringLiteral("ActiveState=activating")))
        return true;
    // not running: it may still be started early in the session, so wait
    // only during the first 4 minutes after boot
    QFile up(QStringLiteral("/proc/uptime"));
    if (!up.open(QIODevice::ReadOnly))
        return false;
    return up.readAll().split(' ').value(0).toDouble() < 240;
}

void RcloneManager::runAutoMount()
{
    m_autoMount = true;
    // no polling in the background run: mount() refreshes by itself
    m_active = false;
    // whatever happens: do not stay in the background for ever
    QTimer* watchdog = new QTimer(this);
    connect(watchdog, &QTimer::timeout, this, [this, watchdog]() {
        if (m_autoDone) {
            watchdog->stop();
            return;
        }
        if (!m_daemonRunning && !m_starting) {
            if (++m_autoStartFailures <= 5) {
                qInfo("fernablage automount: rclone service not running, trying again");
                startDaemon();
                return;
            }
        } else if (m_autoDeadline == 0 || QDateTime::currentMSecsSinceEpoch() < m_autoDeadline) {
            return; // waiting for the first unlock has no limit
        }
        qWarning("fernablage automount: giving up");
        m_autoDone = true;
        emit autoMountFinished();
    });
    watchdog->start(60000);
    if (!installed()) {
        qWarning("fernablage automount: rclone is not installed");
        m_autoDone = true;
        QTimer::singleShot(0, this, &RcloneManager::autoMountFinished);
    }
}

void RcloneManager::autoMountStep()
{
    if (!m_autoMount || m_autoDone)
        return;
    if (!m_daemonRunning) {
        // the service went away (stopped by an app instance, crashed): start it
        // again; the retry below calls refresh, which brings us back here
        if (!m_starting) {
            qInfo("fernablage automount: rclone service is gone, starting it again");
            setConfigState(QString());
            startDaemon();
        }
        return;
    }
    if (!configUsable())
        return;
    if (m_watchEnd == 0 && appSupportStarting()) {
        // Android App Support unmounts FUSE mounts while its container comes
        // up (all mounts share propagation; seen 2026-12-17: rclone reported
        // "Unmounted rclone mount" 3 s after our mount, during its start)
        if (!m_toldAppSupport)
            qInfo("fernablage automount: waiting for Android App Support to finish starting");
        m_toldAppSupport = true;
        if (!m_autoRetryScheduled) {
            m_autoRetryScheduled = true;
            QTimer::singleShot(5000, this, [this]() { m_autoRetryScheduled = false; autoMountStep(); });
        }
        return;
    }
    bool waiting = false;
    QStringList failed;
    const QVariantList remotes = m_remotes; // mount() replaces the list
    for (const QVariant& v : remotes) {
        const QVariantMap r = v.toMap();
        if (!r.value(QStringLiteral("autoMount")).toBool())
            continue;
        const QString name = r.value(QStringLiteral("name")).toString();
        if (r.value(QStringLiteral("mounted")).toBool()) {
            // let the read-ahead finish: it fills rclone's folder cache
            if (m_warmup.contains(name))
                waiting = true;
            continue;
        }
        if (m_busy.contains(name)) {
            waiting = true;
            continue;
        }
        // The old mount is still ending, or the last try was just now: look
        // again later. rebuild() calls this step at once after each try, which
        // would use up all of them within moments.
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        if (m_ending.contains(name) || (m_watchEnd > 0 && m_remounts < 5 && now - m_remountAt.value(name) < 10000)) {
            waiting = true;
            if (!m_autoRetryScheduled) {
                m_autoRetryScheduled = true;
                QTimer::singleShot(5000, this, [this]() { m_autoRetryScheduled = false; refresh(); autoMountStep(); });
            }
            continue;
        }
        if (m_watchEnd > 0) {
            // it was mounted and is gone, without the user: mount it again
            if (m_remounts < 5) {
                ++m_remounts;
                m_remountAt.insert(name, now);
                qInfo("fernablage automount: %s was unmounted from outside, mounting again", qPrintable(name));
                actionLog(QStringLiteral("automount: %1 was unmounted from outside, mounting again").arg(name));
                mount(name);
                waiting = true;
            }
            continue;
        }
        if (!m_autoTried.contains(name)) {
            m_autoTried.insert(name);
            qInfo("fernablage automount: mounting %s", qPrintable(name));
            mount(name);
            waiting = true;
            continue;
        }
        failed << name;
    }
    if (waiting || m_autoRetryScheduled)
        return;
    if (failed.isEmpty() && m_watchEnd == 0) {
        // stay a while and check that the mounts survive the rest of the boot
        // Android App Support goes on unmounting after it reports "active"
        // (its SD card daemon /system/bin/sdcard started 38 s later and the
        // mount was gone a second after, 2026-12-17): watch at least 2 minutes
        // and until 5 minutes after boot
        qint64 watchMs = 120000;
        QFile up(QStringLiteral("/proc/uptime"));
        if (up.open(QIODevice::ReadOnly)) {
            const qint64 toFive = qint64((300.0 - up.readAll().split(' ').value(0).toDouble()) * 1000);
            watchMs = qMax(watchMs, toFive);
        }
        m_watchEnd = QDateTime::currentMSecsSinceEpoch() + watchMs;
        qInfo("fernablage automount: mounted, watching for %d s", int(watchMs / 1000));
    }
    if (m_watchEnd > 0 && QDateTime::currentMSecsSinceEpoch() < m_watchEnd) {
        m_autoRetryScheduled = true;
        QTimer::singleShot(10000, this, [this]() { m_autoRetryScheduled = false; refresh(); autoMountStep(); });
        return;
    }
    if (failed.isEmpty() || m_autoRound >= 20) {
        if (!failed.isEmpty())
            qWarning("fernablage automount: giving up on %s", qPrintable(failed.join(QStringLiteral(", "))));
        m_autoDone = true;
        qInfo("fernablage automount: done");
        emit autoMountFinished();
        return;
    }
    qInfo("fernablage automount: %s failed, trying again in 30 s", qPrintable(failed.join(QStringLiteral(", "))));
    // probably no network yet: try again in 30 s (20 times = 10 minutes)
    ++m_autoRound;
    m_autoRetryScheduled = true;
    QTimer::singleShot(30000, this, [this, failed]() {
        m_autoRetryScheduled = false;
        for (const QString& n : failed)
            m_autoTried.remove(n);
        refresh();
        // refresh() does nothing while the service is down: the step restarts it
        autoMountStep();
    });
}

void RcloneManager::setBusy(const QString& name, const QString& text)
{
    if (text.isEmpty())
        m_busy.remove(name);
    else
        m_busy.insert(name, text);
    rebuild();
}

QString RcloneManager::mountPointFor(const QString& name) const
{
    return mountBase() + QLatin1Char('/') + name;
}

QString RcloneManager::fsFor(const QString& name) const
{
    QString sub = m_settings.value(QStringLiteral("remote/") + name + QStringLiteral("/subPath")).toString().trimmed();
    while (sub.startsWith(QLatin1Char('/')))
        sub.remove(0, 1);
    return name + QLatin1Char(':') + sub;
}

QVariantMap RcloneManager::remoteByName(const QString& name) const
{
    for (const QVariant& v : m_remotes) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("name")).toString() == name)
            return m;
    }
    return QVariantMap();
}

bool RcloneManager::isValidName(const QString& name) const
{
    static const QRegularExpression re(QStringLiteral("^[\\p{L}\\p{N}_][\\p{L}\\p{N}_.\\-]{0,63}$"));
    return re.match(name).hasMatch();
}

// ---------------------------------------------------------------- SFTP server keys

// Before every first contact with an SFTP server: its key is fetched once and
// remembered (known_hosts/<name>), and rclone refuses any other key from then
// on, before it sends the password. done("") = go on.
void RcloneManager::ensureHostKey(const QString& name, std::function<void(const QString&)> done)
{
    const QVariantMap params = m_config.value(name).toMap();
    const QString file = knownHostsFile(name);
    const QString configured = params.value(QStringLiteral("known_hosts_file")).toString();
    if (params.value(QStringLiteral("type")).toString() != QLatin1String("sftp")
        || !params.value(QStringLiteral("ssh")).toString().isEmpty() // an own ssh program does its own check
        || (!configured.isEmpty() && configured != file)) {
        done(QString());
        return;
    }
    const QString host = params.value(QStringLiteral("host")).toString().trimmed();
    QString port = params.value(QStringLiteral("port")).toString().trimmed();
    if (port.isEmpty())
        port = QStringLiteral("22");
    static const QRegularExpression hostRe(QStringLiteral("^[\\p{L}\\p{N}_\\[][\\p{L}\\p{N}_.:%\\-\\[\\]]*$"));
    static const QRegularExpression portRe(QStringLiteral("^\\d{1,5}$"));
    if (!hostRe.match(host).hasMatch() || !portRe.match(port).hasMatch()) {
        done(QCoreApplication::translate("RcloneManager", "Ungültige Serveradresse: %1").arg(host));
        return;
    }

    auto configure = [this, name, file, configured, done]() {
        if (configured == file) {
            done(QString());
            return;
        }
        QVariantMap opt;
        opt[QStringLiteral("nonInteractive")] = true;
        QVariantMap p;
        p[QStringLiteral("name")] = name;
        p[QStringLiteral("parameters")] = QVariantMap { { QStringLiteral("known_hosts_file"), file } };
        p[QStringLiteral("opt")] = opt;
        patientLimits(p);
        m_rc.call(QStringLiteral("config/update"), p, [this, name, file, done](const QVariantMap&, const QString& err) {
            if (err.isEmpty()) {
                QVariantMap params = m_config.value(name).toMap();
                params.insert(QStringLiteral("known_hosts_file"), file);
                m_config.insert(name, params);
            }
            done(err);
        }, 30000);
    };

    const QString tag = knownHostsTag(host, port);
    QFile f(file);
    if (f.open(QIODevice::ReadOnly) && QString::fromUtf8(f.readLine()).trimmed() == tag) {
        configure();
        return;
    }
    f.close();

    QString bare = host;
    bare.remove(QLatin1Char('[')).remove(QLatin1Char(']'));
    QProcess* p = new QProcess(this);
    connect(p, &QProcess::errorOccurred, this, [p, done](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart)
            return;
        p->deleteLater();
        done(QCoreApplication::translate("RcloneManager", "Das Programm ssh-keyscan fehlt (Paket openssh-clients). Ohne es lässt sich der Server nicht prüfen."));
    });
    connect(p, static_cast<void (QProcess::*)(int, QProcess::ExitStatus)>(&QProcess::finished), this,
            [this, p, name, file, tag, bare, port, configure, done](int, QProcess::ExitStatus) {
        p->deleteLater();
        QByteArray out;
        for (const QByteArray& line : p->readAllStandardOutput().split('\n')) {
            const QList<QByteArray> parts = line.trimmed().split(' ');
            if (!line.startsWith('#') && parts.size() >= 3)
                out += QStringLiteral("[%1]:%2 ").arg(bare, port).toUtf8() + parts.at(1) + ' ' + parts.at(2) + '\n';
        }
        if (out.isEmpty()) {
            done(QCoreApplication::translate("RcloneManager", "Der Server antwortet nicht (kein SSH-Schlüssel von %1, Port %2).").arg(bare, port));
            return;
        }
        QDir().mkpath(knownHostsDir());
        QSaveFile sf(file);
        if (!sf.open(QIODevice::WriteOnly) || sf.write(tag.toUtf8() + '\n' + out) < 0 || !sf.commit()) {
            done(QCoreApplication::translate("RcloneManager", "Kann %1 nicht schreiben").arg(file));
            return;
        }
        actionLog(QStringLiteral("%1: remembered the server key of %2: %3").arg(who(), name, hostKeyFingerprint(name)));
        configure();
    });
    p->start(QStringLiteral("/usr/bin/ssh-keyscan"), { QStringLiteral("-T"), QStringLiteral("15"), QStringLiteral("-p"), port, bare });
}

// The user accepts the server's new key: forget the old one, fetch it again
void RcloneManager::trustHostKey(const QString& name)
{
    if (m_busy.contains(name) || m_mountPoints.contains(name) || !m_config.contains(name))
        return;
    QFile::remove(knownHostsFile(name));
    m_remoteError.remove(name);
    m_hostKeyChanged.remove(name);
    actionLog(QStringLiteral("app: server key of %1 forgotten by the user").arg(name));
    setBusy(name, QCoreApplication::translate("RcloneManager", "Lese Serverschlüssel …"));
    ensureHostKey(name, [this, name](const QString& err) {
        if (!err.isEmpty())
            m_remoteError.insert(name, friendlyError(err));
        setBusy(name, QString());
    });
}

void RcloneManager::noteHostKey(const QString& name, const QString& err)
{
    if (err.contains(QStringLiteral("knownhosts: key")))
        m_hostKeyChanged.insert(name);
    else if (err.isEmpty())
        m_hostKeyChanged.remove(name);
}

// ---------------------------------------------------------------- mounts

void RcloneManager::mount(const QString& name)
{
    if (!m_daemonRunning || m_busy.contains(name) || m_mountPoints.contains(name) || !m_config.contains(name))
        return;
    if (m_ending.contains(name)) {
        // mounting now would mix up the old and the new mount in rclone's list
        m_remoteError.insert(name, QCoreApplication::translate("RcloneManager", "Die alte Verbindung wird noch beendet. Bitte in einer Minute noch einmal einbinden."));
        rebuild();
        refresh(); // reads the list again for the next try
        return;
    }
    const QString mp = mountPointFor(name);

    // a dead mount from a crashed rclone blocks the folder; a live one is
    // already ours (rcd's list was just not read yet): leave it alone
    if (mountedInSystem(mp)) {
        if (!isDeadMount(mp)) {
            refresh();
            return;
        }
        actionLog(QStringLiteral("removed dead mount %1 before mounting").arg(mp));
        QProcess::execute(Paths::shimDir() + QStringLiteral("/fusermount3"),
                          { QStringLiteral("-u"), QStringLiteral("-z"), mp });
    }
    const bool baseExisted = QFileInfo(mountBase()).isDir();
    if (!QDir().mkpath(mp)) {
        m_remoteError.insert(name, QCoreApplication::translate("RcloneManager", "Kann Ordner %1 nicht anlegen").arg(mp));
        rebuild();
        return;
    }
    if (!baseExisted)
        // file managers (also as root) list it; the mounts bring their own modes
        QFile::setPermissions(mountBase(), QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner
                                               | QFileDevice::ReadGroup | QFileDevice::ExeGroup
                                               | QFileDevice::ReadOther | QFileDevice::ExeOther);
    if (!QDir(mp).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System).isEmpty()) {
        m_remoteError.insert(name, QCoreApplication::translate("RcloneManager", "Ordner %1 ist nicht leer – dort wird nicht eingebunden").arg(mp));
        rebuild();
        return;
    }

    m_settings.beginGroup(QStringLiteral("remote/") + name);
    const QString cacheMode = m_settings.value(QStringLiteral("cacheMode"), QStringLiteral("writes")).toString();
    const bool readOnly = m_settings.value(QStringLiteral("readOnly"), false).toBool();
    const QString dirCacheTime = m_settings.value(QStringLiteral("dirCacheTime"), QStringLiteral("1m")).toString();
    m_settings.endGroup();

    QVariantMap vfs;
    vfs[QStringLiteral("CacheMode")] = cacheMode;
    // Not 0 s: File Browser and the Files app copy with QFile::copy(), which
    // writes "qt_temp.XXXXXX", closes it and only then renames it. An upload
    // that has started by then stays on the server under that name.
    vfs[QStringLiteral("WriteBack")] = QStringLiteral("5s");
    vfs[QStringLiteral("ReadOnly")] = readOnly;
    // how long folder lists come from memory (a sleeping USB drive behind a
    // router takes seconds to answer)
    vfs[QStringLiteral("DirCacheTime")] = dirCacheTime;
    QVariantMap mountOpt;
    // lets File Browser's root mode see the folder too
    mountOpt[QStringLiteral("AllowOther")] = true;
    mountOpt[QStringLiteral("VolumeName")] = name;

    QVariantMap p;
    p[QStringLiteral("fs")] = fsFor(name);
    p[QStringLiteral("mountPoint")] = mp;
    p[QStringLiteral("mountType")] = QStringLiteral("mount");
    p[QStringLiteral("vfsOpt")] = vfs;
    p[QStringLiteral("mountOpt")] = mountOpt;

    m_remoteError.remove(name);
    setBusy(name, QCoreApplication::translate("RcloneManager", "Verbinde …"));
    auto mounted = [this, name, mp](const QVariantMap&, const QString& err) {
        noteHostKey(name, err);
        if (!err.isEmpty()) {
            if (m_autoMount)
                qWarning("fernablage automount: %s: %s", qPrintable(name), qPrintable(err));
            m_remoteError.insert(name, friendlyError(err));
            QDir().rmdir(mp);
            m_busy.remove(name);
            refresh();
            return;
        }
        if (m_autoMount)
            qInfo("fernablage automount: %s mounted", qPrintable(name));
        // known right away, not only after the next refresh (the automount
        // step would otherwise count it as failed)
        m_unresponsive.remove(name);
        m_mountPoints.insert(name, mp);
        m_mountFs.insert(name, fsFor(name));
        m_busy.remove(name);
        refresh();
        warmUp(name);
    };
    limitWaiting(name, p);
    ensureHostKey(name, [this, p, mounted](const QString& err) {
        if (!err.isEmpty())
            mounted(QVariantMap(), err);
        else
            m_rc.call(QStringLiteral("mount/mount"), p, mounted, 120000);
    });
}

// Reads the main folder and the folders right below it into rclone's
// directory cache, so a file manager does not freeze while the server (or a
// sleeping drive) answers. Runs in the background: the mount is usable and
// can be disconnected meanwhile (that stops the warm-up).
void RcloneManager::warmUp(const QString& name)
{
    const int gen = ++m_warmGen[name];
    // the running mount's path: the subfolder may have been edited since
    const QString fs = m_mountFs.value(name, fsFor(name));
    m_warmup.insert(name, QCoreApplication::translate("RcloneManager", "Lese Ordner …"));
    rebuild();
    m_rc.call(QStringLiteral("vfs/refresh"), { { QStringLiteral("fs"), fs } },
              [this, name, fs, gen](const QVariantMap&, const QString& err) {
        if (m_warmGen.value(name) != gen)
            return;
        if (!err.isEmpty()) {
            stopWarmUp(name);
            return;
        }
        QVariantMap opt;
        opt[QStringLiteral("dirsOnly")] = true;
        opt[QStringLiteral("noModTime")] = true;
        opt[QStringLiteral("noMimeType")] = true;
        QVariantMap p { { QStringLiteral("fs"), fs }, { QStringLiteral("remote"), QString() }, { QStringLiteral("opt"), opt } };
        limitWaiting(name, p);
        m_rc.call(QStringLiteral("operations/list"), p,
                  [this, name, fs, gen](const QVariantMap& r, const QString& err) {
            if (m_warmGen.value(name) != gen)
                return;
            QStringList dirs;
            if (err.isEmpty()) {
                for (const QVariant& v : r.value(QStringLiteral("list")).toList()) {
                    const QString path = v.toMap().value(QStringLiteral("Path")).toString();
                    if (!path.isEmpty() && dirs.size() < 50)
                        dirs << path;
                }
            }
            warmStep(name, fs, dirs, 0, gen);
        }, 300000);
    }, 300000);
}

// Qt.openUrlExternally() fails for folders ("empty file"), and Jolla's file
// manager only opens the home folder and external drives. File Browser takes
// the folder as argument. Not --single-instance: a running File Browser would
// only be raised, without going to the folder.
void RcloneManager::openFolder(const QString& name)
{
    if (!m_mountPoints.contains(name))
        return;
    const QString mp = m_mountPoints.value(name);
    const QString browser = QStringLiteral("/usr/bin/harbour-file-browser");
    m_remoteError.remove(name);
    if (!QFileInfo(browser).isExecutable())
        m_remoteError.insert(name, QCoreApplication::translate("RcloneManager", "„File Browser“ ist nicht installiert. Der Ordner liegt unter %1").arg(mp));
    else if (!QProcess::startDetached(QStringLiteral("/usr/bin/invoker"),
                                      { QStringLiteral("--type=silica-qt5"), QStringLiteral("--no-wait"),
                                        QStringLiteral("--desktop-file=harbour-file-browser.desktop"), browser, mp }))
        m_remoteError.insert(name, QCoreApplication::translate("RcloneManager", "File Browser ließ sich nicht starten. Der Ordner liegt unter %1").arg(mp));
    rebuild();
}

// FTP and SMB servers do not report changes, so something another device added
// stays hidden until DirCacheTime is over. rclone keeps folders with changes
// that are not uploaded yet.
void RcloneManager::rereadFolders(const QString& name)
{
    if (!m_mountPoints.contains(name) || m_busy.contains(name))
        return;
    stopWarmUp(name);
    const int gen = ++m_warmGen[name];
    m_remoteError.remove(name);
    m_warmup.insert(name, QCoreApplication::translate("RcloneManager", "Lese Ordner …"));
    rebuild();
    m_rc.call(QStringLiteral("vfs/forget"), { { QStringLiteral("fs"), m_mountFs.value(name, fsFor(name)) } },
              [this, name, gen](const QVariantMap&, const QString& err) {
        if (m_warmGen.value(name) != gen)
            return; // unmounted meanwhile
        if (!err.isEmpty()) {
            m_remoteError.insert(name, friendlyError(err));
            m_warmup.remove(name);
            rebuild();
            return;
        }
        warmUp(name);
    }, 30000);
}

void RcloneManager::warmStep(const QString& name, const QString& fs, const QStringList& dirs, int i, int gen)
{
    if (m_warmGen.value(name) != gen)
        return;
    if (i >= dirs.size()) {
        stopWarmUp(name);
        return;
    }
    m_warmup.insert(name, QCoreApplication::translate("RcloneManager", "Lese Ordner %1/%2 …").arg(i + 1).arg(dirs.size()));
    rebuild();
    m_rc.call(QStringLiteral("vfs/refresh"), { { QStringLiteral("fs"), fs }, { QStringLiteral("dir"), dirs.at(i) } },
              [this, name, fs, dirs, i, gen](const QVariantMap& r, const QString& err) {
        // Do not go on asking a server that has stopped answering: each
        // folder would block the mount until the time limit
        const QString result = err + r.value(QStringLiteral("result")).toMap().value(dirs.at(i)).toString();
        if (isTimeout(r, result)) {
            if (m_warmGen.value(name) == gen) {
                actionLog(QStringLiteral("reading folders of %1 stopped: %2").arg(name, result));
                stopWarmUp(name);
            }
            return;
        }
        warmStep(name, fs, dirs, i + 1, gen);
    }, 300000);
}

void RcloneManager::stopWarmUp(const QString& name)
{
    ++m_warmGen[name];
    if (m_warmup.remove(name))
        rebuild();
}

void RcloneManager::unmount(const QString& name, bool force)
{
    if (!m_mountPoints.contains(name) || m_busy.contains(name))
        return;
    const QString mp = m_mountPoints.value(name);
    if (force) {
        m_unmountWhenDone.remove(name);
        if (m_unresponsive.contains(name))
            releaseMount(name, mp, fuseConnection(mp));
        else
            doUnmount(name, mp, true, true);
        return;
    }
    if (m_unresponsive.contains(name)) {
        emit unmountBlocked(name, -1, 0); // known already, do not wait again
        return;
    }
    setBusy(name, QCoreApplication::translate("RcloneManager", "Trenne …"));
    // ask rclone right now, the last poll may be old
    m_rc.call(QStringLiteral("vfs/stats"), { { QStringLiteral("fs"), m_mountFs.value(name) } },
              [this, name, mp](const QVariantMap& r, const QString& err) {
                  const QVariantMap s = r.value(QStringLiteral("diskCache")).toMap();
                  noteResponse(name, r, err);
                  setBusy(name, QString());
                  if (!err.isEmpty()) {
                      // unknown is not "nothing to upload": let the user decide
                      actionLog(QStringLiteral("vfs/stats of %1 failed: %2").arg(name, err));
                      emit unmountBlocked(name, -1, 0);
                      return;
                  }
                  if (countPending(s) + countFailed(s) > 0) {
                      emit unmountBlocked(name, countPending(s), countFailed(s));
                      return;
                  }
                  doUnmount(name, mp, false, true);
              }, 10000);
}

// Calls done(true) if requests to the connection stay without an answer for
// 3 s, done(false) as soon as there is none.
void RcloneManager::whenStuck(const QString& conn, std::function<void(bool)> done, int checks)
{
    if (fuseWaiting(conn) == 0)
        done(false);
    else if (checks <= 0)
        done(true);
    else
        QTimer::singleShot(100, this, [this, conn, done, checks]() { whenStuck(conn, done, checks - 1); });
}

// force: the user wants it now, so programs that hang in the folder are
// released (they get an error). Without it a running copy may finish, even one
// we cannot see (root): the connection then ends by itself.
// ask: the user is waiting for it, so offer to end the programs in the way.
void RcloneManager::doUnmount(const QString& name, const QString& mountPoint, bool force, bool ask)
{
    stopWarmUp(name);
    m_remoteError.remove(name);
    setBusy(name, QCoreApplication::translate("RcloneManager", "Trenne …"));
    actionLog(QStringLiteral("unmount %1 (by the user)").arg(name));
    const QString conn = fuseConnection(mountPoint);
    // Not with rclone's mount/unmount: it closes the cache first and then finds
    // the folder busy. The mount stays, but open files fail and new ones are not
    // uploaded (rclone 1.76.1, 2026-12-31). The system call changes nothing if
    // the folder is in use; otherwise rclone notices the end and cleans up.
    QProcess* p = new QProcess(this);
    auto ended = [this, p, name, mountPoint, conn, force, ask](int) {
        p->deleteLater();
        auto done = [this, name](const QString& err) {
            if (!err.isEmpty())
                m_remoteError.insert(name, err);
            m_busy.remove(name);
            refresh();
        };
        if (!mountedInSystem(mountPoint)) {
            QDir().rmdir(mountPoint);
            // give rclone a moment to see the end of the mount
            QTimer::singleShot(1000, this, [done]() { done(QString()); });
            return;
        }
        const QList<Program> programs = programsUsing(mountPoint);
        if (!programs.isEmpty()) {
            const QString text = QCoreApplication::translate("RcloneManager", "Ordner wird noch benutzt von: %1").arg(programNames(programs).join(QStringLiteral(", ")));
            auto inUse = [this, name, programs, force, ask, done, text]() {
                done(text);
                if (!ask)
                    return;
                QVariantList list;
                bool all = true;
                for (const Program& p : programs) {
                    all = all && mayEnd(p);
                    list << QVariantMap{ { QStringLiteral("pid"), p.pid }, { QStringLiteral("start"), p.start },
                                         { QStringLiteral("name"), p.name } };
                }
                emit unmountInUse(name, list, programNames(programs).join(QStringLiteral(", ")), all, force);
            };
            if (!force) {
                inUse();
                return;
            }
            whenStuck(conn, [this, name, mountPoint, conn, inUse](bool stuck) {
                if (stuck)
                    releaseMount(name, mountPoint, conn);
                else
                    inUse();
            });
            return;
        }
        // No process of ours uses it: root does, or a copy of the mount in
        // another mount namespace (Android App Support or a sandboxed app that
        // started after the mount; all mounts on the J2 are shared). A lazy
        // unmount detaches it everywhere; what is open goes on until it is closed.
        actionLog(QStringLiteral("unmount %1: busy without a user process, lazy unmount").arg(name));
        QProcess::execute(Paths::shimDir() + QStringLiteral("/fusermount3"),
                          { QStringLiteral("-u"), QStringLiteral("-z"), mountPoint });
        if (mountedInSystem(mountPoint)) {
            done(QCoreApplication::translate("RcloneManager", "Ordner wird noch benutzt"));
            return;
        }
        QDir().rmdir(mountPoint);
        QTimer::singleShot(1500, this, [this, name, mountPoint, conn, force, done]() {
            if (!force) {
                done(QString());
                return;
            }
            whenStuck(conn, [this, name, mountPoint, conn, done](bool stuck) {
                if (stuck)
                    releaseMount(name, mountPoint, conn);
                else
                    done(QString());
            });
        });
    };
    connect(p, static_cast<void (QProcess::*)(int, QProcess::ExitStatus)>(&QProcess::finished), this, ended);
    connect(p, &QProcess::errorOccurred, this, [ended](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart)
            ended(-1);
    });
    p->start(Paths::shimDir() + QStringLiteral("/fusermount3"), { QStringLiteral("-u"), mountPoint });
}

void RcloneManager::noteResponse(const QString& name, const QVariantMap& reply, const QString& err)
{
    // an error that comes at once says nothing about the server
    if (!err.isEmpty() && !isTimeout(reply, err))
        return;
    // a late answer about a mount that is gone says nothing about the next one
    if (!m_mountPoints.contains(name) || err.isEmpty() == !m_unresponsive.contains(name))
        return;
    if (err.isEmpty())
        m_unresponsive.remove(name);
    else
        m_unresponsive.insert(name);
    actionLog(QStringLiteral("%1 %2").arg(name, err.isEmpty() ? QStringLiteral("answers again")
                                                             : QStringLiteral("does not answer: ") + err));
}

// WebDAV and the cloud services keep rclone's own limits: they may need
// minutes to put a large upload together. rclone uses one HTTP client for all
// of them, with the limits of the first call, so every call needs these.
void RcloneManager::patientLimits(QVariantMap& params)
{
    params[QStringLiteral("_config")] = QVariantMap { { QStringLiteral("Timeout"), QStringLiteral("5m") },
                                                      { QStringLiteral("ConnectTimeout"), QStringLiteral("1m") } };
}

// rclone waits up to 5 minutes for a server that has stopped answering, and
// every program that looks into the folder waits with it (Fritz!Box FTP,
// 2026-12-25 and 2026-12-31). One minute is plenty for a server at home, even
// with a sleeping drive.
// Every call that opens the connection needs this: rclone keeps the opened
// connection, with the limits of the first call.
void RcloneManager::limitWaiting(const QString& name, QVariantMap& params) const
{
    static const QStringList types = { QStringLiteral("ftp"), QStringLiteral("sftp"), QStringLiteral("smb") };
    if (!types.contains(m_config.value(name).toMap().value(QStringLiteral("type")).toString())) {
        patientLimits(params);
        return;
    }
    params[QStringLiteral("_config")] = QVariantMap { { QStringLiteral("Timeout"), QStringLiteral("60s") },
                                                      { QStringLiteral("ConnectTimeout"), QStringLiteral("20s") },
                                                      { QStringLiteral("LowLevelRetries"), 3 } };
}

// Takes a mount away that does not answer. Programs waiting for it get an
// error; files not uploaded yet stay in the cache for the next mount.
void RcloneManager::releaseMount(const QString& name, const QString& mountPoint, const QString& conn)
{
    stopWarmUp(name);
    m_remoteError.remove(name);
    setBusy(name, QCoreApplication::translate("RcloneManager", "Trenne …"));
    // conn may be old: never end a connection that belongs to another mount
    bool foreign = false;
    for (const QString& mp : rcloneMountsInSystem())
        foreign = foreign || (mp != systemPath(mountPoint) && fuseConnection(mp) == conn);
    const bool ended = !foreign && abortFuse(conn);
    actionLog(QStringLiteral("released %1: connection %2 %3").arg(name, conn.isEmpty() ? QStringLiteral("-") : conn,
                                                                  ended ? QStringLiteral("ended") : QStringLiteral("was gone")));
    if (mountedInSystem(mountPoint))
        QProcess::execute(Paths::shimDir() + QStringLiteral("/fusermount3"),
                          { QStringLiteral("-u"), QStringLiteral("-z"), mountPoint });
    if (mountedInSystem(mountPoint)) {
        m_remoteError.insert(name, QCoreApplication::translate("RcloneManager", "Ordner wird noch benutzt"));
        m_busy.remove(name);
        refresh();
        return;
    }
    QDir().rmdir(mountPoint);
    m_mountPoints.remove(name);
    m_mountFs.remove(name);
    m_stats.remove(name);
    m_unresponsive.remove(name);
    m_unmountWhenDone.remove(name);
    rebuild();

    // rclone itself may go on waiting for the server and still list the mount.
    // A restart ends that, but only if it costs no other mount.
    QTimer::singleShot(1500, this, [this, name]() {
        m_rc.call(QStringLiteral("mount/listmounts"), QVariantMap(), [this, name](const QVariantMap& r, const QString& err) {
            m_busy.remove(name);
            const QVariantList listed = r.value(QStringLiteral("mountPoints")).toList();
            bool others = !m_busy.isEmpty();
            const QString base = systemPath(mountBase()) + QLatin1Char('/');
            for (const QString& mp : rcloneMountsInSystem())
                others = others || mp.startsWith(base) || mp.startsWith(mountBase() + QLatin1Char('/'));
            if (others || (err.isEmpty() && listed.isEmpty())) {
                refresh();
                return;
            }
            // The automount run after login may be mounting another connection
            // with this service, which nothing here shows yet.
            runSystemctl({ QStringLiteral("--user"), QStringLiteral("is-active"), QStringLiteral("--quiet"), Paths::autoMountUnit() },
                         [this](int code) {
                if (code == 0 || !m_busy.isEmpty()) {
                    refresh();
                    return;
                }
                actionLog(QStringLiteral("%1: rclone service restarted (still waiting for the server)").arg(who()));
                setConfigState(QString()); // the new process needs the key again
                setDaemonRunning(false);
                setStarting(true);
                m_ending.clear();
                rebuild();
                // Asked nicely, rclone would first wait for the server again.
                // Nothing is mounted, and waiting uploads are on the disk.
                runSystemctl({ QStringLiteral("--user"), QStringLiteral("kill"), QStringLiteral("--signal=SIGKILL"), Paths::unitName() },
                             [this](int) {
                                 runSystemctl({ QStringLiteral("--user"), QStringLiteral("restart"), Paths::unitName() },
                                              [this](int) { waitForDaemon(30, true); });
                             });
            });
        }, 5000);
    });
}

// Ends the programs the user was shown and unmounts then. Only these: one
// that came later is not touched, the next attempt shows it. They are asked
// first and forced after 3 s.
void RcloneManager::endProgramsAndUnmount(const QString& name, const QVariantList& shown, bool force)
{
    if (!m_mountPoints.contains(name) || m_busy.contains(name))
        return;
    QList<Program> targets;
    for (const Program& p : programsUsing(m_mountPoints.value(name))) {
        for (const QVariant& v : shown) {
            const QVariantMap m = v.toMap();
            if (m.value(QStringLiteral("pid")).toInt() == p.pid && m.value(QStringLiteral("start")).toString() == p.start && mayEnd(p))
                targets << p;
        }
    }
    setBusy(name, QCoreApplication::translate("RcloneManager", "Beende Programme …"));
    // step 0 asks, then checks every 100 ms; 30 forces; 50 gives up
    QSharedPointer<std::function<void(int)>> step(new std::function<void(int)>);
    QWeakPointer<std::function<void(int)>> weak = step;
    *step = [this, name, force, targets, weak](int n) {
        bool running = false;
        for (const Program& p : targets) {
            if (!stillRuns(p))
                continue;
            running = true;
            if (n == 0 || n == 30) {
                ::kill(p.pid, n == 0 ? SIGTERM : SIGKILL);
                actionLog(QStringLiteral("unmount %1: %2 %3 (%4) for the user")
                              .arg(name, n == 0 ? QStringLiteral("ended") : QStringLiteral("forced")).arg(p.name).arg(p.pid));
            }
        }
        if (running && n < 50) {
            QSharedPointer<std::function<void(int)>> next = weak.toStrongRef();
            QTimer::singleShot(100, this, [next, n]() { (*next)(n + 1); });
            return;
        }
        // the usual way again, with its check for uploads
        setBusy(name, QString());
        unmount(name, force);
    };
    (*step)(0);
}

void RcloneManager::unmountWhenDone(const QString& name)
{
    if (!m_mountPoints.contains(name))
        return;
    m_unmountWhenDone.insert(name);
    m_remoteError.remove(name);
    rebuild();
    refresh();
}

void RcloneManager::cancelUnmountWhenDone(const QString& name)
{
    m_unmountWhenDone.remove(name);
    rebuild();
}

// ---------------------------------------------------------------- config

void RcloneManager::saveRemote(bool isNew, const QString& name, const QString& type,
                               const QVariantMap& params, const QVariantMap& appOpts)
{
    if (!m_daemonRunning) {
        setError(QCoreApplication::translate("RcloneManager", "rclone-Dienst läuft nicht"));
        return;
    }
    if (m_configState != QLatin1String("encrypted")) {
        setError(m_configState == QLatin1String("pending")
                     ? QCoreApplication::translate("RcloneManager", "Die Zugangsdaten werden verschlüsselt, sobald keine Verbindung mehr eingebunden ist. Erst danach lassen sich Verbindungen speichern.")
                     : QCoreApplication::translate("RcloneManager", "Zugangsdaten können nicht verschlüsselt werden – Speichern ist gesperrt."));
        return;
    }
    if (!isValidName(name)) {
        setError(QCoreApplication::translate("RcloneManager", "Ungültiger Name: nur Buchstaben, Ziffern, _ . -"));
        return;
    }
    if (isNew && m_config.contains(name)) {
        setError(QCoreApplication::translate("RcloneManager", "Es gibt schon eine Verbindung „%1“").arg(name));
        return;
    }

    QVariantMap clean;
    for (auto it = params.constBegin(); it != params.constEnd(); ++it) {
        const QString v = it.value().toString();
        // An empty password keeps the stored one. Another emptied field is
        // sent when it had a value: rclone then uses its default.
        if (v.isEmpty() && (kSecretKeys.contains(it.key())
                            || m_config.value(name).toMap().value(it.key()).toString().isEmpty()))
            continue;
        clean.insert(it.key(), v);
    }

    // files waiting in the cache belong to the old folder: they would stay there for ever
    const QString newSub = appOpts.value(QStringLiteral("subPath")).toString().trimmed();
    const int waiting = isNew || newSub == m_settings.value(QStringLiteral("remote/") + name + QStringLiteral("/subPath")).toString()
        ? 0 : dirtyFilesInCache(name);
    if (waiting > 0) {
        setError(QCoreApplication::translate("RcloneManager", "„%1“: %2 Dateien sind noch nicht hochgeladen. Der Unterordner lässt sich erst danach ändern.")
                     .arg(name).arg(waiting));
        return;
    }

    clearError();
    m_triedDrives.clear();
    m_pendingOpts.insert(name, appOpts); // written once rclone has accepted the connection
    setBusy(name, QCoreApplication::translate("RcloneManager", "Speichere …"));

    QVariantMap opt;
    opt[QStringLiteral("obscure")] = true;
    opt[QStringLiteral("nonInteractive")] = true;
    QVariantMap p;
    p[QStringLiteral("name")] = name;
    p[QStringLiteral("parameters")] = clean;
    p[QStringLiteral("opt")] = opt;
    if (isNew)
        p[QStringLiteral("type")] = type;
    patientLimits(p);

    m_rc.call(isNew ? QStringLiteral("config/create") : QStringLiteral("config/update"), p,
              [this, name](const QVariantMap& resp, const QString& err) {
                  if (!err.isEmpty())
                      finishSave(name, err);
                  else
                      continueConfig(name, resp, 0);
              }, 60000);
}

void RcloneManager::saveOptions(const QString& name, const QVariantMap& appOpts)
{
    m_settings.beginGroup(QStringLiteral("remote/") + name);
    m_settings.setValue(QStringLiteral("subPath"), appOpts.value(QStringLiteral("subPath")).toString().trimmed());
    m_settings.setValue(QStringLiteral("cacheMode"), appOpts.value(QStringLiteral("cacheMode"), QStringLiteral("writes")).toString());
    m_settings.setValue(QStringLiteral("readOnly"), appOpts.value(QStringLiteral("readOnly")).toBool());
    const bool autoBefore = m_settings.value(QStringLiteral("autoMount"), false).toBool();
    const bool autoAfter = appOpts.value(QStringLiteral("autoMount"), autoBefore).toBool();
    m_settings.setValue(QStringLiteral("autoMount"), autoAfter);
    if (autoAfter != autoBefore)
        QTimer::singleShot(0, this, &RcloneManager::updateAutostartUnit);
    m_settings.setValue(QStringLiteral("dirCacheTime"), appOpts.value(QStringLiteral("dirCacheTime"), QStringLiteral("1m")).toString());
    m_settings.endGroup();
    m_settings.sync();
}

void RcloneManager::continueConfig(const QString& name, const QVariantMap& resp, int round)
{
    // backends like OneDrive ask follow-up questions (which drive?): take the defaults
    const QString state = resp.value(QStringLiteral("State")).toString();
    const QString error = resp.value(QStringLiteral("Error")).toString();
    if (state.isEmpty()) {
        finishSave(name, error);
        return;
    }
    const QVariantMap option = resp.value(QStringLiteral("Option")).toMap();
    const QString optName = option.value(QStringLiteral("Name")).toString();
    QString result;
    if (optName == QLatin1String("config_refresh_token")) {
        // the token came from our own login: never start another browser login
        result = QStringLiteral("false");
    } else if (optName == QLatin1String("config_driveid")) {
        // A personal Microsoft account lists hidden system drives too
        // ("ODCMetadataArchive", "Bundles_…", GUIDs), and rclone's default is
        // often one of them, which fails with "ObjectHandle is Invalid".
        // Prefer the drive named "OneDrive"; after a failure rclone asks
        // again, then try the next drive.
        const QVariantList ex = option.value(QStringLiteral("Examples")).toList();
        QStringList preferred, others;
        for (const QVariant& v : ex) {
            const QVariantMap m = v.toMap();
            const QString id = m.value(QStringLiteral("Value")).toString();
            const QString help = m.value(QStringLiteral("Help")).toString();
            if (id.isEmpty())
                continue;
            if (help.startsWith(QStringLiteral("OneDrive ")) || help == QLatin1String("OneDrive")
                || help.startsWith(QStringLiteral("Documents")) || help.startsWith(QStringLiteral("Dokumente")))
                preferred << id;
            else
                others << id;
        }
        for (const QString& id : preferred + others) {
            if (!m_triedDrives.contains(id)) {
                result = id;
                m_triedDrives.insert(id);
                break;
            }
        }
        if (result.isEmpty()) {
            finishSave(name, QCoreApplication::translate("RcloneManager", "Keines der OneDrive-Laufwerke ließ sich öffnen%1")
                                 .arg(error.isEmpty() ? QString() : QStringLiteral(": ") + error));
            return;
        }
    } else {
        const QVariant def = option.value(QStringLiteral("Default"));
        result = def.type() == QVariant::Bool ? (def.toBool() ? QStringLiteral("true") : QStringLiteral("false")) : def.toString();
        if (result.isEmpty()) {
            const QVariantList ex = option.value(QStringLiteral("Examples")).toList();
            if (!ex.isEmpty())
                result = ex.first().toMap().value(QStringLiteral("Value")).toString();
        }
    }
    if (round >= 40 || (result.isEmpty() && option.value(QStringLiteral("Required")).toBool())) {
        finishSave(name, QCoreApplication::translate("RcloneManager", "Die Einrichtung fragt nach „%1“, das kann die App nicht beantworten%2")
                             .arg(optName, error.isEmpty() ? QString() : QStringLiteral(": ") + error));
        return;
    }
    QVariantMap opt;
    opt[QStringLiteral("continue")] = true;
    opt[QStringLiteral("nonInteractive")] = true;
    opt[QStringLiteral("obscure")] = true;
    opt[QStringLiteral("state")] = state;
    opt[QStringLiteral("result")] = result;
    QVariantMap p;
    p[QStringLiteral("name")] = name;
    p[QStringLiteral("parameters")] = QVariantMap();
    p[QStringLiteral("opt")] = opt;
    patientLimits(p);
    m_rc.call(QStringLiteral("config/update"), p, [this, name, round](const QVariantMap& r, const QString& err) {
        if (!err.isEmpty())
            finishSave(name, err);
        else
            continueConfig(name, r, round + 1);
    }, 60000);
}

void RcloneManager::finishSave(const QString& name, const QString& error)
{
    m_busy.remove(name);
    const QVariantMap appOpts = m_pendingOpts.take(name);
    if (!error.isEmpty()) {
        setError(QStringLiteral("%1: %2").arg(name, friendlyError(error)));
    } else {
        if (!appOpts.isEmpty())
            saveOptions(name, appOpts);
        if (m_mountPoints.contains(name))
            m_remoteError.insert(name, QCoreApplication::translate("RcloneManager", "Änderungen gelten nach erneutem Einbinden"));
        emit remoteSaved(name);
    }
    refresh();
}

void RcloneManager::deleteRemote(const QString& name)
{
    if (m_mountPoints.contains(name)) {
        setError(QCoreApplication::translate("RcloneManager", "„%1“ ist eingebunden – erst trennen").arg(name));
        return;
    }
    if (m_ending.contains(name)) {
        refuseEnding(name);
        return;
    }
    const int dirty = dirtyFilesInCache(name);
    if (dirty > 0) {
        setError(QCoreApplication::translate("RcloneManager", "„%1“: %2 Dateien sind noch nicht hochgeladen. Erst einbinden und warten, bis sie hochgeladen sind.")
                     .arg(name).arg(dirty));
        return;
    }
    m_rc.call(QStringLiteral("config/delete"), { { QStringLiteral("name"), name } },
              [this, name](const QVariantMap&, const QString& err) {
                  if (!err.isEmpty()) {
                      setError(QStringLiteral("%1: %2").arg(name, err));
                  } else {
                      const bool hadAuto = m_settings.value(QStringLiteral("remote/") + name + QStringLiteral("/autoMount"), false).toBool();
                      m_settings.remove(QStringLiteral("remote/") + name);
                      if (hadAuto)
                          QTimer::singleShot(500, this, &RcloneManager::updateAutostartUnit);
                      m_remoteError.remove(name);
                      m_hostKeyChanged.remove(name);
                      QFile::remove(knownHostsFile(name));
                      // only clean cache files are left (checked above)
                      QDir(Paths::cacheDir() + QStringLiteral("/vfs/") + name).removeRecursively();
                      QDir(Paths::cacheDir() + QStringLiteral("/vfsMeta/") + name).removeRecursively();
                  }
                  refresh();
              });
}

void RcloneManager::testRemote(const QString& name)
{
    QVariantMap opt;
    opt[QStringLiteral("noModTime")] = true;
    opt[QStringLiteral("noMimeType")] = true;
    QVariantMap p;
    p[QStringLiteral("fs")] = fsFor(name);
    p[QStringLiteral("remote")] = QString();
    p[QStringLiteral("opt")] = opt;
    limitWaiting(name, p);
    auto tested = [this, name](const QVariantMap& r, const QString& err) {
        noteHostKey(name, err);
        rebuild();
        if (!err.isEmpty())
            emit testFinished(name, false, friendlyError(err));
        else
            emit testFinished(name, true, QCoreApplication::translate("RcloneManager", "Verbindung in Ordnung – %1 Einträge im Hauptordner")
                                              .arg(r.value(QStringLiteral("list")).toList().size()));
    };
    ensureHostKey(name, [this, p, tested](const QString& err) {
        if (!err.isEmpty())
            tested(QVariantMap(), err);
        else
            m_rc.call(QStringLiteral("operations/list"), p, tested, 90000);
    });
}

void RcloneManager::queryAbout(const QString& name)
{
    auto answer = [this, name](const QVariantMap& r, const QString& err) {
                  noteHostKey(name, err);
                  if (!err.isEmpty() || r.isEmpty()) {
                      rebuild();
                      emit aboutResult(name, false, 0, 0, 0, err);
                      return;
                  }
                  const double total = r.value(QStringLiteral("total"), -1).toDouble();
                  const double used = r.value(QStringLiteral("used"), -1).toDouble();
                  const double free = r.value(QStringLiteral("free"), -1).toDouble();
                  emit aboutResult(name, true, total, used, free, QString());
              };
    QVariantMap p { { QStringLiteral("fs"), fsFor(name) } };
    limitWaiting(name, p);
    ensureHostKey(name, [this, p, answer](const QString& err) {
        if (!err.isEmpty())
            answer(QVariantMap(), err);
        else
            m_rc.call(QStringLiteral("operations/about"), p, answer, 60000);
    });
}

// ---------------------------------------------------------------- OAuth

void RcloneManager::startAuthorize(const QString& type)
{
    cancelAuthorize();
    if (!installed())
        return;
    m_authOutput.clear();
    QProcess* p = new QProcess(this);
    m_authProc = p;
    p->setProcessChannelMode(QProcess::MergedChannels);
    connect(p, &QProcess::readyRead, this, [this, p]() {
        const bool hadUrl = m_authOutput.contains(QStringLiteral("following link:"));
        m_authOutput += QString::fromUtf8(p->readAll());
        if (!hadUrl) {
            const QRegularExpressionMatch m = QRegularExpression(QStringLiteral("following link:\\s*(\\S+)")).match(m_authOutput);
            if (m.hasMatch())
                emit authUrl(m.captured(1));
        }
    });
    connect(p, static_cast<void (QProcess::*)(int, QProcess::ExitStatus)>(&QProcess::finished), this,
            [this, p](int code, QProcess::ExitStatus st) {
                m_authOutput += QString::fromUtf8(p->readAll());
                p->deleteLater();
                if (m_authProc == p) {
                    m_authProc = nullptr;
                    emit authorizingChanged();
                } else {
                    return; // cancelled
                }
                const int a = m_authOutput.indexOf(QStringLiteral("--->"));
                const int b = m_authOutput.indexOf(QStringLiteral("<---End paste"));
                if (st == QProcess::NormalExit && code == 0 && a >= 0 && b > a) {
                    emit authToken(m_authOutput.mid(a + 4, b - a - 4).trimmed());
                } else {
                    QString last = m_authOutput.trimmed().section(QLatin1Char('\n'), -1);
                    emit authFailed(last.isEmpty() ? QCoreApplication::translate("RcloneManager", "Anmeldung fehlgeschlagen") : last);
                }
            });
    p->start(Paths::rcloneBin(), { QStringLiteral("authorize"), type, QStringLiteral("--auth-no-open-browser"),
                                   QStringLiteral("--config"), QStringLiteral("/dev/null") });
    emit authorizingChanged();
}

void RcloneManager::cancelAuthorize()
{
    if (!m_authProc)
        return;
    QProcess* p = m_authProc;
    m_authProc = nullptr;
    p->kill();
    emit authorizingChanged();
}
