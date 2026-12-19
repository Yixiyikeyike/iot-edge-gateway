/*
 * mainwindow.cpp —— 主窗口实现（多设备版）
 *
 * 与单设备版的区别：
 *   1. 顶部多了“设备下拉框”：从 /api/status 的 devices[] 自动填充
 *   2. 新增“选中设备实时数据”表格（温度/湿度/最后更新/状态）
 *   3. 每个设备各留一份本地历史，切换设备时曲线立刻切换
 *   4. 报警规则对“每个设备”分别判断（A 设备超温不影响 B 设备的状态）
 */
#include "mainwindow.h"
#include "apiclient.h"
#include "curvewidget.h"

#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QDateTime>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonValue>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSlider>
#include <QStatusBar>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTextStream>
#include <QTime>
#include <QTimer>
#include <QVBoxLayout>
#include <QDebug>

#include <cmath>

namespace {

QString formatNumber(double value, const QString &unit)
{
    if (std::isnan(value)) {
        return QStringLiteral("--");
    }
    return QString::number(value, 'f', 1) + unit;
}

QLabel *makeValueLabel(const QString &color)
{
    auto *label = new QLabel(QStringLiteral("--"));
    label->setAlignment(Qt::AlignCenter);
    label->setStyleSheet(QStringLiteral(
        "font-size: 24px; font-weight: bold; color: %1; padding: 4px;").arg(color));
    return label;
}

/* 在 devices 数组里按 id 找一项，找不到返回空对象 */
QJsonObject findDevice(const QJsonArray &devices, const QString &id)
{
    for (const QJsonValue &v : devices) {
        const QJsonObject obj = v.toObject();
        if (obj.value(QStringLiteral("id")).toString() == id) {
            return obj;
        }
    }
    return QJsonObject();
}

} // namespace

MainWindow::MainWindow(const QString &initialDevice, QWidget *parent)
    : QMainWindow(parent)
    , m_pendingDevice(initialDevice)
{
    m_api = new ApiClient(this);

    buildUi();

    connect(m_api, &ApiClient::statusReceived,  this, &MainWindow::onStatusReceived);
    connect(m_api, &ApiClient::historyReceived, this, &MainWindow::onHistoryReceived);
    connect(m_api, &ApiClient::controlSent,     this, &MainWindow::onControlSent);
    connect(m_api, &ApiClient::requestFailed,   this, &MainWindow::onRequestFailed);

    m_pollTimer = new QTimer(this);
    m_pollTimer->setInterval(1000);
    connect(m_pollTimer, &QTimer::timeout, this, &MainWindow::pollOnce);
    m_pollTimer->start();

    QTimer::singleShot(0, this, &MainWindow::pollOnce);

    setStatusText(QStringLiteral("就绪，正在轮询服务器…"));
}

