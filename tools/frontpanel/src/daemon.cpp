#include <httplib.h>

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <mutex>

#include "panel.hpp"

namespace {
httplib::Server* g_server = nullptr;
void onSignal(int) {
    if (g_server) g_server->stop();
}
int usage(int code) {
    std::fprintf(code ? stderr : stdout,
                 "usage: pdp11-paneld [PANEL_FILE] [--listen HOST:PORT]\n"
                 "  default listen address is 127.0.0.1:%d\n"
                 "  set V4PANEL_TOKEN to require a set token from clients\n", v4p::kDefaultPort);
    return code;
}
}  // namespace

int main(int argc, char** argv) {
    std::string path, host = "127.0.0.1";
    int port = v4p::kDefaultPort;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "-h" || a == "--help") return usage(0);
        if (a == "--listen" && i + 1 < argc) {
            std::string v = argv[++i];
            auto colon = v.rfind(':');
            if (colon != std::string::npos && (v[0] != '[' || v[colon - 1] == ']')) {
                port = std::atoi(v.c_str() + colon + 1);
                v.resize(colon);
            }
            if (v.size() > 1 && v.front() == '[') v = v.substr(1, v.size() - 2);
            host = v;
            if (host.empty() || port < 1 || port > 65535) return usage(2);
        } else if (a.rfind("-", 0) == 0 || !path.empty()) {
            return usage(2);
        } else {
            path = a;
        }
    }
    if (path.empty()) path = v4p::defaultPanelPath();

    try {
        v4p::MmapPanel panel(path);
        std::mutex lock;
        const char* env = std::getenv("V4PANEL_TOKEN");
        const std::string token = env ? env : "";

        httplib::Server server;
        server.new_task_queue = [] { return new httplib::ThreadPool(32); };
        server.set_keep_alive_max_count(1000000);
        server.set_tcp_nodelay(true);
        server.set_payload_max_length(64);
        server.set_pre_routing_handler([&](const httplib::Request& req, httplib::Response& res) {
            if (token.empty() || req.get_header_value("Authorization") == "Bearer " + token)
                return httplib::Server::HandlerResponse::Unhandled;
            res.status = 401;
            return httplib::Server::HandlerResponse::Handled;
        });
        server.Get("/v1/frame", [&](const httplib::Request&, httplib::Response& res) {
            std::lock_guard g(lock);
            auto f = panel.readFrame();
            if (f) f->running = panel.running();
            if (f)
                res.set_content(v4p::encodeFrame(*f), "application/octet-stream");
            else
                res.status = 503;
        });
        server.Get("/v1/controls", [&](const httplib::Request&, httplib::Response& res) {
            std::lock_guard g(lock);
            res.set_content(v4p::encodeControls(panel.controls()), "application/octet-stream");
        });
        using v4p::Command;
        for (auto cmd : {Command::Switches, Command::Aknob, Command::Dknob, Command::Toggles, Command::Key})
            server.Post(v4p::commandPath(cmd), [&, cmd](const httplib::Request& req, httplib::Response& res) {
                if (req.body.size() != 4) { res.status = 400; return; }
                uint32_t v = v4p::decodeU32(req.body.data());
                if (cmd == Command::Key && v >= 16) { res.status = 400; return; }
                std::lock_guard g(lock);
                panel.send(cmd, v);
                res.status = 204;
            });

        if (!server.bind_to_port(host, port)) {
            std::fprintf(stderr, "cannot listen on %s:%d\n", host.c_str(), port);
            return 1;
        }
        g_server = &server;
        std::signal(SIGINT, onSignal);
        std::signal(SIGTERM, onSignal);
        std::printf("serving %s on %s:%d%s\n", path.c_str(), host.c_str(), port,
                    token.empty() ? " (no token)" : " (token required)");
        std::fflush(stdout);
        server.listen_after_bind();
        g_server = nullptr;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "pdp11-paneld: %s\n", e.what());
        return 1;
    }
    return 0;
}
