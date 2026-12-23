#include <SDL3/SDL_main.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <memory>
#include <stdexcept>

#include "canvas.hpp"
#include "panel.hpp"
#include "remote.hpp"

using v4p::Command;

namespace {

constexpr int W = 1016, H = 486, PW = 30, X0 = 56, PY = 390, PH = 66;
constexpr Color BEZEL_BG = hex(0xf1f3f2), BEZEL_SHADOW = hex(0xb6b6b4), BEZEL_HI = hex(0xedeaeb),
                FACE_BG = hex(0x241F1F), SECTION = hex(0x1C1D1A), WHITE = hex(0xdbe2dd),
                RED_BAR = hex(0xc6415c), PLUM_BAR = hex(0x97586e), RED_PILL = hex(0xe03d58),
                PLUM_PILL = hex(0x98576a), BULB_IDLE = hex(0x301614), BULB_EDGE = hex(0x0c0808),
                LED_OFF{23, 17, 17}, LED_RED{192, 9, 26}, LED_AMBER{252, 83, 53};

constexpr int F5 = 5, F14 = 8, F20 = 12;

Color lerp(Color off, Color on, int level) {
    double t = std::pow(std::clamp(level / 255.0, 0.0, 1.0), 0.72);
    auto mix = [t](int a, int b) { return Uint8(a + (b - a) * t); };
    return {mix(off.r, on.r), mix(off.g, on.g), mix(off.b, on.b)};
}

struct Status { const char* label; int lamp; Color color; };
const Status STATUS[] = {
    {"ADRS ERR", 48, {222, 25, 31}}, {"RUN", 49, {248, 51, 49}},  {"PAUSE", 50, {252, 76, 48}},
    {"MASTER", 51, {217, 27, 39}},   {"USER", 52, {222, 24, 23}}, {"SUPER", 53, {222, 24, 23}},
    {"KERNEL", 54, {222, 24, 23}},   {"DATA", 55, {222, 24, 23}}};

enum class Kind { Switch, Key, Toggle };
struct RightPaddle { int slot; bool red; Kind kind; int id; };
const RightPaddle RIGHT[] = {
    {19, true, Kind::Key, 0},    {20, false, Kind::Key, 1},   {21, true, Kind::Key, 2},
    {22, false, Kind::Toggle, 0}, {23, true, Kind::Toggle, 1}, {24, false, Kind::Key, 3},
    {26, true, Kind::Key, 4},    {28, false, Kind::Key, 5},   {29, true, Kind::Key, 6}};

enum LockPos { LockOff, LockOffKey, LockMid, LockOnKey, LockOn };
constexpr Uint64 kLockStepMs = 150, kProcCheckMs = 500;

struct App {
    Canvas& c;
    std::unique_ptr<v4p::Backend> backend;
    v4p::Controls ctl;
    std::array<uint8_t, v4p::kLamps> lamps{};
    bool lit = false;
    bool powered = false;
    bool running = false;
    int lockPos = LockOff;
    std::deque<int> lockSteps;
    Uint64 nextLockStep = 0, nextProcCheck = 0;
    Uint64 releaseAt[16] = {};
    Image lock[5], logo, lever[2][2], spacer;
    int grab = -1;
    float grabY = 0;
    bool keyHeld = false;
    int knobGrab = -1;
    bool knobDragged = false;

    void loadAssets(const std::string& dir) {
        const char* keys[5] = {"lock.png", "lock_key.png", "lock_2-3-key.png", "lock-on_key.png", "lock-on.png"};
        for (int i = 0; i < 5; ++i) lock[i] = c.loadImageScaled(dir + "lock/" + keys[i], 3);
        logo = c.loadImageScaled(dir + "pdp11_45_text.png", 3.6);
        const char* files[2][2] = {{"lever_1.png", "lever_1_on.png"}, {"lever_0.png", "lever_0_on.png"}};
        for (int red = 0; red < 2; ++red)
            for (int up = 0; up < 2; ++up) lever[red][up] = c.loadImage(dir + "lever/" + files[red][up], PW - 2, PH);
        spacer = c.loadImage(dir + "lever/lever_s.png", PW - 2, PH);
    }

