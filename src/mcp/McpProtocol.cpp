#include "mcp/McpProtocol.h"

#include <algorithm>

namespace tf::mcp {

namespace {

const char* const kVersionKey = "io.modelcontextprotocol/protocolVersion";
const char* const kServerKey = "io.modelcontextprotocol/serverInfo";

const char* const kInstructions =
    "These tools build 3D models in the TinkerFab window the person is looking at. "
    "All lengths are millimetres, whatever units the person has chosen to see "
    "(get_scene says which, so you can convert what they ask for). Z is up. An "
    "object's x and y are its centre and z is the height of its underside; the "
    "ground is z = 0. To cut a hole, make an object with hole=true that overlaps a "
    "solid, then group them. For character models: overlap simple shapes, "
    "blend_clay them, then sculpt. Check your work with screenshot. Every change "
    "can be undone.";

Json serverInfo() { return {{"name", "tinkerfab"}, {"title", "TinkerFab"}, {"version", "0.1.0"}}; }

Json failure(const Json& id, int code, const std::string& message, const Json& data = nullptr)
{
    Json error{{"code", code}, {"message", message}};
    if (!data.is_null())
        error["data"] = data;
    return {{"jsonrpc", "2.0"}, {"id", id}, {"error", error}};
}

Json success(const Json& id, Json result)
{
    return {{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move(result)}};
}

} // namespace

Json textResult(const std::string& text, bool isError)
{
    return {{"content", Json::array({{{"type", "text"}, {"text", text}}})}, {"isError", isError}};
}

std::optional<Json> Server::answer(const Json& message)
{
    if (!message.is_object())
        return failure(nullptr, -32600, "Not a request");
    const bool notification = !message.contains("id");
    const Json id = notification ? Json() : message.at("id");
    const auto method = message.find("method");
    if (method == message.end() || !method->is_string()) {
        // A reply to something: we never ask, so there is nothing to do.
        if (message.contains("result") || message.contains("error"))
            return std::nullopt;
        return failure(id, -32600, "Not a request");
    }
    if (notification)
        return std::nullopt;
    const std::string name = *method;
    const Json params = message.value("params", Json::object());
    if (!params.is_object())
        return failure(id, -32602, "params must be an object");

    // The newest revision names its version on every request.
    const Json meta = params.value("_meta", Json::object());
    const bool modern = meta.is_object() && meta.contains(kVersionKey);
    if (modern && meta.at(kVersionKey) != kModernVersion)
        return failure(id, -32022, "Unsupported protocol version",
                       {{"supported", {kModernVersion, kLegacyVersion}},
                        {"requested", meta.at(kVersionKey)}});
    auto finish = [&](Json result) {
        if (modern) {
            result["resultType"] = "complete";
            result["_meta"] = {{kServerKey, serverInfo()}};
        }
        return success(id, std::move(result));
    };

    if (name == "server/discover")
        return finish({{"supportedVersions", {kModernVersion}},
                       {"capabilities", {{"tools", Json::object()}}},
                       {"instructions", kInstructions},
                       {"ttlMs", 3600000},
                       {"cacheScope", "private"}});
    if (name == "initialize") {
        const Json wanted = params.value("protocolVersion", Json(kLegacyVersion));
        const bool known = wanted == "2024-11-05" || wanted == "2025-03-26" ||
                           wanted == "2025-06-18" || wanted == kLegacyVersion;
        return finish({{"protocolVersion", known ? wanted : Json(kLegacyVersion)},
                       {"capabilities", {{"tools", Json::object()}}},
                       {"serverInfo", serverInfo()},
                       {"instructions", kInstructions}});
    }
    if (name == "ping")
        return finish(Json::object());
    if (name == "tools/list") {
        Json result{{"tools", tools()}};
        if (modern) {
            result["ttlMs"] = 3600000;
            result["cacheScope"] = "private";
        }
        return finish(std::move(result));
    }
    if (name == "tools/call") {
        const Json tool = params.value("name", Json());
        const auto& all = tools();
        if (std::none_of(all.begin(), all.end(),
                         [&](const Json& t) { return t.at("name") == tool; }))
            return failure(id, -32602, "Unknown tool");
        Json arguments = params.value("arguments", Json::object());
        if (arguments.is_null())
            arguments = Json::object();
        if (!arguments.is_object())
            return failure(id, -32602, "arguments must be an object");
        return finish(call_(tool.get<std::string>(), arguments));
    }
    return failure(id, -32601, "Method not found");
}

std::optional<std::string> Server::handle(const std::string& line)
{
    auto text = [](const Json& j) {
        return j.dump(-1, ' ', false, Json::error_handler_t::replace);
    };
    const Json message = Json::parse(line, nullptr, false);
    if (message.is_discarded())
        return text(failure(nullptr, -32700, "Parse error"));
    auto one = [&](const Json& m) -> std::optional<Json> {
        try {
            return answer(m);
        } catch (const std::exception& e) {
            return failure(m.is_object() ? m.value("id", Json()) : Json(), -32603, e.what());
        }
    };
    if (message.is_array()) { // older revisions allow several at once
        Json replies = Json::array();
        for (const Json& m : message)
            if (auto r = one(m))
                replies.push_back(std::move(*r));
        if (replies.empty())
            return std::nullopt;
        return text(replies);
    }
    if (const auto r = one(message))
        return text(*r);
    return std::nullopt;
}

} // namespace tf::mcp
