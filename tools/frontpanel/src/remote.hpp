#pragma once
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

#include "panel.hpp"

namespace v4p {

class RemotePanel : public Backend {
public:
    explicit RemotePanel(const std::string& addr);
    ~RemotePanel() override;
    std::optional<Frame> readFrame() override;
    std::optional<Controls> takeControls() override;
    void send(Command, uint32_t value) override;
    bool connected() const override;
    bool running() override;
    std::string initialError() const { return initialError_; }

private:
    void run();
    std::string url_, token_, initialError_;
    mutable std::mutex m_;
    std::condition_variable cv_;
    std::deque<std::pair<Command, uint32_t>> queue_;
    std::optional<Frame> frame_;
    std::optional<Controls> controls_;
    bool connected_ = false, stop_ = false;
    std::thread thread_;
};

}  // namespace v4p
