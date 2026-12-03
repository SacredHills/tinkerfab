#pragma once
// The app's end of the AI connection: listens for the helper program and carries
// out its tool requests in the open window, as ordinary undoable edits.
#include "mcp/McpProtocol.h"

#include <QObject>
#include <QString>

class QLocalServer;
class QLocalSocket;

namespace tf {

class MainWindow;

class AiLink : public QObject {
    Q_OBJECT
public:
    explicit AiLink(MainWindow& window);

    // Start or stop listening. False, with a reason, if it cannot start.
    bool setListening(bool on, QString* problem = nullptr);
    bool listening() const;

    // Carry out one tool; always answers with {"content", "isError"}.
    mcp::Json run(const std::string& tool, const mcp::Json& arguments);

    // Where exports and saved copies go. Empty: Documents/TinkerFab AI.
    QString outputFolder;

private:
    void accept();
    void read(QLocalSocket* socket);

    MainWindow& window_;
    QLocalServer* server_ = nullptr;
    bool busy_ = false;
};

} // namespace tf
