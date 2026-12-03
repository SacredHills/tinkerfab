// tinkerfab-mcp: what an AI app starts. It speaks MCP on stdin and stdout and
// passes each tool request to the TinkerFab window that is open.
#include "mcp/LinkName.h"
#include "mcp/McpProtocol.h"

#include <QCoreApplication>
#include <QLocalSocket>

#include <cstdio>
#include <iostream>
#include <string>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace {

using tf::mcp::Json;

const char* const kNotThere =
    "TinkerFab isn't reachable. Ask the person to open TinkerFab and turn on "
    "AI > Allow AI to connect, then try again.";

Json forward(const std::string& tool, const Json& arguments)
{
    QLocalSocket socket;
    socket.connectToServer(tf::mcp::linkName());
    if (!socket.waitForConnected(3000))
        return tf::mcp::textResult(kNotThere, true);
    const std::string request = Json{{"tool", tool}, {"arguments", arguments}}.dump(
                                    -1, ' ', false, Json::error_handler_t::replace) +
                                "\n";
    socket.write(request.data(), qint64(request.size()));
    socket.waitForBytesWritten(5000);
    QByteArray reply;
    while (!reply.endsWith('\n')) {
        if (!socket.waitForReadyRead(180000))
            return tf::mcp::textResult(
                "TinkerFab did not answer. It may be busy, or was closed; check get_scene "
                "before repeating a change.",
                true);
        reply += socket.readAll();
    }
    const Json result = Json::parse(reply.constData(), nullptr, false);
    if (result.is_discarded() || !result.is_object())
        return tf::mcp::textResult("TinkerFab sent an unreadable answer.", true);
    return result;
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
#ifdef _WIN32
    _setmode(_fileno(stdout), _O_BINARY); // one "\n" per message, no "\r"
#endif
    tf::mcp::Server server(forward);
    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty())
            continue;
        if (const auto reply = server.handle(line))
            std::cout << *reply << '\n' << std::flush;
    }
    return 0;
}