    void led(float cx, float cy, Color bulb) {
        c.oval(cx - 5.5f, cy - 5.5f, cx + 5.5f, cy + 5.5f, BULB_EDGE);
        c.oval(cx - 4.5f, cy - 4.5f, cx + 4.5f, cy + 4.5f, bulb);
    }
    void bigLed(float cx, float cy, float haloR, int level, Color color) {
        Color halo = level > 24 ? lerp({18, 14, 15}, color, int((level - 24) * 0.45)) : SECTION;
        c.oval(cx - haloR, cy - haloR, cx + haloR, cy + haloR, lit ? halo : SECTION);
        led(cx, cy, lit ? lerp(LED_OFF, color, level) : BULB_IDLE);
    }
    void selector(float x, float y, const char* name, int lamp) {
        c.oval(x - 10.5f, y - 3.5f, x - 3.5f, y + 3.5f, BULB_EDGE);
        c.oval(x - 9.5f, y - 2.5f, x - 4.5f, y + 2.5f, lit ? lerp(LED_OFF, LED_AMBER, lamps[lamp]) : BULB_IDLE);
        c.text(x, y, name, F5, WHITE, Anchor::W);
    }

    void faceplate() {
        c.rect(0, 0, W, 4, BEZEL_HI);
        c.rect(0, H - 5, W, H, BEZEL_SHADOW);

        c.smoothRect(21.5f, 11.5f, 650.5f, 44.5f, 4, hex(0xa1a2a2));
        c.smoothRect(22.5f, 12.5f, 649.5f, 43.5f, 4, hex(0xe9e9e9));
        for (int i = 0; i < 7; ++i) {
            float x = 45 + i * 12;
            c.rect(x, 19, x + 10, 37, hex(0xffffff));
            c.text(x + 5, 28, std::string(1, "digital"[i]), F14, hex(0xbcc0bf));
        }
        c.text(135, 29, " digital equipment corporation  •  maynard, massachusetts", F20, hex(0xb4b4b4), Anchor::W, false);

        c.smoothRect(23, 51, W - 23, 393, 40, BEZEL_SHADOW);
        c.smoothRect(25, 53, W - 25, 391, 40, hex(0xbfc3c2));
        c.smoothRect(31.5f, 59.5f, W - 31.5f, 386.5f, 45, hex(0x2e2728));
        c.smoothRect(32.5f, 60.5f, W - 32.5f, 385.5f, 45, FACE_BG);

        const float ax2 = X0 + 18 * PW, dx1 = X0 + 2 * PW;
        c.cornerRect(X0, 134, ax2, 174, 8, BR | BL, SECTION);
        c.cornerRect(dx1, 216, ax2, 256, 8, BR | BL, SECTION);
        c.smoothRect(658, 114, 976, 178, 10, SECTION);
        c.smoothRect(658, 200, 976, 264, 10, SECTION);
        c.smoothRect(658, 276, 976, 328, 10, SECTION);

        for (int g = 0; g < 5; ++g) {
            float x = X0 + g * 3 * PW;
            Color col = g % 2 == 0 ? RED_BAR : PLUM_BAR;
            if (g == 0) c.cornerRect(x, 124, x + 3 * PW - 1, 134, 6, TL, col);
            else c.rect(x, 124, x + 3 * PW - 1, 134, col);
        }
        c.cornerRect(X0 + 15 * PW, 124, ax2, 134, 6, TR, PLUM_BAR);
        c.text(ax2 - 8, 129, "ADDRESS", F5, WHITE, Anchor::E);
        for (int i = 0; i < 18; ++i) bigLed(X0 + i * PW + PW / 2, 151, 11, lamps[17 - i], LED_RED);

        const int segments[] = {1, 3, 3, 3, 3};
        float x = dx1;
        for (int i = 0; i < 5; ++i) {
            Color col = i % 2 == 0 ? RED_BAR : PLUM_BAR;
            float right = x + segments[i] * PW - 1;
            if (i == 0) c.cornerRect(x, 206, right, 216, 6, TL, col);
            else c.rect(x, 206, right, 216, col);
            x += segments[i] * PW;
        }
        c.cornerRect(x, 206, ax2, 216, 6, TR, PLUM_BAR);
        for (int i = 0; i < 16; ++i)
            bigLed(X0 + (i + 2) * PW + PW / 2, 233, 11, lamps[18 + 15 - i], LED_AMBER);

        const float nx = X0 + 10 * PW;
        c.fill({{nx - 5, 216}, {nx + 5, 216}, {nx, 224}}, PLUM_BAR);
        c.text(ax2 - 8, 211, "DATA", F5, WHITE, Anchor::E);

        c.text(82, 211, "POWER   LOCK", F5, WHITE);
        const Image& key = lock[lockPos];
        c.image(key, 80 - key.w / 2, 240 - key.h / 2);
        c.text(66, 269, "OFF", F5, WHITE);
        c.image(logo, 120 - logo.w / 2, 305 - logo.h / 2);

        const char* as[] = {"USER I", "SUPER I", "KERNEL I", "PROG PHY", "USER D", "SUPER D", "KERNEL D", "CONS PHY"};
        const float ax[] = {678, 738, 798, 856};
        for (int i = 0; i < 8; ++i) selector(ax[i % 4], i < 4 ? 132 : 160, as[i], 36 + i);
        const char* ds[] = {"DATA PATHS", "μ ADRS FPP/CPU", "BUS REGISTER", "DISPLAY REGISTER"};
        for (int i = 0; i < 4; ++i) selector(i % 2 ? 798 : 678, i < 2 ? 218 : 246, ds[i], 44 + i);

        for (int i = 0; i < 8; ++i) {
            float sx = 684 + i * 38;
            c.text(sx, 290, STATUS[i].label, F5, WHITE);
            bigLed(sx, 309, 10, lamps[STATUS[i].lamp], STATUS[i].color);
        }
    }

