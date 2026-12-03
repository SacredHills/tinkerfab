#pragma once
// The Model Context Protocol (MCP), the part AI apps use to drive TinkerFab:
// JSON-RPC messages in, answers out. Tools are carried out by `call`.
#include <nlohmann/json.hpp>

#include <functional>
#include <optional>
#include <string>

namespace tf::mcp {

using Json = nlohmann::json;

// The newest revision (stateless) and the newest of the handshake revisions.
constexpr const char* kModernVersion = "2026-07-28";
constexpr const char* kLegacyVersion = "2025-11-25";

// What a tool gives back: {"content": [...], "isError": bool}.
Json textResult(const std::string& text, bool isError = false);

class Server {
public:
    using Call = std::function<Json(const std::string& tool, const Json& arguments)>;
    explicit Server(Call call) : call_(std::move(call)) {}

    // Answer one line of input. Nothing for notifications.
    std::optional<std::string> handle(const std::string& line);

private:
    std::optional<Json> answer(const Json& message);
    Call call_;
};

// The tools on offer: [{name, description, inputSchema, annotations}].
const Json& tools();

} // namespace tf::mcp
