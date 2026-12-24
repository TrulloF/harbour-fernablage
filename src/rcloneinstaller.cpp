#include "rcloneinstaller.h"
#include <QCoreApplication>
#include "paths.h"

#include <QCryptographicHash>
#include <QDir>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QRegularExpression>
#include <QtGui/private/qzipreader_p.h>

static const char* kBase = "https://downloads.rclone.org/";

RcloneInstaller::RcloneInstaller(QObject* parent)
    : QObject(parent)
{
}

QString RcloneInstaller::zipName() const
{
    return QStringLiteral("rclone-%1-linux-arm64.zip").arg(m_version);
}

void RcloneInstaller::setStatus(const QString& s)
{
    if (s == m_status)
        return;
    m_status = s;
    emit statusChanged();
}

void RcloneInstaller::setProgress(double p)
{
    m_progress = p;
    emit progressChanged();
}

void RcloneInstaller::setRunning(bool r)
{
    if (r == m_running)
        return;
    m_running = r;
    emit runningChanged();
}

void RcloneInstaller::fail(const QString& message)
{
    if (m_zip.isOpen())
        m_zip.close();
    m_zip.remove();
    setStatus(message);
    setRunning(false);
    emit finished(false, message, QString());
}

void RcloneInstaller::cancel()
{
    if (m_reply)
        m_reply->abort();
}

void RcloneInstaller::checkLatest()
{
    if (m_running)
        return;
    fetchVersion(false);
}

void RcloneInstaller::install()
{
    if (m_running)
        return;
    setRunning(true);
    setProgress(0);
    fetchVersion(true);
}

void RcloneInstaller::fetchVersion(bool thenInstall)
{
    setStatus(QCoreApplication::translate("RcloneInstaller", "Suche aktuelle Version …"));
    m_nam.setNetworkAccessible(QNetworkAccessManager::Accessible);
    QNetworkRequest req(QUrl(QString::fromLatin1(kBase) + QStringLiteral("version.txt")));
    req.setAttribute(QNetworkRequest::FollowRedirectsAttribute, true);
    m_reply = m_nam.get(req);
    QNetworkReply* reply = m_reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, thenInstall]() {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            if (thenInstall)
                fail(QCoreApplication::translate("RcloneInstaller", "Versionsabfrage fehlgeschlagen: %1").arg(reply->errorString()));
            else
                setStatus(QString());
            return;
        }
        // "rclone v1.76.1"
        const QRegularExpressionMatch m = QRegularExpression(QStringLiteral("(v\\d+\\.\\d+\\.\\d+)"))
                                              .match(QString::fromUtf8(reply->readAll()));
        if (!m.hasMatch()) {
            if (thenInstall)
                fail(QCoreApplication::translate("RcloneInstaller", "Unbekanntes Versionsformat"));
            return;
        }
        m_latest = m.captured(1);
        emit latestVersionChanged();
        if (!thenInstall) {
            setStatus(QString());
            return;
        }
        m_version = m_latest;
        fetchSums();
    });
}

void RcloneInstaller::fetchSums()
{
    setStatus(QCoreApplication::translate("RcloneInstaller", "Lade Prüfsummen für %1 …").arg(m_version));
    QNetworkRequest req(QUrl(QString::fromLatin1(kBase) + m_version + QStringLiteral("/SHA256SUMS")));
    req.setAttribute(QNetworkRequest::FollowRedirectsAttribute, true);
    m_reply = m_nam.get(req);
    QNetworkReply* reply = m_reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            fail(QCoreApplication::translate("RcloneInstaller", "Prüfsummen nicht erreichbar: %1").arg(reply->errorString()));
            return;
        }
        m_expectedSha.clear();
        const QList<QByteArray> lines = reply->readAll().split('\n');
        for (const QByteArray& line : lines) {
            const QList<QByteArray> parts = line.simplified().split(' ');
            if (parts.size() == 2 && parts.at(1) == zipName().toLatin1() && parts.at(0).size() == 64) {
                m_expectedSha = parts.at(0).toLower();
                break;
            }
        }
        if (m_expectedSha.isEmpty()) {
            fail(QCoreApplication::translate("RcloneInstaller", "Keine Prüfsumme für %1 gefunden").arg(zipName()));
            return;
        }
        fetchZip();
    });
}

