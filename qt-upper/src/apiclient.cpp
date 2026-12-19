/*
 * apiclient.cpp —— HTTP 接口封装的实现
 *
 * 每个请求都要注意三件事：
 *   1. 超时：服务器没响应时不能一直挂着（这里统一 3 秒）
 *   2. 错误：网络错误 / HTTP 状态码非 2xx / JSON 解析失败，都要给出可读提示
 *   3. 内存：QNetworkReply 用完必须 deleteLater()，否则每秒轮询会泄漏
 */
#include "apiclient.h"

#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QUrl>
#include <QUrlQuery>
#include <QDebug>

ApiClient::ApiClient(QObject *parent)
    : QObject(parent)
    , m_manager(new QNetworkAccessManager(this))
{
}

QString ApiClient::normalizeBase(const QString &url) const
{
    QString s = url.trimmed();
    // 用户可能只填 127.0.0.1:8000，补上协议
    if (!s.startsWith("http://") && !s.startsWith("https://")) {
        s.prepend("http://");
    }
    // 去掉结尾的斜杠，拼接路径时不会出现 //api
    while (s.endsWith('/')) {
        s.chop(1);
    }
    return s;
}

void ApiClient::setBaseUrl(const QString &url)
{
    m_baseUrl = normalizeBase(url);
}

QNetworkReply *ApiClient::get(const QString &path)
{
    QNetworkRequest request(QUrl(m_baseUrl + path));
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    request.setTransferTimeout(3000);   // 3 秒没响应就放弃
    return m_manager->get(request);
}

void ApiClient::fetchStatus()
{
    QNetworkReply *reply = get(QStringLiteral("/api/status"));

    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();

        if (reply->error() != QNetworkReply::NoError) {
            emit requestFailed(QStringLiteral("状态请求失败：%1").arg(reply->errorString()));
            return;
        }

        const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
        if (!doc.isObject()) {
            emit requestFailed(QStringLiteral("状态响应不是 JSON 对象"));
            return;
        }
        emit statusReceived(doc.object());
    });
}

void ApiClient::fetchHistory(const QString &device, int limit)
{
    // limit 限制在 1~500，和服务器端保持一致
    limit = qBound(1, limit, 500);

    // 设备名可能含特殊字符，用 QUrlQuery 正确编码
    QUrlQuery query;
    if (!device.isEmpty()) {
        query.addQueryItem(QStringLiteral("device"), device);
    }
    query.addQueryItem(QStringLiteral("limit"), QString::number(limit));

    QNetworkReply *reply = get(QStringLiteral("/api/history?") + query.toString(QUrl::FullyEncoded));

    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();

        if (reply->error() != QNetworkReply::NoError) {
            emit requestFailed(QStringLiteral("历史请求失败：%1").arg(reply->errorString()));
            return;
        }

        const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
        if (!doc.isObject()) {
            emit requestFailed(QStringLiteral("历史响应不是 JSON 对象"));
            return;
        }
        emit historyReceived(doc.object().value(QStringLiteral("items")).toArray());
    });
}

void ApiClient::sendControl(const QString &device, int value)
{
    QJsonObject body;
    body.insert(QStringLiteral("device"), device);
    body.insert(QStringLiteral("value"), value);

    QNetworkRequest request(QUrl(m_baseUrl + QStringLiteral("/api/control")));
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setTransferTimeout(3000);

    QNetworkReply *reply = m_manager->post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));

    connect(reply, &QNetworkReply::finished, this, [this, reply, device, value]() {
        reply->deleteLater();

        const QByteArray payload = reply->readAll();
        const QJsonDocument doc = QJsonDocument::fromJson(payload);
        const QJsonObject obj = doc.object();

        // 服务器用 HTTP 400/503 表示参数错误或 MQTT 未连接，此时 ok=false
        if (reply->error() != QNetworkReply::NoError) {
            const QString err = obj.value(QStringLiteral("error")).toString(reply->errorString());
            emit controlSent(false, QStringLiteral("下发 %1=%2 失败：%3").arg(device).arg(value).arg(err));
            return;
        }

        emit controlSent(true, QStringLiteral("已下发 %1=%2（等待网关回执）").arg(device).arg(value));
    });
}
