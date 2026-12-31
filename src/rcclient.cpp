#include "rcclient.h"
#include <QCoreApplication>

#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>

RcClient::RcClient(QObject* parent)
    : QObject(parent)
{
    m_nam.setProxy(QNetworkProxy::NoProxy);
}

void RcClient::setEndpoint(int port, const QString& user, const QString& pass)
{
    m_port = port;
    m_auth = "Basic " + (user + QLatin1Char(':') + pass).toUtf8().toBase64();
}

void RcClient::call(const QString& method, const QVariantMap& params, Callback cb, int timeoutMs)
{
    if (m_port <= 0) {
        cb(QVariantMap(), QCoreApplication::translate("RcClient", "Dienst nicht eingerichtet"));
        return;
    }
    QNetworkRequest req(QUrl(QStringLiteral("http://127.0.0.1:%1/%2").arg(m_port).arg(method)));
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    req.setRawHeader("Authorization", m_auth);

    // Qt 5.6 refuses even localhost requests while the bearer manager thinks
    // the phone is offline
    m_nam.setNetworkAccessible(QNetworkAccessManager::Accessible);
    QNetworkReply* reply = m_nam.post(req, QJsonDocument::fromVariant(params).toJson(QJsonDocument::Compact));

    QTimer* timer = new QTimer(reply);
    timer->setSingleShot(true);
    connect(timer, &QTimer::timeout, reply, &QNetworkReply::abort);
    timer->start(timeoutMs);

    connect(reply, &QNetworkReply::finished, this, [reply, cb, method]() {
        reply->deleteLater();
        const QByteArray body = reply->readAll();
        const QJsonDocument doc = QJsonDocument::fromJson(body);
        QVariantMap map = doc.object().toVariantMap();
        if (reply->error() != QNetworkReply::NoError) {
            QString err = map.value(QStringLiteral("error")).toString();
            if (reply->error() == QNetworkReply::OperationCanceledError)
                map.insert(QStringLiteral("timedOut"), true); // the text is translated
            if (err.isEmpty())
                err = reply->error() == QNetworkReply::OperationCanceledError
                    ? QCoreApplication::translate("RcClient", "Zeitüberschreitung bei %1").arg(method)
                    : reply->errorString();
            cb(map, err);
            return;
        }
        cb(map, QString());
    });
}
