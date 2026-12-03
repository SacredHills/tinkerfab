#include "app/MainWindow.h"
#include "app/TextShape.h"
#include "core/Shaping.h"
#include "core/Threads.h"
#include "core/Import.h"
#include "core/ThreeMf.h"
#include "app/Theme.h"

#include <QApplication>
#include <QDir>
#include <QIcon>
#include <QSettings>
#include <QFileInfo>
#include <QStandardPaths>
#include <QSurfaceFormat>
#include <QTimer>
#include <spdlog/spdlog.h>

#include <filesystem>

#ifdef Q_OS_LINUX
#include <cstring>
#include <unistd.h>
#endif

int main(int argc, char** argv)
{
#ifdef Q_OS_LINUX
    // An AppImage is one file, so AI apps start the AI helper through it.
    if (argc == 2 && std::strcmp(argv[1], "--mcp") == 0) {
        std::error_code error;
        const auto self = std::filesystem::read_symlink("/proc/self/exe", error);
        const auto helper = (self.parent_path() / "tinkerfab-mcp").string();
        if (!error)
            execl(helper.c_str(), "tinkerfab-mcp", static_cast<char*>(nullptr));
        spdlog::error("the AI helper could not be started");
        return 1;
    }
#endif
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
    QApplication::setWindowIcon(QIcon(":/icons/tinkerfab.png"));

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
            tf::exportObj(probe.document().nodes(), out / "smoke.obj");
            // The newer tools need their own kernel libraries: exercise them.
            tf::hollowed(tf::makeShape("cube"), 2, tf::OpenSide::Top);
            tf::makeThreadNode(tf::ThreadSpec{});
            if (QApplication::windowIcon().pixmap(32, 32).isNull())
                throw std::runtime_error("the application icon is missing");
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
    // Open at the size it was left in.
    window.resize(1280, 800);
    window.restoreGeometry(QSettings().value("window/geometry").toByteArray());
    QObject::connect(&app, &QApplication::aboutToQuit, &window, [&window] {
        QSettings().setValue("window/geometry", window.saveGeometry());
    });
    window.show();
    window.restoreAiLink();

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
