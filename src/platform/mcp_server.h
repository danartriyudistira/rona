#pragma once

#include <cstdint>

namespace rona::platform {

/// Local JSON-line control endpoint for the RONA MCP bridge. It binds only to loopback.
class McpServer {
public:
    static McpServer& instance();
    void start(uint16_t port = 17890);
    void stop();
    bool running() const;
    uint16_t port() const;

private:
    McpServer() = default;
    ~McpServer();
    McpServer(const McpServer&) = delete;
    McpServer& operator=(const McpServer&) = delete;
    struct Impl;
    Impl* impl_ = nullptr;
};

} // namespace rona::platform