void RcloneInstaller::fetchZip()
{
    QDir().mkpath(Paths::dataDir());
    m_zip.setFileName(Paths::dataDir() + QStringLiteral("/download.zip"));
    if (!m_zip.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        fail(QCoreApplication::translate("RcloneInstaller", "Kann %1 nicht schreiben").arg(m_zip.fileName()));
        return;
    }
    setStatus(QCoreApplication::translate("RcloneInstaller", "Lade rclone %1 …").arg(m_version));
    QNetworkRequest req(QUrl(QString::fromLatin1(kBase) + m_version + QLatin1Char('/') + zipName()));
    req.setAttribute(QNetworkRequest::FollowRedirectsAttribute, true);
    m_reply = m_nam.get(req);
    QNetworkReply* reply = m_reply;
    connect(reply, &QNetworkReply::readyRead, this, [this, reply]() {
        m_zip.write(reply->readAll());
    });
    connect(reply, &QNetworkReply::downloadProgress, this, [this](qint64 got, qint64 total) {
        if (total > 0)
            setProgress(0.95 * double(got) / double(total));
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            fail(reply->error() == QNetworkReply::OperationCanceledError
                     ? QCoreApplication::translate("RcloneInstaller", "Abgebrochen")
                     : QCoreApplication::translate("RcloneInstaller", "Download fehlgeschlagen: %1").arg(reply->errorString()));
            return;
        }
        m_zip.write(reply->readAll());
        m_zip.close();
        unpack();
    });
}

void RcloneInstaller::unpack()
{
    setStatus(QCoreApplication::translate("RcloneInstaller", "Prüfe Download …"));
    {
        QFile f(m_zip.fileName());
        if (!f.open(QIODevice::ReadOnly)) {
            fail(QCoreApplication::translate("RcloneInstaller", "Download nicht lesbar"));
            return;
        }
        QCryptographicHash hash(QCryptographicHash::Sha256);
        hash.addData(&f);
        if (hash.result().toHex() != m_expectedSha) {
            fail(QCoreApplication::translate("RcloneInstaller", "Prüfsumme stimmt nicht – Download verworfen"));
            return;
        }
    }

    setStatus(QCoreApplication::translate("RcloneInstaller", "Entpacke …"));
    const QString entry = QStringLiteral("rclone-%1-linux-arm64/rclone").arg(m_version);
    QByteArray bin;
    {
        QZipReader zip(m_zip.fileName());
        if (!zip.isReadable()) {
            fail(QCoreApplication::translate("RcloneInstaller", "ZIP-Datei nicht lesbar"));
            return;
        }
        bin = zip.fileData(entry);
    }
    m_zip.remove();
    if (bin.size() < 1000000) {
        fail(QCoreApplication::translate("RcloneInstaller", "rclone fehlt im Archiv"));
        return;
    }

    const QString tmp = Paths::rcloneBin() + QStringLiteral(".new");
    QFile out(tmp);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate) || out.write(bin) != bin.size()) {
        out.remove();
        fail(QCoreApplication::translate("RcloneInstaller", "Kann rclone nicht speichern (Speicher voll?)"));
        return;
    }
    out.close();
    bin.clear();
    out.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner
                       | QFileDevice::ReadGroup | QFileDevice::ExeGroup
                       | QFileDevice::ReadOther | QFileDevice::ExeOther);

    // must run on this phone before it replaces the old binary
    QProcess p;
    p.start(tmp, QStringList() << QStringLiteral("version"));
    if (!p.waitForFinished(20000) || p.exitCode() != 0
        || !QString::fromUtf8(p.readAllStandardOutput()).startsWith(QStringLiteral("rclone ") + m_version)) {
        p.kill();
        QFile::remove(tmp);
        fail(QCoreApplication::translate("RcloneInstaller", "Das heruntergeladene rclone startet nicht"));
        return;
    }

    // a running rcd keeps the old file open: removing it is fine on Linux
    QFile::remove(Paths::rcloneBin());
    if (!QFile::rename(tmp, Paths::rcloneBin())) {
        fail(QCoreApplication::translate("RcloneInstaller", "Kann rclone nicht installieren"));
        return;
    }
    QFile vf(Paths::versionFile());
    if (vf.open(QIODevice::WriteOnly | QIODevice::Truncate))
        vf.write(m_version.toUtf8());

    setProgress(1);
    setStatus(QCoreApplication::translate("RcloneInstaller", "rclone %1 installiert").arg(m_version));
    setRunning(false);
    emit finished(true, m_status, m_version);
}
