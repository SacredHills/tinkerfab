#include "app/AiSetup.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QSaveFile>
#include <QStandardPaths>
#include <QVBoxLayout>

namespace tf {

namespace {
QJsonObject entry()
{
    return {{"command", QDir::toNativeSeparators(helperPath())}};
}

// Claude Desktop saves its settings file while it runs, which can drop an entry
// added meanwhile. (Windows only; may also see other programs called claude.)
bool claudeSeemsToBeRunning()
{
#ifdef Q_OS_WIN
    QProcess list;
    list.start("tasklist", {"/NH", "/FI", "IMAGENAME eq claude.exe"});
    return list.waitForFinished(5000) &&
           list.readAllStandardOutput().toLower().contains("claude.exe");
#else
    return false;
#endif
}
} // namespace

QString helperPath()
{
#ifdef Q_OS_WIN
    const char* const name = "tinkerfab-mcp.exe";
#else
    const char* const name = "tinkerfab-mcp";
#endif
    return QDir(QCoreApplication::applicationDirPath()).filePath(name);
}

QString setupText()
{
    const QJsonObject all{{"mcpServers", QJsonObject{{"tinkerfab", entry()}}}};
    return QString::fromUtf8(QJsonDocument(all).toJson());
}

namespace {
// The settings file in each of these folders that exists.
QStringList filesIn(const QStringList& folders)
{
    QStringList files;
    for (const QString& folder : folders)
        if (QFileInfo(folder).isDir())
            files << QDir::cleanPath(folder + "/claude_desktop_config.json");
    files.removeDuplicates();
    return files;
}
} // namespace

QStringList windowsClaudeConfigFiles(const QString& appData, const QString& localAppData)
{
    QStringList folders;
    // Newer versions: %LOCALAPPDATA%\Claude-Data\claude_<id>
    const QDir data(localAppData + "/Claude-Data");
    for (const QString& p : data.entryList({"claude_*"}, QDir::Dirs))
        folders << data.filePath(p);
    // The classic place, and the copy a Microsoft Store style install keeps.
    folders << appData + "/Claude";
    const QDir packages(localAppData + "/Packages");
    for (const QString& p : packages.entryList({"Claude_*"}, QDir::Dirs))
        folders << packages.filePath(p) + "/LocalCache/Roaming/Claude";
    return filesIn(folders);
}

QStringList claudeConfigFiles()
{
#ifdef Q_OS_WIN
    return windowsClaudeConfigFiles(qEnvironmentVariable("APPDATA"),
                                    qEnvironmentVariable("LOCALAPPDATA"));
#else
    // ~/Library/Application Support on a Mac, ~/.config elsewhere.
    QStringList folders{
        QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/Claude"};
#ifdef Q_OS_MACOS
    folders << QDir::homePath() + "/Library/Application Support/Claude";
#endif
    return filesIn(folders);
#endif
}

Status addToConfig(const QString& path)
{
    const std::string shown = QDir::toNativeSeparators(path).toStdString();
    QJsonObject all;
    QByteArray before;
    QFile file(path);
    if (file.exists()) {
        if (!file.open(QIODevice::ReadOnly))
            return Status::fail("Could not read " + shown);
        before = file.readAll();
        file.close();
        if (!before.trimmed().isEmpty()) {
            QJsonParseError error;
            const QJsonDocument doc = QJsonDocument::fromJson(before, &error);
            if (error.error != QJsonParseError::NoError || !doc.isObject())
                return Status::fail(shown + " has a mistake in it, so it was left alone.");
            all = doc.object();
        }
    }
    if (all.contains("mcpServers") && !all.value("mcpServers").isObject())
        return Status::fail(shown + " is not laid out as expected, so it was left alone.");
    QJsonObject servers = all.value("mcpServers").toObject();
    if (servers.value("tinkerfab").toObject() == entry())
        return {};
    servers.insert("tinkerfab", entry());
    all.insert("mcpServers", servers);

    if (!before.isEmpty()) {
        QSaveFile backup(path + ".backup");
        if (!backup.open(QIODevice::WriteOnly) || backup.write(before) != before.size() ||
            !backup.commit())
            return Status::fail("Could not keep a backup, so " + shown + " was left alone.");
    }
    QSaveFile out(path);
    const QByteArray text = QJsonDocument(all).toJson();
    if (!out.open(QIODevice::WriteOnly) || out.write(text) != text.size() || !out.commit())
        return Status::fail("Could not write " + shown);
    return {};
}

void showAiSetup(QWidget* parent)
{
    QDialog dialog(parent);
    dialog.setWindowTitle("Connect an AI app");
    auto* layout = new QVBoxLayout(&dialog);
    auto note = [&](const QString& text) {
        auto* l = new QLabel(text);
        l->setWordWrap(true);
        layout->addWidget(l);
        return l;
    };
    note("<b>Claude Desktop</b><br>"
#ifdef Q_OS_WIN
         "1. Quit Claude Desktop completely (right-click its icon by the clock, then Quit).<br>"
#else
         "1. Quit Claude Desktop completely.<br>"
#endif
         "2. Press the button below, then open Claude Desktop again.<br>"
         "3. Keep TinkerFab open with <b>AI &gt; Allow AI to connect</b> ticked, then ask "
         "for something, such as “build me a snowman in TinkerFab”.");
    auto* add = new QPushButton("Add TinkerFab to Claude Desktop");
    add->setObjectName("addToClaude");
    layout->addWidget(add);
    auto* result = note("");
    result->setTextInteractionFlags(Qt::TextSelectableByMouse);
    note("<b>Other AI apps</b> that support MCP: add this to their MCP settings.");
    auto* text = new QPlainTextEdit(setupText());
    text->setReadOnly(true);
    text->setFixedHeight(120);
    layout->addWidget(text);
    auto* copy = new QPushButton("Copy setup text");
    layout->addWidget(copy);
    note("The AI app sees your model and screenshots of the 3D view, and can change the "
         "model (Undo works). It may send what it sees to its provider.");
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(copy, &QPushButton::clicked, &dialog,
                     [] { QGuiApplication::clipboard()->setText(setupText()); });
    QObject::connect(add, &QPushButton::clicked, &dialog, [result] {
        const QStringList files = claudeConfigFiles();
        if (!QFileInfo::exists(helperPath()))
            return result->setText("The helper program is missing. Reinstall TinkerFab.");
        // A Mac app run from the disk image, or where it was downloaded, is run
        // from a place that will not be there next time.
        if (helperPath().startsWith("/Volumes/") || helperPath().contains("/AppTranslocation/"))
            return result->setText("Drag TinkerFab into your Applications folder, open it "
                                   "from there, then try again.");
        if (files.isEmpty())
            return result->setText("Claude Desktop was not found. Install it and open it once, "
                                   "then try again.");
        QStringList lines;
        for (const QString& file : files) {
            const Status s = addToConfig(file);
            lines << (s ? "Added to " + QDir::toNativeSeparators(file)
                        : QString::fromStdString(s.message));
        }
        if (claudeSeemsToBeRunning())
            lines << "\nClaude seems to be running, and may erase this when it saves its "
                     "settings. Quit it completely, press this button again, then open it.";
        result->setText(lines.join("\n"));
    });
    dialog.resize(520, 0);
    dialog.exec();
}

} // namespace tf
