#include <QApplication>
#include <QDebug>

#include "ui/MainWindow.h"

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("linux-notepad"));
    QApplication::setApplicationDisplayName(QStringLiteral("Linux Notepad"));
    QApplication::setOrganizationName(QStringLiteral("linux-notepad"));
    QApplication::setApplicationVersion(QStringLiteral(APP_VERSION));

    MainWindow w;
    w.show();

    // 用法: linux-notepad [--logview] 文件...
    //   --logview  直接以大文件只读视图打开（mmap+行索引），跳过大文件询问
    const QStringList raw = app.arguments().mid(1);
    bool forceLogView = false;
    QStringList files;
    for (const QString &a : raw) {
        if (a == QStringLiteral("--logview"))
            forceLogView = true;
        else if (a == QStringLiteral("--help") || a == QStringLiteral("-h")) {
            qInfo().noquote() << "用法: linux-notepad [--logview] [文件...]\n"
                              << "  --logview  以大文件只读视图直接打开文件";
            return 0;
        } else
            files << a;
    }
    for (const QString &path : files) {
        if (forceLogView)
            w.openLogViewFromCli(path);
        else
            w.openFilePath(path);
    }

    return app.exec();
}
