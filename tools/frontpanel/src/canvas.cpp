#include "canvas.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace {
constexpr float kPi = 3.14159265358979f;
constexpr int kSteps = 24;
#ifdef __APPLE__
constexpr float kPointToPixel = 1.0f;
#else
constexpr float kPointToPixel = 96.0f / 72.0f;
#endif

void arc(Points& p, float cx, float cy, float r, float from, float to) {
    for (int i = 0; i <= kSteps; ++i) {
        float a = (from + (to - from) * i / kSteps) * kPi / 180;
        p.push_back({cx + std::cos(a) * r, cy + std::sin(a) * r});
    }
}

double lanczos(double x) {
    if (x == 0) return 1;
    if (std::fabs(x) >= 3) return 0;
    double p = x * 3.14159265358979323846;
    return 3 * std::sin(p) * std::sin(p / 3) / (p * p);
}

std::vector<float> pass(const std::vector<float>& in, int w, int h, int nw) {
    std::vector<float> out(size_t(nw) * h * 4);
    double scale = double(w) / nw, fs = std::max(1.0, scale), support = 3 * fs;
    for (int x = 0; x < nw; ++x) {
        double center = (x + 0.5) * scale;
        int lo = std::max(0, int(center - support + 0.5)), hi = std::min(w, int(center + support + 0.5));
        std::vector<double> k;
        double sum = 0;
        for (int i = lo; i < hi; ++i) sum += k.emplace_back(lanczos((i - center + 0.5) / fs));
        for (int y = 0; y < h; ++y)
            for (int c = 0; c < 4; ++c) {
                double v = 0;
                for (int i = lo; i < hi; ++i) v += in[(size_t(y) * w + i) * 4 + c] * k[i - lo];
                out[(size_t(x) * h + y) * 4 + c] = float(std::clamp(v / sum, 0.0, 255.0));
            }
    }
    return out;
}
}  // namespace

Canvas::Canvas(SDL_Renderer* r, std::string font, float scale) : r_(r), fontPath_(std::move(font)), s_(scale) {
    SDL_SetRenderDrawBlendMode(r_, SDL_BLENDMODE_BLEND);
}

Canvas::~Canvas() { rescale(s_); }

void Canvas::rescale(float scale) {
    for (auto& [k, t] : texts_) SDL_DestroyTexture(t);
    for (auto* t : images_) SDL_DestroyTexture(t);
    for (auto& [k, f] : fonts_) TTF_CloseFont(f);
    texts_.clear();
    images_.clear();
    fonts_.clear();
    s_ = scale;
}

void Canvas::fill(const Points& in, Color color) {
    Points p;
    for (auto q : in) {
        SDL_FPoint d{q.x * s_, q.y * s_};
        if (p.empty() || std::hypot(d.x - p.back().x, d.y - p.back().y) > 1e-3f) p.push_back(d);
    }
    if (p.size() > 1 && std::hypot(p[0].x - p.back().x, p[0].y - p.back().y) <= 1e-3f) p.pop_back();
    const int n = int(p.size());
    if (n < 3) return;

    float area = 0;
    for (int i = 0; i < n; ++i) area += p[i].x * p[(i + 1) % n].y - p[(i + 1) % n].x * p[i].y;
    const float sign = area > 0 ? 1.f : -1.f;
    auto normal = [&](int i) {
        SDL_FPoint a = p[i], b = p[(i + 1) % n];
        float len = std::hypot(b.x - a.x, b.y - a.y);
        return SDL_FPoint{sign * (b.y - a.y) / len, -sign * (b.x - a.x) / len};
    };

    SDL_FColor solid{color.r / 255.f, color.g / 255.f, color.b / 255.f, 1}, clear = solid;
    clear.a = 0;
    std::vector<SDL_Vertex> v;
    std::vector<int> idx;
    for (int i = 0; i < n; ++i) {
        SDL_FPoint a = normal((i + n - 1) % n), b = normal(i);
        float d = std::max(0.3f, 1 + a.x * b.x + a.y * b.y);
        float mx = (a.x + b.x) / d * 0.5f, my = (a.y + b.y) / d * 0.5f;
        v.push_back({{p[i].x - mx, p[i].y - my}, solid, {0, 0}});
        v.push_back({{p[i].x + mx, p[i].y + my}, clear, {0, 0}});
    }
    for (int i = 0; i < n; ++i) {
        int j = (i + 1) % n;
        if (i > 0 && i < n - 1) idx.insert(idx.end(), {0, 2 * i, 2 * j});
        idx.insert(idx.end(), {2 * i, 2 * i + 1, 2 * j + 1, 2 * i, 2 * j + 1, 2 * j});
    }
    SDL_RenderGeometry(r_, nullptr, v.data(), int(v.size()), idx.data(), int(idx.size()));
}

