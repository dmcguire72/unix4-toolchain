#pragma once
#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>

#include <map>
#include <string>
#include <tuple>
#include <vector>

struct Color { Uint8 r, g, b; };
constexpr Color hex(unsigned v) { return {Uint8(v >> 16), Uint8(v >> 8), Uint8(v)}; }
using Points = std::vector<SDL_FPoint>;
enum Corner { TL = 1, TR = 2, BR = 4, BL = 8, ALL = 15 };
enum class Anchor { Center, W, E };
struct Image { SDL_Texture* tex = nullptr; int w = 0, h = 0; };

class Canvas {
public:
    Canvas(SDL_Renderer*, std::string fontPath, float scale);
    ~Canvas();
    void rescale(float scale);
    void fill(const Points&, Color);
    void rect(float x1, float y1, float x2, float y2, Color);
    void cornerRect(float x1, float y1, float x2, float y2, float r, int corners, Color);
    void smoothRect(float x1, float y1, float x2, float y2, float r, Color);
    void oval(float x1, float y1, float x2, float y2, Color);
    void text(float x, float y, const std::string&, int tkSize, Color, Anchor = Anchor::Center, bool bold = true);
    Image loadImage(const std::string& path, int w, int h);
    Image loadImageScaled(const std::string& path, double divisor);
    Image loadImageFit(const std::string& path, int size);
    void image(const Image&, float x, float y, float alpha = 1);

private:
    Image resample(SDL_Surface*, int w, int h);
    SDL_Renderer* r_;
    std::string fontPath_;
    float s_;
    std::map<std::pair<int, bool>, TTF_Font*> fonts_;
    std::map<std::tuple<std::string, int, bool, unsigned>, SDL_Texture*> texts_;
    std::vector<SDL_Texture*> images_;
};