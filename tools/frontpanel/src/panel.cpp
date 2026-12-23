#include "panel.hpp"

#include <atomic>
#include <bit>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <thread>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace v4p {
namespace {

static_assert(std::endian::native == std::endian::little, "the panel file is little-endian");

constexpr size_t kFileSize = 8192;
constexpr uint32_t kPublicSize = 512;
constexpr int kStaleMs = 250;
constexpr int oMajor = 8, oSize = 12, oSeq = 64, oFrame = 68, oFlags = 72, oLamps = 80,
              oAddr = 144, oData = 148, oSwitches = 256, oAknob = 260, oDknob = 264,
              oToggles = 268, oKeys = 272;
constexpr char kMagic[8] = {'V', '4', 'P', 'A', 'N', 'E', 'L', '\0'};

std::atomic_ref<uint32_t> word(uint8_t* mem, int off) {
    return std::atomic_ref<uint32_t>(*reinterpret_cast<uint32_t*>(mem + off));
}

}  // namespace

std::string defaultPanelPath() {
    if (const char* env = std::getenv("V4PANEL"); env && *env)
        return std::filesystem::absolute(env).string();
    return (std::filesystem::temp_directory_path() / "v4panel.bin").string();
}

MmapPanel::MmapPanel(const std::string& path) {
#ifdef _WIN32
    HANDLE file = CreateFileW(std::filesystem::u8path(path).c_str(), GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) throw std::runtime_error("cannot open " + path);
    HANDLE map = CreateFileMappingW(file, nullptr, PAGE_READWRITE, 0, kFileSize, nullptr);
    CloseHandle(file);
    if (!map) throw std::runtime_error("cannot map " + path);
    mem_ = static_cast<uint8_t*>(MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, kFileSize));
    CloseHandle(map);
    if (!mem_) throw std::runtime_error("cannot map " + path);
#else
    int fd = ::open(path.c_str(), O_RDWR | O_CREAT, 0600);
    if (fd < 0) throw std::runtime_error("cannot open " + path + ": " + std::strerror(errno));
    struct stat st {};
    if (fstat(fd, &st) != 0 || (st.st_size < off_t(kFileSize) && ftruncate(fd, kFileSize) != 0)) {
        ::close(fd);
        throw std::runtime_error("cannot size " + path);
    }
    void* p = mmap(nullptr, kFileSize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    ::close(fd);
    if (p == MAP_FAILED) throw std::runtime_error("cannot map " + path);
    mem_ = static_cast<uint8_t*>(p);
#endif
    try {
        initHeader(path);
    } catch (...) {
        unmap();
        throw;
    }
}

MmapPanel::~MmapPanel() { unmap(); }

void MmapPanel::unmap() {
    if (!mem_) return;
#ifdef _WIN32
    UnmapViewOfFile(mem_);
#else
    munmap(mem_, kFileSize);
#endif
    mem_ = nullptr;
}

