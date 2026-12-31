#ifndef RCCLIENT_H
#define RCCLIENT_H

#include <QNetworkAccessManager>
#include <QObject>
#include <QVariantMap>
#include <functional>

// Talks to "rclone rcd" over its HTTP remote control API on 127.0.0.1.
class RcClient : public QObject
{
    Q_OBJECT
public:
    typedef std::function<void(const QVariantMap& result, const QString& error)> Callback;

    explicit RcClient(QObject* parent = nullptr);

    void setEndpoint(int port, const QString& user, const QString& pass);
    bool hasEndpoint() const { return m_port > 0; }

    // error is empty on success; result has "timedOut" if timeoutMs was over
    void call(const QString& method, const QVariantMap& params, Callback cb, int timeoutMs = 120000);

private:
    QNetworkAccessManager m_nam;
    int m_port = 0;
    QByteArray m_auth;
};

#endif
