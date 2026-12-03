#include "app/MainWindow.h"
#include "app/TextShape.h"
#include "core/Import.h"
#include "core/ThreeMf.h"
#include "app/Theme.h"

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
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
    tf::applyTheme(app);

    // Used by packaging: proves a packaged copy starts and can build and export
    // geometry with only the libraries shipped beside it.
    const QStringList arguments = app.arguments();
    if (arguments.size() == 3 && arguments.at(1) == "--smoke-test") {
        try {
            tf::MainWindow probe;
            probe.show();
            QApplication::processEvents();
            probe.document().add(tf::makeShape("roundedbox"));
            probe.document().add(tf::libraryShape("text"));
            const std::filesystem::path out(arguments.at(2).toStdU16String());
            tf::exportStl(probe.document().nodes(), out / "smoke.stl", false);
            tf::exportStep(probe.document().nodes(), out / "smoke.step");
            probe.document().add(tf::importFile(out / "smoke.stl").node);
            probe.document().add(tf::importFile(out / "smoke.step").node);
            tf::export3mf(probe.document().nodes(), out / "smoke.3mf");
            probe.document().add(tf::importFile(out / "smoke.3mf").node);
            probe.document().markSaved();
            return 0;
        } catch (const std::exception& e) {
            spdlog::error("smoke test failed: {}", e.what());
            return 1;
        }
    }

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
