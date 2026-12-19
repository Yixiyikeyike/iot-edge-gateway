/*
 * main.cpp —— 程序入口
 *
 * 支持一个可选参数：
 *   --device <设备名>   启动时默认选中某个 MCU（演示/远程部署时方便）
 *
 * 其余逻辑都在 MainWindow 里。
 */
#include <QApplication>
#include <QString>
#include <QStringList>
#include "mainwindow.h"

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);

    app.setApplicationName(QStringLiteral("EdgeGatewayUpper"));
    app.setApplicationVersion(QStringLiteral("2.0"));

    // 手工解析 --device，避免为了一个参数引入 QCommandLineParser
    QString initialDevice;
    const QStringList args = app.arguments();
    for (int i = 1; i < args.size(); ++i) {
        if (args[i] == QStringLiteral("--device") && i + 1 < args.size()) {
            initialDevice = args[i + 1];
        }
    }

    MainWindow window(initialDevice);
    window.show();

    return app.exec();
}
