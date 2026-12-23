#include "remote.hpp"

#include <cpr/cpr.h>

#include <cstdlib>
#include <stdexcept>

namespace v4p {
namespace {

std::string baseUrl(std::string a) {
    if (a.rfind("http://", 0) == 0) a.erase(0, 7);
    while (!a.empty() && a.back() == '/') a.pop_back();
    if (a.empty() || a.find_first_of("/ ?#@") != std::string::npos)
        throw std::runtime_error("bad --connect address (use HOST, HOST:PORT or [IPv6]:PORT)");
    bool hasPort = a[0] == '[' ? a.find("]:") != std::string::npos : a.find(':') != std::string::npos;
    if (!hasPort) a += ":" + std::to_string(kDefaultPort);
    return "http://" + a;
}

void setup(cpr::Session& s, const std::string& token) {
    s.SetTimeout(cpr::Timeout{1500});
    s.SetProxies(cpr::Proxies{{"http", ""}});
    if (!token.empty()) s.SetHeader(cpr::Header{{"Authorization", "Bearer " + token}});
}

std::string describe(const cpr::Response& r) {
    if (r.error) return r.error.message;
    if (r.status_code == 401) return "unauthorized (check V4PANEL_TOKEN)";
    return "HTTP " + std::to_string(r.status_code);
}

}  // namespace

RemotePanel::RemotePanel(const std::string& addr) : url_(baseUrl(addr)) {
    if (const char* t = std::getenv("V4PANEL_TOKEN")) token_ = t;
    cpr::Session s;
    setup(s, token_);
    s.SetUrl(cpr::Url{url_ + "/v1/controls"});
    auto r = s.Get();
    if (r.status_code == 200) controls_ = decodeControls(r.text);
    connected_ = controls_.has_value();
    if (connected_) {
        s.SetUrl(cpr::Url{url_ + "/v1/frame"});
        auto f = s.Get();
        if (f.status_code == 200) frame_ = decodeFrame(f.text);
    }
    if (!connected_) initialError_ = url_ + ": " + describe(r);
    thread_ = std::thread(&RemotePanel::run, this);
}

RemotePanel::~RemotePanel() {
    {
        std::lock_guard lock(m_);
        stop_ = true;
    }
    cv_.notify_all();
    thread_.join();
}

void RemotePanel::run() {
    using namespace std::chrono_literals;
    cpr::Session get, post;
    setup(get, token_);
    setup(post, token_);
    auto nextPoll = std::chrono::steady_clock::now();
    std::unique_lock lock(m_);
    auto lost = [&] {
        connected_ = false;
        queue_.clear();
    };
    for (;;) {
        if (!connected_) {
            if (stop_) break;
            lock.unlock();
            get.SetUrl(cpr::Url{url_ + "/v1/controls"});
            auto r = get.Get();
            lock.lock();
            auto c = r.status_code == 200 ? decodeControls(r.text) : std::nullopt;
            if (c) {
                controls_ = c;
                connected_ = true;
                queue_.clear();
            } else {
                cv_.wait_for(lock, 500ms, [&] { return stop_; });
            }
            continue;
        }
        if (!queue_.empty()) {
            auto [cmd, value] = queue_.front();
            queue_.pop_front();
            lock.unlock();
            post.SetUrl(cpr::Url{url_ + commandPath(cmd)});
            post.SetBody(cpr::Body{encodeU32(value)});
            auto r = post.Post();
            lock.lock();
            if (r.status_code != 204) lost();
            continue;
        }
        if (stop_) break;
        if (std::chrono::steady_clock::now() >= nextPoll) {
            nextPoll = std::chrono::steady_clock::now() + 16ms;
            lock.unlock();
            get.SetUrl(cpr::Url{url_ + "/v1/frame"});
            auto r = get.Get();
            lock.lock();
            if (r.status_code == 200) {
                if (auto f = decodeFrame(r.text)) frame_ = f;
            } else if (r.status_code != 503) {
                lost();
            }
            continue;
        }
        cv_.wait_until(lock, nextPoll, [&] { return stop_ || !queue_.empty(); });
    }
}

std::optional<Frame> RemotePanel::readFrame() {
    std::lock_guard lock(m_);
    return frame_;
}
std::optional<Controls> RemotePanel::takeControls() {
    std::lock_guard lock(m_);
    auto c = controls_;
    controls_.reset();
    return c;
}
void RemotePanel::send(Command c, uint32_t v) {
    {
        std::lock_guard lock(m_);
        if (!connected_) return;
        queue_.emplace_back(c, v);
    }
    cv_.notify_all();
}
bool RemotePanel::running() {
    std::lock_guard lock(m_);
    return connected_ && frame_ && frame_->running;
}
bool RemotePanel::connected() const {
    std::lock_guard lock(m_);
    return connected_;
}

}  // namespace v4p