void MainWindow::buildUi()
{
    auto *central = new QWidget(this);
    auto *mainLayout = new QVBoxLayout(central);
    mainLayout->setContentsMargins(12, 10, 12, 10);
    mainLayout->setSpacing(8);

    // ---------------- 顶部 ----------------
    auto *topLayout = new QHBoxLayout;

    topLayout->addWidget(new QLabel(QStringLiteral("服务器")));
    m_urlEdit = new QLineEdit(QStringLiteral("http://127.0.0.1:8000"));
    m_urlEdit->setMinimumWidth(200);
    topLayout->addWidget(m_urlEdit);

    topLayout->addSpacing(10);
    topLayout->addWidget(new QLabel(QStringLiteral("设备")));
    m_deviceCombo = new QComboBox;
    m_deviceCombo->setMinimumWidth(150);
    m_deviceCombo->setToolTip(QStringLiteral("选择要查看的传感器 MCU"));
    topLayout->addWidget(m_deviceCombo);

    m_connLabel = new QLabel(QStringLiteral("等待数据"));
    m_connLabel->setStyleSheet(QStringLiteral("color:#666;"));
    topLayout->addWidget(m_connLabel);

    topLayout->addStretch();

    m_historyBtn = new QPushButton(QStringLiteral("查询历史"));
    m_exportBtn  = new QPushButton(QStringLiteral("导出 CSV"));
    topLayout->addWidget(m_historyBtn);
    topLayout->addWidget(m_exportBtn);

    mainLayout->addLayout(topLayout);

    // ---------------- 数值区 ----------------
    auto *deviceBox = new QGroupBox(QStringLiteral("当前选中设备 + 网关执行器"));
    auto *deviceGrid = new QGridLayout(deviceBox);

    m_tempValue   = makeValueLabel(QStringLiteral("#1565C0"));
    m_humiValue   = makeValueLabel(QStringLiteral("#1565C0"));
    m_buzzerValue = makeValueLabel(QStringLiteral("#C62828"));
    m_servoValue  = makeValueLabel(QStringLiteral("#6A1B9A"));

    const QStringList titles = {
        QStringLiteral("温度"), QStringLiteral("湿度(%)"),
        QStringLiteral("喇叭"), QStringLiteral("舵机(°)")
    };
    QLabel *values[4] = { m_tempValue, m_humiValue, m_buzzerValue, m_servoValue };

    for (int i = 0; i < 4; ++i) {
        auto *title = new QLabel(titles[i]);
        title->setAlignment(Qt::AlignCenter);
        title->setStyleSheet(QStringLiteral("color:#666;"));
        deviceGrid->addWidget(title, 0, i);
        deviceGrid->addWidget(values[i], 1, i);
    }
    mainLayout->addWidget(deviceBox);

    // ---------------- 选中设备实时数据表 ----------------
    auto *tableBox = new QGroupBox(QStringLiteral("选中设备实时数据"));
    auto *tableLayout = new QVBoxLayout(tableBox);

    m_deviceTable = new QTableWidget(4, 3);
    m_deviceTable->setHorizontalHeaderLabels(
        { QStringLiteral("指标"), QStringLiteral("数值"), QStringLiteral("说明") });
    m_deviceTable->verticalHeader()->setVisible(false);
    m_deviceTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    m_deviceTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_deviceTable->setSelectionMode(QAbstractItemView::NoSelection);
    m_deviceTable->setMaximumHeight(170);

    const QStringList rowNames = {
        QStringLiteral("温度"), QStringLiteral("湿度"),
        QStringLiteral("最后更新"), QStringLiteral("状态")
    };
    for (int r = 0; r < 4; ++r) {
        m_deviceTable->setItem(r, 0, new QTableWidgetItem(rowNames[r]));
        m_deviceTable->setItem(r, 1, new QTableWidgetItem(QStringLiteral("--")));
        m_deviceTable->setItem(r, 2, new QTableWidgetItem(QString()));
    }

    tableLayout->addWidget(m_deviceTable);
    mainLayout->addWidget(tableBox);

    // ---------------- 报警规则 ----------------
    auto *ruleLayout = new QHBoxLayout;

    m_ruleEnabled = new QCheckBox(QStringLiteral("启用高温报警规则"));
    m_ruleEnabled->setChecked(true);

    ruleLayout->addWidget(m_ruleEnabled);
    ruleLayout->addWidget(new QLabel(QStringLiteral("温度超过")));

    m_threshold = new QDoubleSpinBox;
    m_threshold->setRange(0.0, 100.0);
    m_threshold->setSingleStep(0.5);
    m_threshold->setValue(35.0);
    m_threshold->setSuffix(QStringLiteral(" ℃"));
    ruleLayout->addWidget(m_threshold);

    ruleLayout->addWidget(new QLabel(QStringLiteral("时，自动让喇叭报警")));
    ruleLayout->addStretch();

    m_alarmBanner = new QLabel(QStringLiteral("正常"));
    m_alarmBanner->setAlignment(Qt::AlignCenter);
    m_alarmBanner->setMinimumWidth(220);
    m_alarmBanner->setStyleSheet(QStringLiteral(
        "background:#E8F5E9; color:#2E7D32; border-radius:4px; padding:4px 10px;"));
    ruleLayout->addWidget(m_alarmBanner);

    mainLayout->addLayout(ruleLayout);

    // ---------------- 控制 ----------------
    auto *ctrlBox = new QGroupBox(QStringLiteral("控制网关执行器"));
    auto *ctrlLayout = new QHBoxLayout(ctrlBox);

    m_buzzerOnBtn  = new QPushButton(QStringLiteral("喇叭响"));
    m_buzzerOffBtn = new QPushButton(QStringLiteral("喇叭停"));
    m_buzzerOnBtn->setStyleSheet(QStringLiteral("padding:6px 16px;"));
    m_buzzerOffBtn->setStyleSheet(QStringLiteral("padding:6px 16px;"));

    ctrlLayout->addWidget(new QLabel(QStringLiteral("喇叭：")));
    ctrlLayout->addWidget(m_buzzerOnBtn);
    ctrlLayout->addWidget(m_buzzerOffBtn);

    ctrlLayout->addSpacing(20);

    ctrlLayout->addWidget(new QLabel(QStringLiteral("舵机：")));
    m_servoSlider = new QSlider(Qt::Horizontal);
    m_servoSlider->setRange(0, 180);
    m_servoSlider->setValue(0);
    m_servoSlider->setMinimumWidth(200);
    ctrlLayout->addWidget(m_servoSlider);

    m_servoSliderLabel = new QLabel(QStringLiteral("0°"));
    m_servoSliderLabel->setMinimumWidth(46);
    m_servoSliderLabel->setAlignment(Qt::AlignCenter);
    ctrlLayout->addWidget(m_servoSliderLabel);

    m_servoBtn = new QPushButton(QStringLiteral("下发"));
    m_servoBtn->setStyleSheet(QStringLiteral("padding:6px 16px;"));
    ctrlLayout->addWidget(m_servoBtn);

    ctrlLayout->addStretch();
    mainLayout->addWidget(ctrlBox);

    // ---------------- 曲线 ----------------
    auto *curveBox = new QGroupBox(QStringLiteral("选中设备的历史曲线（红色=温度，蓝色=湿度）"));
    auto *curveLayout = new QVBoxLayout(curveBox);
    m_curve = new CurveWidget;
    curveLayout->addWidget(m_curve);
    mainLayout->addWidget(curveBox, 1);

    setCentralWidget(central);
    setWindowTitle(QStringLiteral("边缘网关上位机 v2.0（多设备）"));
    resize(1020, 820);

    // ---------------- 信号 ----------------
    connect(m_buzzerOnBtn,  &QPushButton::clicked, this, &MainWindow::onBuzzerOn);
    connect(m_buzzerOffBtn, &QPushButton::clicked, this, &MainWindow::onBuzzerOff);
    connect(m_servoBtn,     &QPushButton::clicked, this, &MainWindow::onSendServo);
    connect(m_historyBtn,   &QPushButton::clicked, this, &MainWindow::onQueryHistory);
    connect(m_exportBtn,    &QPushButton::clicked, this, &MainWindow::onExportCsv);
    connect(m_servoSlider,  &QSlider::valueChanged, this, &MainWindow::onServoSliderChanged);

    // 切换设备：先切曲线，再立刻拉一次数据刷新表格
    connect(m_deviceCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &MainWindow::onDeviceChanged);

    connect(m_urlEdit, &QLineEdit::editingFinished, this, [this]() {
        m_api->setBaseUrl(m_urlEdit->text());
        setStatusText(QStringLiteral("服务器地址已切换为 %1").arg(m_api->baseUrl()));
        pollOnce();
    });
}

