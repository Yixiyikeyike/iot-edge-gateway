/*
 * curvewidget.h —— 温度/湿度曲线控件
 *
 * 为什么自己画而不用 QtCharts？
 *   1. 少依赖一个模块，打包时不用带 Qt6Charts.dll
 *   2. 需求很简单（两条折线 + 坐标轴），QPainter 一百行就够
 *   3. 坐标映射完全可控，方便按两条曲线的量纲分别缩放
 *
 * 注意：两条曲线量纲不同（温度 ~25，湿度 ~60），
 * 所以各自按自己的最小/最大值归一化到同一块绘图区，
 * 并在左侧标出各自的取值范围（用不同颜色区分）。
 */
#ifndef CURVEWIDGET_H
#define CURVEWIDGET_H

#include <QWidget>
#include <QVector>

class CurveWidget : public QWidget
{
    Q_OBJECT

public:
    explicit CurveWidget(QWidget *parent = nullptr);

    /* 一次性设置要画的数据（x 轴按索引均分） */
    void setSamples(const QVector<double> &temperatures,
                    const QVector<double> &humidities);

    /* 只有一条曲线（比如只画温度） */
    void setSingleSeries(const QVector<double> &values, bool isTemperature);

    void clear();

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    void drawSeries(QPainter &painter, const QRectF &area,
                    const QVector<double> &values,
                    double minValue, double maxValue,
                    const QColor &color);

    QVector<double> m_temp;
    QVector<double> m_humi;
    bool m_single = false;
};

#endif // CURVEWIDGET_H