void MmapPanel::initHeader(const std::string& path) {
    auto matches = [&] { return std::memcmp(mem_, kMagic, 8) == 0; };
    static const char zero[8] = {};
    if (!matches()) {
        if (std::memcmp(mem_, zero, 8) != 0) {
            for (int i = 0; i < 200 && !matches(); ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            if (!matches()) throw std::runtime_error("Unrecognized file magic in " + path);
        } else {
            const uint16_t version[2] = {1, 0};
            std::memcpy(mem_ + oMajor, version, 4);
            word(mem_, oSize).store(kPublicSize);
            word(mem_, oDknob).store(3);
            std::memcpy(mem_ + 4, kMagic + 4, 4);
            std::atomic_thread_fence(std::memory_order_release);
            std::memcpy(mem_, kMagic, 4);
        }
    }
    uint16_t major;
    std::memcpy(&major, mem_ + oMajor, 2);
    if (major != 1) throw std::runtime_error("Unsupported protocol version " + std::to_string(major));
}

std::optional<Frame> MmapPanel::readFrame() {
    for (int i = 0; i < 256; ++i) {
        uint32_t before = word(mem_, oSeq).load(std::memory_order_acquire);
        if (before & 1) continue;
        Frame f;
        f.frame = word(mem_, oFrame).load(std::memory_order_relaxed);
        f.flags = word(mem_, oFlags).load(std::memory_order_relaxed);
        f.address = word(mem_, oAddr).load(std::memory_order_relaxed);
        f.data = word(mem_, oData).load(std::memory_order_relaxed);
        std::memcpy(f.lamps.data(), mem_ + oLamps, kLamps);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (word(mem_, oSeq).load(std::memory_order_relaxed) != before) continue;

        auto now = std::chrono::steady_clock::now();
        if (!haveFrame_ || f.frame != lastFrame_) {
            lastFrame_ = f.frame;
            lastFrameTime_ = now;
            haveFrame_ = true;
        }
        f.stale = now - lastFrameTime_ > std::chrono::milliseconds(kStaleMs);
        return f;
    }
    return std::nullopt;
}

bool MmapPanel::running() {
    auto now = std::chrono::steady_clock::now();
    if (lastScan_ == std::chrono::steady_clock::time_point{} || now - lastScan_ >= std::chrono::milliseconds(500)) {
        running_ = isV4Running();
        lastScan_ = now;
    }
    return running_;
}

Controls MmapPanel::controls() const {
    return {word(mem_, oSwitches).load(), word(mem_, oAknob).load(), word(mem_, oDknob).load(),
            word(mem_, oToggles).load()};
}

std::optional<Controls> MmapPanel::takeControls() {
    if (controlsTaken_) return std::nullopt;
    controlsTaken_ = true;
    return controls();
}

void MmapPanel::send(Command c, uint32_t v) {
    switch (c) {
        case Command::Switches: word(mem_, oSwitches).store(v & 0x3FFFF); break;
        case Command::Aknob: word(mem_, oAknob).store(v); break;
        case Command::Dknob: word(mem_, oDknob).store(v); break;
        case Command::Toggles: word(mem_, oToggles).store(v); break;
        case Command::Key:
            if (v < 16) word(mem_, oKeys + 4 * int(v)).fetch_add(1);
            break;
    }
}

std::string encodeU32(uint32_t v) { return std::string(reinterpret_cast<const char*>(&v), 4); }
uint32_t decodeU32(const char* p) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

std::string encodeFrame(const Frame& f) {
    std::string s = encodeU32(f.frame) + encodeU32(f.flags) + encodeU32(f.address) + encodeU32(f.data);
    s += char((f.stale ? 1 : 0) | (f.running ? 2 : 0));
    s.append(reinterpret_cast<const char*>(f.lamps.data()), kLamps);
    return s;
}
std::optional<Frame> decodeFrame(const std::string& s) {
    if (s.size() != kFrameWire) return std::nullopt;
    Frame f{decodeU32(&s[0]), decodeU32(&s[4]), decodeU32(&s[8]), decodeU32(&s[12]), (s[16] & 1) != 0, (s[16] & 2) != 0, {}};
    std::memcpy(f.lamps.data(), &s[17], kLamps);
    return f;
}
std::string encodeControls(const Controls& c) {
    return encodeU32(c.switches) + encodeU32(c.aknob) + encodeU32(c.dknob) + encodeU32(c.toggles);
}
std::optional<Controls> decodeControls(const std::string& s) {
    if (s.size() != kControlsWire) return std::nullopt;
    return Controls{decodeU32(&s[0]), decodeU32(&s[4]), decodeU32(&s[8]), decodeU32(&s[12])};
}
const char* commandPath(Command c) {
    static const char* paths[] = {"/v1/switches", "/v1/aknob", "/v1/dknob", "/v1/toggles", "/v1/key"};
    return paths[int(c)];
}

}  // namespace v4p