    void pill(int slot, int corners, Color col, const std::string& label) {
        float x = X0 + slot * PW;
        c.cornerRect(x + 2, 336, x + PW - 2, 376, 5, corners, col);
        c.text(x + PW / 2, 356, label, F5, WHITE);
    }

    void pills() {
        for (int i = 0; i < 18; ++i) {
            int bit = 17 - i, pos = bit % 3;
            pill(i, pos == 2 ? TL | BL : pos == 0 ? TR | BR : 0,
                 (bit / 3) % 2 == 1 ? RED_PILL : PLUM_PILL, std::to_string(bit));
        }
        pill(19, TL | TR | BL, RED_PILL, "LOAD\nADRS");
        pill(20, TL | TR, PLUM_PILL, "EXAM");
        pill(21, TL | TR, RED_PILL, "CONT");
        pill(22, TL | TR, PLUM_PILL, "ENABL\n────\nHALT");
        pill(23, TL | TR, RED_PILL, "S INST\n────\nS BUS\nCYCLE");
        pill(24, TL | TR | BR, PLUM_PILL, "START");
        pill(26, ALL, RED_PILL, "DEP");
        pill(28, TL | TR | BL, PLUM_PILL, "REG\nEXAM");
        pill(29, TL | TR | BR, RED_PILL, "REG\nDEP");
    }

    void paddle(int slot, const Image& im) {
        float x = X0 + slot * PW;
        c.rect(x, PY, x + PW, PY + PH + 3, hex(0x1a1718));
        c.image(im, x + 1, PY);
    }

    static const RightPaddle* rightAt(int slot) {
        for (const auto& p : RIGHT)
            if (p.slot == slot) return &p;
        return nullptr;
    }

    bool isUp(int slot) const {
        if (slot < 18) return (ctl.switches >> (17 - slot)) & 1;
        const RightPaddle& p = *rightAt(slot);
        if (p.kind == Kind::Key) return !(grab == slot && keyHeld) && releaseAt[p.id] == 0;
        return !(ctl.toggles & (p.id == 0 ? v4p::kTogHalt : v4p::kTogSbus));
    }

    void paddles() {
        for (int i = 0; i < 18; ++i) paddle(i, lever[((17 - i) / 3) % 2 == 1][isUp(i)]);
        for (const auto& p : RIGHT) paddle(p.slot, lever[p.red][isUp(p.slot)]);
        for (int slot : {18, 25, 27}) paddle(slot, spacer);
    }