// ---------------------------------------------------------------- 轮询

QString MainWindow::currentDevice() const
{
    return m_deviceCombo->currentText();
}

void MainWindow::pollOnce()
{
    m_api->fetchStatus();
}

void MainWindow::onStatusReceived(const QJsonObject &status)
{
    const QJsonArray  devices = status.value(QStringLiteral("devices")).toArray();
    const QJsonObject gw      = status.value(QStringLiteral("gateway")).toObject();
    const QJsonObject act     = status.value(QStringLiteral("actuators")).toObject();
    const QJsonObject stats   = status.value(QStringLiteral("stats")).toObject();

    updateDeviceCombo(devices);
    updateSelectedDevice(devices);

    // ---- 网关本体执行器 ----
    m_buzzerValue->setText(act.value(QStringLiteral("buzzer")).toInt(0)
                               ? QStringLiteral("响") : QStringLiteral("停"));
    const int servo = act.value(QStringLiteral("servo")).toInt(0);
    m_servoValue->setText(QStringLiteral("%1°").arg(servo));

    if (!m_servoSlider->isSliderDown() && m_servoSlider->value() != servo) {
        QSignalBlocker blocker(m_servoSlider);
        m_servoSlider->setValue(servo);
        m_servoSliderLabel->setText(QStringLiteral("%1°").arg(servo));
    }

    // ---- 网关在线状态 ----
    const bool online = gw.value(QStringLiteral("online")).toBool(false);
    if (online) {
        m_connLabel->setText(QStringLiteral("● 网关在线（%1 个设备）")
                                 .arg(devices.size()));
        m_connLabel->setStyleSheet(QStringLiteral("color:#2E7D32; font-weight:bold;"));
    } else {
        m_connLabel->setText(QStringLiteral("● 网关离线"));
        m_connLabel->setStyleSheet(QStringLiteral("color:#C62828; font-weight:bold;"));
    }

    // ---- 给每个设备追加本地样本 ----
    for (const QJsonValue &v : devices) {
        const QJsonObject d = v.toObject();
        const QJsonValue tempValue = d.value(QStringLiteral("temp"));
        const QJsonValue humiValue = d.value(QStringLiteral("humi"));
        if (!tempValue.isDouble()) {
            continue;
        }
        const QString id = d.value(QStringLiteral("id")).toString();
        const qint64 ts = static_cast<qint64>(d.value(QStringLiteral("ts")).toDouble());
        const double temp = tempValue.toDouble();
        const double humi = humiValue.isDouble() ? humiValue.toDouble() : qQNaN();
        appendSample(id, ts, temp, humi);
    }

    applyRule(devices);
    refreshCurve();

    setStatusText(QStringLiteral("已刷新 %1   设备 %2 个   已记录 %3 条遥测")
                      .arg(QTime::currentTime().toString(QStringLiteral("HH:mm:ss")))
                      .arg(devices.size())
                      .arg(stats.value(QStringLiteral("telemetry")).toInt()));
}

