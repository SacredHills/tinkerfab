#include "app/MainWindow.h"

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QPalette>
#include <QStandardPaths>
#include <QStyleFactory>
#include <QSurfaceFormat>
#include <QTimer>
#include <spdlog/spdlog.h>

int main(int argc, char** argv)
{
    QSurfaceFormat format;
    format.setVersion(3, 3);
    format.setProfile(QSurfaceFormat::CoreProfile);
    format.setDepthBufferSize(24);
    format.setStencilBufferSize(8);
    format.setSamples(4);
    QSurfaceFormat::setDefaultFormat(format);

    QApplication app(argc, argv);
    QApplication::setOrganizationName("TinkerFab");
    QApplication::setApplicationName("TinkerFab");
    QApplication::setStyle(QStyleFactory::create("Fusion"));
    QPalette palette;
    palette.setColor(QPalette::Window, QColor(247, 248, 250));
    palette.setColor(QPalette::Base, Qt::white);
    palette.setColor(QPalette::Button, QColor(250, 251, 252));
    palette.setColor(QPalette::WindowText, QColor(30, 36, 48));
    palette.setColor(QPalette::Text, QColor(30, 36, 48));
    palette.setColor(QPalette::ButtonText, QColor(30, 36, 48));
    palette.setColor(QPalette::Highlight, QColor(32, 132, 255));
    palette.setColor(QPalette::HighlightedText, Qt::white);
    palette.setColor(QPalette::ToolTipBase, Qt::white);
    palette.setColor(QPalette::ToolTipText, QColor(30, 36, 48));
    QApplication::setPalette(palette);
    app.setStyleSheet("QPushButton:checked { background: #2084ff; color: white; }"
                      "QPushButton:checked, QPushButton:!checked { padding: 4px 10px; }");

    tf::MainWindow window(
        QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
            .filePath("recovery"));
    window.show();

    const QStringList args = app.arguments();
    QTimer::singleShot(0, &window, [&window, args] {
        if (args.size() > 1 && QFileInfo::exists(args.at(1)))
            window.openFile(args.at(1));
        else
            window.offerRecovery();
    });
    spdlog::info("TinkerFab started");
    return app.exec();
}