    void knob(float cx, float cy, int pos, int total) {
        float start = total > 4 ? 120.f : 130.f, step = (total > 4 ? 240.f : 110.f) / std::max(1, total - 1);
        float ang = (start + pos * step) * SDL_PI_F / 180, ca = std::cos(ang), sa = std::sin(ang);
        auto at = [&](float ox, float oy, float u, float v) {
            return SDL_FPoint{ox + u * ca - v * sa, oy + u * sa + v * ca};
        };
        auto capsule = [&](float ox, float oy, float hl, float hw, float cr) {
            Points p;
            const float cu[] = {1, -1, -1, 1}, cv[] = {1, 1, -1, -1};
            for (int k = 0; k < 4; ++k)
                for (int i = 0; i <= 16; ++i) {
                    float a = (k * 90 + 90.f * i / 16) * SDL_PI_F / 180;
                    p.push_back(at(ox, oy, cu[k] * (hl - cr) + std::cos(a) * cr, cv[k] * (hw - cr) + std::sin(a) * cr));
                }
            return p;
        };
        c.oval(cx - 22, cy - 20, cx + 26, cy + 28, hex(0x141313));
        c.fill(capsule(cx + 1.5f, cy + 2.5f, 21.5f, 7.5f, 5), hex(0x080707));
        c.fill(capsule(cx, cy, 22, 9, 5.5f), hex(0x484042));
        c.fill(capsule(cx, cy, 21, 8, 4.5f), hex(0x323637));
        c.fill({at(cx, cy, -1.5f, -1.5f), at(cx, cy, 23, -1.5f), at(cx, cy, 23, 1.5f), at(cx, cy, -1.5f, 1.5f)},
               hex(0xfffbff));
        c.oval(cx - 3, cy - 3, cx + 3, cy + 3, hex(0xfffbff));
    }

    void draw() {
        c.rect(-1, -1, W + 1, H + 1, BEZEL_BG);
        faceplate();
        pills();
        paddles();
        knob(935, 146, int(ctl.aknob), 8);
        knob(935, 232, int(ctl.dknob), 4);
    }

    void send(Command cmd, uint32_t v) {
        if (backend) backend->send(cmd, v);
    }

    void setLever(int slot, bool up) {
        if (slot < 18) {
            const uint32_t mask = 1u << (17 - slot);
            const uint32_t v = up ? ctl.switches | mask : ctl.switches & ~mask;
            if (v != ctl.switches) send(Command::Switches, ctl.switches = v);
            return;
        }
        const RightPaddle& p = *rightAt(slot);
        if (p.kind == Kind::Key) {
            if (keyHeld == !up) return;
            keyHeld = !up;
            if (keyHeld) {
                send(Command::Key, p.id);
                releaseAt[p.id] = SDL_GetTicks() + 120;
            }
            return;
        }
        if (isUp(slot) == up) return;
        if (p.id != 0) ctl.toggles ^= v4p::kTogSbus;
        else if (up) ctl.toggles = (ctl.toggles & ~v4p::kTogHalt) | v4p::kTogEnabl;
        else ctl.toggles = (ctl.toggles & ~v4p::kTogEnabl) | v4p::kTogHalt;
        send(Command::Toggles, ctl.toggles);
    }

    void setKnob(int k, int pos) {
        uint32_t& value = k == 0 ? ctl.aknob : ctl.dknob;
        if (int(value) != pos) send(k == 0 ? Command::Aknob : Command::Dknob, value = uint32_t(pos));
    }

    void press(int x, int y) {
        release(false);
        auto hit = [&](int cy) { return (x - 935) * (x - 935) + (y - cy) * (y - cy) <= 28 * 28; };
        if (hit(146) || hit(232)) {
            knobGrab = hit(146) ? 0 : 1;
            knobDragged = false;
            grabY = float(y);
            return;
        }
        if (y < PY - 12 || y > PY + PH + 8 || x < X0) return;
        const int slot = (x - X0) / PW;
        const RightPaddle* p = rightAt(slot);
        if (slot >= 18 && !p) return;
        grab = slot;
        grabY = float(y);
        setLever(slot, p && p->kind == Kind::Key ? false : !isUp(slot));
    }

    void drag(int y) {
        constexpr int kDrag = 12;
        if ((grab < 0 && knobGrab < 0) || std::abs(y - grabY) < kDrag) return;
        if (knobGrab >= 0) {
            const int steps = int((grabY - y) / kDrag);
            const int now = int(knobGrab == 0 ? ctl.aknob : ctl.dknob);
            setKnob(knobGrab, std::clamp(now + steps, 0, knobGrab == 0 ? 7 : 3));
            grabY -= float(steps * kDrag);
            knobDragged = true;
            return;
        }
        setLever(grab, y < grabY);
        grabY = float(y);
    }