void MainWindow::updateDeviceCombo(const QJsonArray &devices)
{
    QStringList ids;
    for (const QJsonValue &v : devices) {
        const QString id = v.toObject().value(QStringLiteral("id")).toString();
        if (!id.isEmpty()) {
            ids << id;
        }
    }

    QSignalBlocker blocker(m_deviceCombo);

    // 删除已经消失的设备
    for (int i = m_deviceCombo->count() - 1; i >= 0; --i) {
        if (!ids.contains(m_deviceCombo->itemText(i))) {
            m_deviceCombo->removeItem(i);
        }
    }

    // 添加新出现的设备
    for (const QString &id : ids) {
        if (m_deviceCombo->findText(id) < 0) {
            m_deviceCombo->addItem(id);
        }
    }

    // 启动参数 --device 指定的设备只应用一次
    if (!m_pendingDevice.isEmpty()) {
        const int idx = m_deviceCombo->findText(m_pendingDevice);
        if (idx >= 0) {
            m_deviceCombo->setCurrentIndex(idx);
            m_pendingDevice.clear();
        }
    }

    if (m_deviceCombo->count() > 0 && m_deviceCombo->currentIndex() < 0) {
        m_deviceCombo->setCurrentIndex(0);
    }
}

void MainWindow::updateSelectedDevice(const QJsonArray &devices)
{
    const QString id = currentDevice();
    const QJsonObject dev = findDevice(devices, id);

    if (dev.isEmpty()) {
        m_tempValue->setText(QStringLiteral("--"));
        m_humiValue->setText(QStringLiteral("--"));
        for (int r = 0; r < 4; ++r) {
            m_deviceTable->item(r, 1)->setText(QStringLiteral("--"));
            m_deviceTable->item(r, 2)->setText(QString());
        }
        return;
    }

    const QJsonValue tempValue = dev.value(QStringLiteral("temp"));
    const QJsonValue humiValue = dev.value(QStringLiteral("humi"));

    const double temp = tempValue.isDouble() ? tempValue.toDouble() : qQNaN();
    const double humi = humiValue.isDouble() ? humiValue.toDouble() : qQNaN();

    m_tempValue->setText(formatNumber(temp, QStringLiteral(" ℃")));
    m_humiValue->setText(formatNumber(humi, QStringLiteral(" %")));

    const bool online = dev.value(QStringLiteral("online")).toBool(false);
    const bool alarm  = dev.value(QStringLiteral("alarm_active")).toBool(false);
    const int  ago    = dev.value(QStringLiteral("last_seen_ago")).toInt(-1);
    const qint64 ts   = static_cast<qint64>(dev.value(QStringLiteral("ts")).toDouble());

    m_deviceTable->item(0, 1)->setText(formatNumber(temp, QStringLiteral(" ℃")));
    m_deviceTable->item(1, 1)->setText(formatNumber(humi, QStringLiteral(" %")));

    if (ts > 0) {
        const QString when = QDateTime::fromSecsSinceEpoch(ts)
                                 .toString(QStringLiteral("HH:mm:ss"));
        m_deviceTable->item(2, 1)->setText(when);
        m_deviceTable->item(2, 2)->setText(
            ago >= 0 ? QStringLiteral("%1 秒前").arg(ago) : QString());
    } else {
        m_deviceTable->item(2, 1)->setText(QStringLiteral("--"));
    }

    m_deviceTable->item(3, 1)->setText(online ? QStringLiteral("在线")
                                              : QStringLiteral("离线"));
    m_deviceTable->item(3, 2)->setText(alarm ? QStringLiteral("高温告警中") : QString());

    const QColor color = alarm ? QColor(0xE5, 0x39, 0x35)
                       : online ? QColor(0x2E, 0x7D, 0x32)
                                : QColor(0x9E, 0x9E, 0x9E);
    m_deviceTable->item(3, 1)->setForeground(color);
}

