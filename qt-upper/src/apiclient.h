/*
 * apiclient.h —— 服务器 HTTP 接口的客户端封装
 *
 * 设计说明：
 *   把"发请求 / 解析 JSON / 处理错误"从界面代码里抽出来，
 *   界面只关心信号，不用管 QNetworkReply 的生命周期。
 *
 *   所有请求都是异步的（QNetworkAccessManager 内部用事件循环），
 *   不会阻塞界面线程，所以"每秒轮询"也不会卡。
 *
 * 用到的接口（与服务器 README 一致）：
 *   GET  /api/status          完整状态
 *   GET  /api/history?limit=N 历史遥测
 *   POST /api/control         下发控制指令
 */
#ifndef APICLIENT_H
#define APICLIENT_H

#include <QObject>
#include <QJsonObject>
#include <QJsonArray>
#include <QString>

class QNetworkAccessManager;
class QNetworkReply;

class ApiClient : public QObject
{
    Q_OBJECT

public:
    explicit ApiClient(QObject *parent = nullptr);

    /* 设置服务器地址，形如 http://127.0.0.1:8000（结尾带不带 / 都行） */
    void setBaseUrl(const QString &url);
    QString baseUrl() const { return m_baseUrl; }

    /* 请求一次完整状态 */
    void fetchStatus();

    /* 请求历史数据：device 为空表示不限设备，limit 为条数 */
    void fetchHistory(const QString &device, int limit = 120);

    /* 下发控制指令：device = "buzzer"/"servo"，value = 0/1 或 0~180 */
    void sendControl(const QString &device, int value);

signals:
    /* 状态拉取成功 */
    void statusReceived(const QJsonObject &status);

    /* 历史数据拉取成功 */
    void historyReceived(const QJsonArray &items);

    /* 指令下发成功（注意：只代表服务器已接收，执行结果要看 status 里的 actuators） */
    void controlSent(bool ok, const QString &message);

    /* 任意请求失败（网络、超时、JSON 错误） */
    void requestFailed(const QString &message);

private:
    QNetworkReply *get(const QString &path);
    void handleReply(QNetworkReply *reply, const QString &what);
    QString normalizeBase(const QString &url) const;

    QNetworkAccessManager *m_manager = nullptr;
    QString m_baseUrl = "http://127.0.0.1:8000";
};

#endif // APICLIENT_H
