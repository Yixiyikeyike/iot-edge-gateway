/*
 * curvewidget.cpp —— 曲线控件实现
 *
 * 绘制步骤：
 *   1. 留出边距，算出绘图区域
 *   2. 画网格和坐标标签
 *   3. 把数据点线性映射到绘图区域（x 按索引，y 按数值范围）
 *   4. 用 QPainterPath / drawPolyline 连线
 *
 * 数值范围的取法：min/max 各留 10% 余量，避免曲线贴边；
 * 如果所有点相同（比如一直 25℃），给一个最小跨度防止除以 0。
 */
#include "curvewidget.h"

#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>
#include <QtMath>
#include <algorithm>

namespace {
constexpr int kMarginLeft   = 48;   // 左侧留给数值标签
constexpr int kMarginRight  = 14;
constexpr int kMarginTop    = 26;   // 顶部留给图例
constexpr int kMarginBottom = 22;
}

CurveWidget::CurveWidget(QWidget *parent)
    : QWidget(parent)
{
    // 最小高度，避免窗口被压扁时曲线看不见
    setMinimumHeight(180);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void CurveWidget::setSamples(const QVector<double> &temperatures,
                             const QVector<double> &humidities)
{
    m_temp = temperatures;
    m_humi = humidities;
    m_single = false;
    update();       // 请求重绘
}

void CurveWidget::setSingleSeries(const QVector<double> &values, bool isTemperature)
{
    m_single = true;
    if (isTemperature) {
        m_temp = values;
        m_humi.clear();
    } else {
        m_humi = values;
        m_temp.clear();
    }
    update();
}

void CurveWidget::clear()
{
    m_temp.clear();
    m_humi.clear();
    m_single = false;
    update();
}

void CurveWidget::drawSeries(QPainter &painter, const QRectF &area,
                             const QVector<double> &values,
                             double minValue, double maxValue,
                             const QColor &color)
{
    if (values.size() < 2) {
        return;
    }

    // 数值范围太小（比如全是一样的值）时，人为撑开一点，避免除以 0
    double span = maxValue - minValue;
    if (span < 0.5) {
        span = 0.5;
        minValue -= 0.25;
        maxValue += 0.25;
    }

    QPainterPath path;
    for (int i = 0; i < values.size(); ++i) {
        // x：按索引均分到绘图区宽度
        const double x = area.left() + area.width() * i / double(values.size() - 1);
        // y：数值越大越靠上（所以是 1 - 比例）
        const double ratio = (values[i] - minValue) / span;
        const double y = area.bottom() - area.height() * ratio;

        if (i == 0) {
            path.moveTo(x, y);
        } else {
            path.lineTo(x, y);
        }
    }

    QPen pen(color, 2.0);
    pen.setJoinStyle(Qt::RoundJoin);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    painter.drawPath(path);

    // 在最后一个点画个小圆点，突出"最新值"
    const double lastX = area.left() + area.width();
    const double lastRatio = (values.last() - minValue) / span;
    const double lastY = area.bottom() - area.height() * lastRatio;
    painter.setBrush(color);
    painter.setPen(Qt::NoPen);
    painter.drawEllipse(QPointF(lastX, lastY), 3.5, 3.5);
}

void CurveWidget::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    // 背景
    painter.fillRect(rect(), QColor(0xFA, 0xFA, 0xFA));

    const QRectF area(kMarginLeft,
                      kMarginTop,
                      width() - kMarginLeft - kMarginRight,
                      height() - kMarginTop - kMarginBottom);

    if (area.width() <= 10 || area.height() <= 10) {
        return;
    }

    // ---------- 网格 ----------
    painter.setPen(QPen(QColor(0xE0, 0xE0, 0xE0), 1));
    const int gridRows = 4;
    for (int i = 0; i <= gridRows; ++i) {
        const double y = area.top() + area.height() * i / gridRows;
        painter.drawLine(QPointF(area.left(), y), QPointF(area.right(), y));
    }
    const int gridCols = 6;
    for (int i = 0; i <= gridCols; ++i) {
        const double x = area.left() + area.width() * i / gridCols;
        painter.drawLine(QPointF(x, area.top()), QPointF(x, area.bottom()));
    }

    // 坐标轴外框
    painter.setPen(QPen(QColor(0xBB, 0xBB, 0xBB), 1));
    painter.drawRect(area);

    // ---------- 空数据处理 ----------
    if (m_temp.size() < 2 && m_humi.size() < 2) {
        painter.setPen(QColor(0x99, 0x99, 0x99));
        painter.drawText(area, Qt::AlignCenter,
                         QStringLiteral("暂无历史数据\n点击「查询历史」从服务器拉取，或等待实时数据累积"));
        return;
    }

    // ---------- 计算各自的取值范围 ----------
    auto rangeOf = [](const QVector<double> &v, double &lo, double &hi) {
        lo = *std::min_element(v.begin(), v.end());
        hi = *std::max_element(v.begin(), v.end());
        const double pad = qMax((hi - lo) * 0.1, 0.3);
        lo -= pad;
        hi += pad;
    };

    double tLo = 0, tHi = 1, hLo = 0, hHi = 1;
    if (m_temp.size() >= 2) rangeOf(m_temp, tLo, tHi);
    if (m_humi.size() >= 2) rangeOf(m_humi, hLo, hHi);

    // ---------- 画曲线 ----------
    const QColor colorTemp(0xD3, 0x2F, 0x2F);   // 红：温度
    const QColor colorHumi(0x19, 0x76, 0xD2);   // 蓝：湿度

    if (m_temp.size() >= 2) {
        drawSeries(painter, area, m_temp, tLo, tHi, colorTemp);
    }
    if (m_humi.size() >= 2) {
        drawSeries(painter, area, m_humi, hLo, hHi, colorHumi);
    }

    // ---------- 左侧数值标签 ----------
    QFont small = painter.font();
    small.setPointSize(8);
    painter.setFont(small);

    if (m_temp.size() >= 2) {
        painter.setPen(colorTemp);
        painter.drawText(QRectF(2, area.top() - 8, kMarginLeft - 6, 16),
                         Qt::AlignRight | Qt::AlignVCenter,
                         QString::number(tHi, 'f', 1));
        painter.drawText(QRectF(2, area.bottom() - 8, kMarginLeft - 6, 16),
                         Qt::AlignRight | Qt::AlignVCenter,
                         QString::number(tLo, 'f', 1));
    }
    if (m_humi.size() >= 2) {
        painter.setPen(colorHumi);
        painter.drawText(QRectF(2, area.top() + 10, kMarginLeft - 6, 16),
                         Qt::AlignRight | Qt::AlignVCenter,
                         QString::number(hHi, 'f', 1));
        painter.drawText(QRectF(2, area.bottom() - 26, kMarginLeft - 6, 16),
                         Qt::AlignRight | Qt::AlignVCenter,
                         QString::number(hLo, 'f', 1));
    }

    // ---------- 图例 ----------
    QFont legendFont = font();
    legendFont.setPointSize(9);
    painter.setFont(legendFont);

    int legendX = kMarginLeft;
    const int legendY = 6;

    if (m_temp.size() >= 2) {
        painter.setPen(QPen(colorTemp, 2));
        painter.drawLine(legendX, legendY + 8, legendX + 18, legendY + 8);
        painter.setPen(QColor(0x33, 0x33, 0x33));
        painter.drawText(legendX + 22, legendY + 13, QStringLiteral("温度(℃)"));
        legendX += 90;
    }
    if (m_humi.size() >= 2) {
        painter.setPen(QPen(colorHumi, 2));
        painter.drawLine(legendX, legendY + 8, legendX + 18, legendY + 8);
        painter.setPen(QColor(0x33, 0x33, 0x33));
        painter.drawText(legendX + 22, legendY + 13, QStringLiteral("湿度(%)"));
    }

    // 右上角显示样本数
    painter.setPen(QColor(0x88, 0x88, 0x88));
    painter.drawText(QRectF(area.right() - 120, legendY, 120, 16),
                     Qt::AlignRight | Qt::AlignVCenter,
                     QStringLiteral("样本 %1").arg(qMax(m_temp.size(), m_humi.size())));
}