// ---------------------------------------------------------------- 报警规则

void MainWindow::applyRule(const QJsonArray &devices)
{
    if (!m_ruleEnabled->isChecked()) {
        return;
    }

    const double threshold = m_threshold->value();
    QStringList newlyTriggered;
    bool anyCleared = false;

    for (const QJsonValue &v : devices) {
        const QJsonObject d = v.toObject();
        const QString id = d.value(QStringLiteral("id")).toString();
        const QJsonValue tempValue = d.value(QStringLiteral("temp"));
        if (id.isEmpty() || !tempValue.isDouble()) {
            continue;
        }
        const double temp = tempValue.toDouble();

        if (temp > threshold && !m_ruleActive.contains(id)) {
            m_ruleActive.insert(id);
            newlyTriggered << id;
        } else if (m_ruleActive.contains(id) && temp < threshold - 1.0) {
            m_ruleActive.remove(id);
            anyCleared = true;
        }
    }

    if (!newlyTriggered.isEmpty()) {
        m_api->sendControl(QStringLiteral("buzzer"), 1);
        m_alarmBanner->setText(QStringLiteral("高温报警：%1（已响喇叭）")
                                   .arg(newlyTriggered.join(QStringLiteral("、"))));
        m_alarmBanner->setStyleSheet(QStringLiteral(
            "background:#FFEBEE; color:#C62828; border-radius:4px; padding:4px 10px; font-weight:bold;"));
        qInfo() << "触发高温规则:" << newlyTriggered << ">" << threshold;
        return;
    }

    if (anyCleared && m_ruleActive.isEmpty()) {
        m_api->sendControl(QStringLiteral("buzzer"), 0);
        m_alarmBanner->setText(QStringLiteral("正常"));
        m_alarmBanner->setStyleSheet(QStringLiteral(
            "background:#E8F5E9; color:#2E7D32; border-radius:4px; padding:4px 10px;"));
        qInfo() << "所有设备温度恢复正常，关闭喇叭";
    } else if (!m_ruleActive.isEmpty()) {
        m_alarmBanner->setText(QStringLiteral("高温报警：%1")
                                   .arg(QStringList(m_ruleActive.begin(), m_ruleActive.end())
                                            .join(QStringLiteral("、"))));
    }
}

// ---------------------------------------------------------------- 控制

void MainWindow::onBuzzerOn()
{
    m_api->sendControl(QStringLiteral("buzzer"), 1);
}

void MainWindow::onBuzzerOff()
{
    /*
     * 手动关喇叭时保留规则状态：否则下一轮轮询发现温度仍高会再次打开，
     * 用户会觉得按钮没用。温度回落到阈值以下才会重新武装。
     */
    m_api->sendControl(QStringLiteral("buzzer"), 0);
}

void MainWindow::onServoSliderChanged(int value)
{
    m_servoSliderLabel->setText(QStringLiteral("%1°").arg(value));
}

void MainWindow::onSendServo()
{
    m_api->sendControl(QStringLiteral("servo"), m_servoSlider->value());
}

// ---------------------------------------------------------------- 设备切换 / 历史 / 导出

void MainWindow::onDeviceChanged(int index)
{
    Q_UNUSED(index)
    refreshCurve();
    pollOnce();          // 立刻刷新表格，不用等下一秒
}

void MainWindow::onQueryHistory()
{
    const QString id = currentDevice();
    if (id.isEmpty()) {
        setStatusText(QStringLiteral("还没有设备，无法查询历史"), true);
        return;
    }
    setStatusText(QStringLiteral("正在查询 %1 的历史…").arg(id));
    m_api->fetchHistory(id, m_maxSamples);
}

