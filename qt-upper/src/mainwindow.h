/*
 * mainwindow.h —— 上位机主窗口（多设备版）
 *
 * 界面结构（从上到下）：
 *   ┌──────────────────────────────────────────────────────────┐
 *   │ 服务器 [____] 设备[下拉] ●网关在线   [查询历史] [导出CSV] │
 *   ├──────────────────────────────────────────────────────────┤
 *   │ 温度 25.3℃   湿度 60.1%   喇叭 停   舵机 0°               │
 *   ├──────────────────────────────────────────────────────────┤
 *   │ 选中设备实时数据（表格：温度/湿度/最后更新/状态）          │
 *   ├──────────────────────────────────────────────────────────┤
 *   │ 报警规则 [√] 温度超过 [35.0]℃ 自动响喇叭      状态横幅    │
 *   ├──────────────────────────────────────────────────────────┤
 *   │ 喇叭：[响][停]   舵机：[====滑块====] 60° [下发]           │
 *   ├──────────────────────────────────────────────────────────┤
 *   │              选中设备的温度/湿度曲线                       │
 *   └──────────────────────────────────────────────────────────┘
 *
 * 数据流：
 *   每秒 GET /api/status → 拿到 devices[] 数组
 *     ├─ 更新下拉框（新设备自动出现）
 *     ├─ 更新“选中设备”的标签、表格、曲线
 *     └─ 给每个设备各留一份历史（切换时不用重新拉）
 *   「查询历史」→ GET /api/history?device=xxx，替换当前设备的曲线数据
 */
#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QMainWindow>
#include <QVector>
#include <QHash>
#include <QSet>
#include <QString>
#include <QJsonObject>
#include <QJsonArray>

class ApiClient;
class CurveWidget;
class QLabel;
class QLineEdit;
class QComboBox;
class QPushButton;
class QSlider;
class QDoubleSpinBox;
class QCheckBox;
class QTimer;
class QTableWidget;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(const QString &initialDevice = QString(),
                        QWidget *parent = nullptr);

private slots:
    /* ---- 网络回调 ---- */
    void onStatusReceived(const QJsonObject &status);
    void onHistoryReceived(const QJsonArray &items);
    void onControlSent(bool ok, const QString &message);
    void onRequestFailed(const QString &message);

    /* ---- 界面动作 ---- */
    void pollOnce();
    void onDeviceChanged(int index);
    void onBuzzerOn();
    void onBuzzerOff();
    void onServoSliderChanged(int value);
    void onSendServo();
    void onQueryHistory();
    void onExportCsv();

private:
    void buildUi();
    void updateDeviceCombo(const QJsonArray &devices);
    void updateSelectedDevice(const QJsonArray &devices);
    void appendSample(const QString &device, qint64 ts, double temp, double humi);
    void refreshCurve();
    void applyRule(const QJsonArray &devices);
    void setStatusText(const QString &text, bool error = false);

    QString currentDevice() const;

    /* ---- 网络 ---- */
    ApiClient *m_api = nullptr;
    QTimer *m_pollTimer = nullptr;

    /* ---- 顶栏 ---- */
    QLineEdit *m_urlEdit = nullptr;
    QComboBox *m_deviceCombo = nullptr;
    QLabel *m_connLabel = nullptr;
    QPushButton *m_historyBtn = nullptr;
    QPushButton *m_exportBtn = nullptr;

    /* ---- 数值显示 ---- */
    QLabel *m_tempValue = nullptr;
    QLabel *m_humiValue = nullptr;
    QLabel *m_buzzerValue = nullptr;
    QLabel *m_servoValue = nullptr;

    /* ---- 选中设备实时数据表 ---- */
    QTableWidget *m_deviceTable = nullptr;

    /* ---- 报警规则 ---- */
    QCheckBox *m_ruleEnabled = nullptr;
    QDoubleSpinBox *m_threshold = nullptr;
    QLabel *m_alarmBanner = nullptr;

    /* ---- 控制（网关本体执行器） ---- */
    QPushButton *m_buzzerOnBtn = nullptr;
    QPushButton *m_buzzerOffBtn = nullptr;
    QSlider *m_servoSlider = nullptr;
    QLabel *m_servoSliderLabel = nullptr;
    QPushButton *m_servoBtn = nullptr;

    /* ---- 曲线 ---- */
    CurveWidget *m_curve = nullptr;

    /* ---- 每个设备一份本地历史（画曲线/导 CSV 用） ---- */
    QHash<QString, QVector<qint64>> m_tsMap;
    QHash<QString, QVector<double>> m_tempMap;
    QHash<QString, QVector<double>> m_humiMap;
    int m_maxSamples = 120;

    /* ---- 规则状态：哪些设备正在触发（每设备独立） ---- */
    QSet<QString> m_ruleActive;

    /* 启动参数指定的默认设备（--device），只生效一次 */
    QString m_pendingDevice;
};

#endif // MAINWINDOW_H