void Canvas::rect(float x1, float y1, float x2, float y2, Color c) {
    fill({{x1, y1}, {x2, y1}, {x2, y2}, {x1, y2}}, c);
}

void Canvas::cornerRect(float x1, float y1, float x2, float y2, float r, int k, Color c) {
    Points p;
    if (k & TL) arc(p, x1 + r, y1 + r, r, 180, 270); else p.push_back({x1, y1});
    if (k & TR) arc(p, x2 - r, y1 + r, r, 270, 360); else p.push_back({x2, y1});
    if (k & BR) arc(p, x2 - r, y2 - r, r, 0, 90); else p.push_back({x2, y2});
    if (k & BL) arc(p, x1 + r, y2 - r, r, 90, 180); else p.push_back({x1, y2});
    fill(p, c);
}

void Canvas::smoothRect(float x1, float y1, float x2, float y2, float r, Color c) {
    const Points v{{x1 + r, y1}, {x2 - r, y1}, {x2, y1}, {x2, y1 + r}, {x2, y2 - r}, {x2, y2},
                   {x2 - r, y2}, {x1 + r, y2}, {x1, y2}, {x1, y2 - r}, {x1, y1 + r}, {x1, y1}};
    Points p;
    for (size_t i = 0; i < v.size(); ++i) {
        SDL_FPoint a = v[(i + v.size() - 1) % v.size()], b = v[i], d = v[(i + 1) % v.size()];
        SDL_FPoint s{(a.x + b.x) / 2, (a.y + b.y) / 2}, e{(b.x + d.x) / 2, (b.y + d.y) / 2};
        for (int j = 0; j < kSteps; ++j) {
            float t = float(j) / kSteps, u = 1 - t;
            p.push_back({u * u * s.x + 2 * u * t * b.x + t * t * e.x, u * u * s.y + 2 * u * t * b.y + t * t * e.y});
        }
    }
    fill(p, c);
}

void Canvas::oval(float x1, float y1, float x2, float y2, Color c) {
    float cx = (x1 + x2) / 2, cy = (y1 + y2) / 2, rx = (x2 - x1) / 2, ry = (y2 - y1) / 2;
    Points p;
    for (int i = 0; i < 64; ++i) {
        float a = i * 2 * kPi / 64;
        p.push_back({cx + std::cos(a) * rx, cy + std::sin(a) * ry});
    }
    fill(p, c);
}

