#ifndef RCLONEINSTALLER_H
#define RCLONEINSTALLER_H

#include <QFile>
#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>

class QNetworkReply;

// Downloads the official static rclone build (linux-arm64) from
// downloads.rclone.org, checks it against the published SHA256SUMS and
// installs it as Paths::rcloneBin().
class RcloneInstaller : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool running READ running NOTIFY runningChanged)
    Q_PROPERTY(double progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(QString latestVersion READ latestVersion NOTIFY latestVersionChanged)

public:
    explicit RcloneInstaller(QObject* parent = nullptr);

    bool running() const { return m_running; }
    double progress() const { return m_progress; }
    QString status() const { return m_status; }
    QString latestVersion() const { return m_latest; }

    Q_INVOKABLE void install();
    Q_INVOKABLE void checkLatest();
    Q_INVOKABLE void cancel();

signals:
    void runningChanged();
    void progressChanged();
    void statusChanged();
    void latestVersionChanged();
    // version is e.g. "v1.76.1"
    void finished(bool ok, const QString& message, const QString& version);

private:
    void fetchVersion(bool thenInstall);
    void fetchSums();
    void fetchZip();
    void unpack();
    void fail(const QString& message);
    void setStatus(const QString& s);
    void setProgress(double p);
    void setRunning(bool r);
    QString zipName() const;

    QNetworkAccessManager m_nam;
    QPointer<QNetworkReply> m_reply;
    QFile m_zip;
    bool m_running = false;
    double m_progress = 0;
    QString m_status;
    QString m_latest;
    QString m_version;
    QByteArray m_expectedSha;
};

#endif