    void release(bool click) {
        if (click && knobGrab >= 0 && !knobDragged)
            setKnob(knobGrab, int((knobGrab == 0 ? ctl.aknob + 1 : ctl.dknob + 1) % (knobGrab == 0 ? 8 : 4)));
        knobGrab = -1;
        grab = -1;
        keyHeld = false;
    }

    void initPower() {
        running = powered = backend && backend->running();
        lockPos = running ? LockOn : LockOff;
        nextProcCheck = SDL_GetTicks() + kProcCheckMs;
    }

    void startLockAnimation(bool on) {
        lockSteps.clear();
        const int target = on ? LockOn : LockOff, targetKey = on ? LockOnKey : LockOffKey;
        const bool mid = lockPos == LockMid;
        const bool curOn = lockPos >= LockOnKey;
        if (mid || curOn != on) {
            if (!mid) {
                if (lockPos == LockOn) lockSteps.push_back(LockOnKey);
                if (lockPos == LockOff) lockSteps.push_back(LockOffKey);
                lockSteps.push_back(LockMid);
            }
            lockSteps.push_back(targetKey);
        }
        lockSteps.push_back(target);
        nextLockStep = 0;
    }

    bool animate(Uint64 now) {
        if (now >= nextProcCheck) {
            nextProcCheck = now + kProcCheckMs;
            if (bool r = backend->running(); r != running) startLockAnimation(running = r);
        }
        if (lockSteps.empty() || now < nextLockStep) return false;
        lockPos = lockSteps.front();
        lockSteps.pop_front();
        nextLockStep = now + kLockStepMs;
        if (lockSteps.empty()) powered = running;
        return true;
    }

    bool tick() {
        bool dirty = false;
        Uint64 now = SDL_GetTicks();
        for (auto& t : releaseAt)
            if (t && now >= t) t = 0, dirty = true;
        if (!backend) return dirty;
        if (auto k = backend->takeControls()) {
            ctl = {k->switches & 0x3FFFF, k->aknob % 8, k->dknob % 4, k->toggles};
            dirty = true;
        }
        dirty |= animate(now);
        if (!powered) {
            if (lit) lit = false, lamps = {}, dirty = true;
        } else if (auto f = backend->readFrame(); f && f->lamps != lamps) {
            lamps = f->lamps;
            lit = dirty = true;
        }
        return dirty;
    }
};

std::string findFont() {
    if (const char* f = std::getenv("V4PANEL_FONT")) return f;
    for (const char* f : {"/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
                          "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
                          "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans-Bold.ttf",
                          "/usr/share/fonts/dejavu/DejaVuSans-Bold.ttf", 
                          "C:/Windows/Fonts/arialbd.ttf",
                          "/System/Library/Fonts/Supplemental/Arial Bold.ttf"})
        if (std::filesystem::exists(f)) return f;
    throw std::runtime_error("no font found; set V4PANEL_FONT to a .ttf file");
}

void errorBox(SDL_Window* w, const std::string& msg) {
    SDL_Log("%s", msg.c_str());
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "V4 Panel Error", msg.c_str(), w);
}

const char* TITLE = "DEC PDP-11/45 Front Panel";