void Canvas::text(float x, float y, const std::string& str, int size, Color c, Anchor anchor, bool bold) {
    int px = std::max(1, int(std::lround(size * kPointToPixel * s_)));
    TTF_Font*& font = fonts_[{px, bold}];
    if (!font) {
        std::string path = fontPath_;
        if (!bold)
            for (auto [from, to] : {std::pair{"-Bold.", "."}, {"arialbd.", "arial."}, {" Bold.", "."}})
                if (auto at = path.rfind(from); at != std::string::npos) {
                    path.replace(at, std::string(from).size(), to);
                    break;
                }
        font = TTF_OpenFont(path.c_str(), float(px));
        if (!font) throw std::runtime_error(std::string("cannot open font: ") + SDL_GetError());
        TTF_SetFontHinting(font, TTF_HINTING_LIGHT);
    }
    std::vector<std::string> lines;
    for (size_t a = 0;;) {
        size_t b = str.find('\n', a);
        lines.push_back(str.substr(a, b - a));
        if (b == std::string::npos) break;
        a = b + 1;
    }
    float lh = float(TTF_GetFontHeight(font)), top = std::round(y * s_ - lh * lines.size() / 2);
    for (size_t i = 0; i < lines.size(); ++i) {
        SDL_Texture*& t = texts_[{lines[i], px, bold, unsigned(c.r << 16 | c.g << 8 | c.b)}];
        if (!t) {
            SDL_Surface* sf = TTF_RenderText_Blended(font, lines[i].c_str(), 0, {c.r, c.g, c.b, 255});
            if (!sf) continue;
            t = SDL_CreateTextureFromSurface(r_, sf);
            SDL_DestroySurface(sf);
        }
        float w, h;
        SDL_GetTextureSize(t, &w, &h);
        float left = x * s_ - (anchor == Anchor::Center ? w / 2 : anchor == Anchor::E ? w : 0);
        SDL_FRect dst{std::round(left), top + i * lh, w, h};
        SDL_RenderTexture(r_, t, nullptr, &dst);
    }
}

Image Canvas::resample(SDL_Surface* src, int w, int h) {
    SDL_Surface* rgba = SDL_ConvertSurface(src, SDL_PIXELFORMAT_RGBA32);
    SDL_DestroySurface(src);
    if (!rgba) throw std::runtime_error(SDL_GetError());
    int iw = rgba->w, ih = rgba->h;
    std::vector<float> in(size_t(iw) * ih * 4);
    for (int y = 0; y < ih; ++y)
        for (int x = 0; x < iw; ++x) {
            const Uint8* p = static_cast<Uint8*>(rgba->pixels) + y * rgba->pitch + x * 4;
            float* o = &in[(size_t(y) * iw + x) * 4];
            for (int c = 0; c < 3; ++c) o[c] = p[c] * p[3] / 255.f;
            o[3] = p[3];
        }
    SDL_DestroySurface(rgba);
    int pw = std::max(1, int(std::lround(w * s_))), ph = std::max(1, int(std::lround(h * s_)));
    auto out = pass(pass(in, iw, ih, pw), ih, pw, ph);
    std::vector<Uint8> px(size_t(pw) * ph * 4);
    for (size_t i = 0; i < px.size(); i += 4) {
        float a = out[i + 3];
        for (int c = 0; c < 3; ++c) px[i + c] = Uint8(a > 0 ? std::min(255.f, out[i + c] * 255 / a) + 0.5f : 0);
        px[i + 3] = Uint8(a + 0.5f);
    }
    SDL_Texture* t = SDL_CreateTexture(r_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, pw, ph);
    if (!t) throw std::runtime_error(SDL_GetError());
    SDL_UpdateTexture(t, nullptr, px.data(), pw * 4);
    SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    images_.push_back(t);
    return {t, w, h};
}

static SDL_Surface* loadPng(const std::string& path) {
    SDL_Surface* s = SDL_LoadPNG(path.c_str());
    if (!s) throw std::runtime_error("Image not found or unreadable: " + path);
    return s;
}

Image Canvas::loadImage(const std::string& path, int w, int h) { return resample(loadPng(path), w, h); }

Image Canvas::loadImageScaled(const std::string& path, double div) {
    SDL_Surface* s = loadPng(path);
    return resample(s, std::max(1, int(s->w / div)), std::max(1, int(s->h / div)));
}

Image Canvas::loadImageFit(const std::string& path, int size) {
    SDL_Surface* s = loadPng(path);
    const double k = double(size) / std::max(s->w, s->h);
    return resample(s, std::max(1, int(std::lround(s->w * k))), std::max(1, int(std::lround(s->h * k))));
}

void Canvas::image(const Image& im, float x, float y, float alpha) {
    SDL_FRect dst{std::round(x * s_), std::round(y * s_), std::round(im.w * s_), std::round(im.h * s_)};
    SDL_SetTextureAlphaModFloat(im.tex, alpha);
    SDL_RenderTexture(r_, im.tex, nullptr, &dst);
}