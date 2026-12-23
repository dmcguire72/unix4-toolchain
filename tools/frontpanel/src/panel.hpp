#pragma once
#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

namespace v4p {

constexpr int kLamps = 64;
constexpr int kDefaultPort = 1145;
constexpr uint32_t kTogHalt = 1, kTogSbus = 2, kTogEnabl = 4;

struct Frame {
    uint32_t frame = 0, flags = 0, address = 0, data = 0;
    bool stale = false;
    bool running = false;
    std::array<uint8_t, kLamps> lamps{};
};
struct Controls { uint32_t switches = 0, aknob = 0, dknob = 3, toggles = kTogEnabl; };
enum class Command { Switches, Aknob, Dknob, Toggles, Key };

class Backend {
public:
    virtual ~Backend() = default;
    virtual std::optional<Frame> readFrame() = 0;
    virtual std::optional<Controls> takeControls() = 0;
    virtual void send(Command, uint32_t value) = 0;
    virtual bool connected() const { return true; }
    virtual bool running() = 0;
};

class MmapPanel : public Backend {
public:
    explicit MmapPanel(const std::string& path);
    ~MmapPanel() override;
    MmapPanel(const MmapPanel&) = delete;
    std::optional<Frame> readFrame() override;
    std::optional<Controls> takeControls() override;
    void send(Command, uint32_t value) override;
    Controls controls() const;
    bool running() override;

private:
    void initHeader(const std::string& path);
    void unmap();
    uint8_t* mem_ = nullptr;
    uint32_t lastFrame_ = 0;
    std::chrono::steady_clock::time_point lastFrameTime_{};
    bool haveFrame_ = false, controlsTaken_ = false, running_ = false;
    std::chrono::steady_clock::time_point lastScan_{};
};

std::string defaultPanelPath();
bool isV4Running();

constexpr size_t kFrameWire = 17 + kLamps, kControlsWire = 16;
std::string encodeU32(uint32_t v);
uint32_t decodeU32(const char* p);
std::string encodeFrame(const Frame&);
std::optional<Frame> decodeFrame(const std::string&);
std::string encodeControls(const Controls&);
std::optional<Controls> decodeControls(const std::string&);
const char* commandPath(Command);

}  // namespace v4p