void run(SDL_Window* window, SDL_Renderer* renderer, const std::string& path, const std::string& addr) {
    Canvas canvas(renderer, findFont(), 1);
    App app{canvas};
    const char* assets = std::getenv("V4PANEL_ASSETS");
    const std::string dir = assets ? std::string(assets) + "/" : std::string(SDL_GetBasePath()) + "assets/";

    SDL_Rect view{};
    float scale = 0;
    auto fit = [&] {
        int ow, oh;
        SDL_GetRenderOutputSize(renderer, &ow, &oh);
        const float s = std::min(float(ow) / W, float(oh) / H);
        if (s <= 0) return;
        view.w = int(std::lround(W * s));
        view.h = int(std::lround(H * s));
        view.x = (ow - view.w) / 2;
        view.y = (oh - view.h) / 2;
        if (s != scale) {
            canvas.rescale(scale = s);
            app.loadAssets(dir);
        }
    };
    fit();

    try {
        if (addr.empty()) {
            app.backend = std::make_unique<v4p::MmapPanel>(path);
        } else {
            auto remote = std::make_unique<v4p::RemotePanel>(addr);
            if (auto e = remote->initialError(); !e.empty())
                errorBox(window, "Cannot reach panel daemon (will keep trying):\n" + e);
            app.backend = std::move(remote);
        }
    } catch (const std::exception& e) {
        errorBox(window, std::string("Cannot open panel:\n") + e.what());
    }

    app.initPower();

    const char* shot = std::getenv("V4PANEL_SCREENSHOT");
    const char* delay = std::getenv("V4PANEL_SCREENSHOT_MS");
    const Uint64 shotAt = SDL_GetTicks() + (delay ? std::atoi(delay) : 100);
    bool dirty = true, online = true;
    for (;;) {
        SDL_Event e;
        if (SDL_WaitEventTimeout(&e, 16)) {
            do {
                if (e.type == SDL_EVENT_QUIT) return;
                const float density = SDL_GetWindowPixelDensity(window);
                auto lx = [&](float x) { return int((x * density - view.x) / scale); };
                auto ly = [&](float y) { return int((y * density - view.y) / scale); };
                if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT)
                    app.press(lx(e.button.x), ly(e.button.y));
                else if (e.type == SDL_EVENT_MOUSE_MOTION)
                    app.drag(ly(e.motion.y));
                else if (e.type == SDL_EVENT_MOUSE_BUTTON_UP && e.button.button == SDL_BUTTON_LEFT)
                    app.release(true);
                else if (e.type == SDL_EVENT_WINDOW_FOCUS_LOST)
                    app.release(false);
                dirty = true;
            } while (SDL_PollEvent(&e));
        }
        dirty |= app.tick();
        if (shot && SDL_GetTicks() < shotAt) continue;
        if (app.backend && app.backend->connected() != online) {
            online = !online;
            SDL_SetWindowTitle(window, (std::string(TITLE) + (online ? "" : " (disconnected)")).c_str());
        }
        if (!dirty && !shot) continue;
        dirty = false;
        fit();
        SDL_SetRenderViewport(renderer, nullptr);
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_RenderClear(renderer);
        SDL_SetRenderViewport(renderer, &view);
        app.draw();
        if (shot) {
            if (SDL_Surface* s = SDL_RenderReadPixels(renderer, nullptr)) {
                SDL_SaveBMP(s, shot);
                SDL_DestroySurface(s);
            }
            return;
        }
        SDL_RenderPresent(renderer);
    }
}

}  // namespace

int main(int argc, char** argv) {
    std::string path, addr;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--connect" && i + 1 < argc) addr = argv[++i];
        else if (a.rfind("--connect=", 0) == 0) addr = a.substr(10);
        else if (a.rfind("-", 0) != 0 && path.empty()) path = a;
        else {
            SDL_Log("usage: pdp11-panel [PANEL_FILE | --connect HOST[:PORT]]");
            return a == "-h" || a == "--help" ? 0 : 2;
        }
    }
    if (!path.empty() && !addr.empty()) {
        SDL_Log("give either a panel file or --connect, not both");
        return 2;
    }
    if (path.empty()) path = v4p::defaultPanelPath();

    if (!SDL_Init(SDL_INIT_VIDEO) || !TTF_Init()) {
        SDL_Log("init failed: %s", SDL_GetError());
        return 1;
    }
    SDL_Window* window = SDL_CreateWindow(TITLE, W, H, SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIDDEN);
    SDL_Renderer* renderer = window ? SDL_CreateRenderer(window, nullptr) : nullptr;
    int status = 1;
    if (renderer) {
        float k = SDL_GetWindowDisplayScale(window) / SDL_GetWindowPixelDensity(window);
        if (k > 0) SDL_SetWindowSize(window, int(W * k), int(H * k));
        SDL_SetWindowMinimumSize(window, W / 2, H / 2);
        SDL_ShowWindow(window);
        SDL_SyncWindow(window);
        SDL_SetRenderVSync(renderer, 1);
        try {
            run(window, renderer, path, addr);
            status = 0;
        } catch (const std::exception& e) {
            errorBox(window, e.what());
        }
    } else {
        SDL_Log("cannot create window: %s", SDL_GetError());
    }
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    TTF_Quit();
    SDL_Quit();
    return status;
}