void MainWindow::onHistoryReceived(const QJsonArray &items)
{
    const QString id = currentDevice();
    if (id.isEmpty()) {
        return;
    }

    QVector<qint64> ts;
    QVector<double> temp;
    QVector<double> humi;

    for (const QJsonValue &value : items) {
        const QJsonObject obj = value.toObject();
        const QJsonValue tempValue = obj.value(QStringLiteral("temp"));
        if (!tempValue.isDouble()) {
            continue;
        }
        ts.append(static_cast<qint64>(obj.value(QStringLiteral("ts")).toDouble()));
        temp.append(tempValue.toDouble());
        const QJsonValue humiValue = obj.value(QStringLiteral("humi"));
        humi.append(humiValue.isDouble() ? humiValue.toDouble() : qQNaN());
    }

    m_tsMap[id]   = ts;
    m_tempMap[id] = temp;
    m_humiMap[id] = humi;

    refreshCurve();
    setStatusText(QStringLiteral("%1 的历史数据已加载：%2 条").arg(id).arg(temp.size()));
}

void MainWindow::onExportCsv()
{
    const QString id = currentDevice();
    const QVector<double> temp = m_tempMap.value(id);
    const QVector<double> humi = m_humiMap.value(id);
    const QVector<qint64> ts   = m_tsMap.value(id);

    if (temp.isEmpty()) {
        QMessageBox::information(this, QStringLiteral("导出"),
                                 QStringLiteral("当前设备还没有数据，请先等几秒或点击「查询历史」。"));
        return;
    }

    const QString defaultName = QStringLiteral("%1_%2.csv")
        .arg(id, QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss")));

    QFileDialog dialog(this, QStringLiteral("保存数据"), defaultName,
                       QStringLiteral("CSV 文件 (*.csv)"));
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setOption(QFileDialog::DontUseNativeDialog, true);
    dialog.selectFile(defaultName);

    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const QString path = dialog.selectedFiles().value(0);
    if (path.isEmpty()) {
        return;
    }

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        QMessageBox::warning(this, QStringLiteral("导出失败"),
                             QStringLiteral("无法写入文件：%1").arg(file.errorString()));
        return;
    }

    QTextStream out(&file);
    out.setEncoding(QStringConverter::Utf8);
    out << QChar(0xFEFF);          // UTF-8 BOM，Excel 打开中文不乱码
    out << QStringLiteral("设备,时间,温度(℃),湿度(%)\n");

    for (int i = 0; i < temp.size(); ++i) {
        const QDateTime dt = QDateTime::fromSecsSinceEpoch(ts.value(i));
        out << id << ','
            << dt.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")) << ','
            << QString::number(temp.value(i), 'f', 2) << ','
            << (std::isnan(humi.value(i)) ? QString()
                                          : QString::number(humi.value(i), 'f', 2))
            << '\n';
    }

    file.close();
    setStatusText(QStringLiteral("已导出设备 %1 的 %2 条数据到 %3")
                      .arg(id).arg(temp.size()).arg(path));
}

// ---------------------------------------------------------------- 本地缓存

void MainWindow::appendSample(const QString &device, qint64 ts, double temp, double humi)
{
    QVector<qint64> &tsVec   = m_tsMap[device];
    QVector<double>  &tempVec = m_tempMap[device];
    QVector<double>  &humiVec = m_humiMap[device];

    // 同一秒重复数据只更新最后一个点
    if (!tsVec.isEmpty() && tsVec.last() == ts) {
        tempVec.last() = temp;
        humiVec.last() = humi;
        return;
    }

    tsVec.append(ts);
    tempVec.append(temp);
    humiVec.append(humi);

    while (tempVec.size() > m_maxSamples) {
        tsVec.removeFirst();
        tempVec.removeFirst();
        humiVec.removeFirst();
    }
}

void MainWindow::refreshCurve()
{
    const QString id = currentDevice();
    m_curve->setSamples(m_tempMap.value(id), m_humiMap.value(id));
}

// ---------------------------------------------------------------- 辅助

void MainWindow::onControlSent(bool ok, const QString &message)
{
    setStatusText(message, !ok);
}

void MainWindow::onRequestFailed(const QString &message)
{
    setStatusText(message, true);
    m_connLabel->setText(QStringLiteral("● 服务器无响应"));
    m_connLabel->setStyleSheet(QStringLiteral("color:#C62828; font-weight:bold;"));
}

void MainWindow::setStatusText(const QString &text, bool error)
{
    statusBar()->setStyleSheet(error
        ? QStringLiteral("color:#C62828;")
        : QStringLiteral("color:#444;"));
    statusBar()->showMessage(text);
}
