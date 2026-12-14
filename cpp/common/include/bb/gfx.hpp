// The part of love.graphics / love.image the programs use, on SDL2 + OpenGL (fixed function).
// Same conventions as LOVE 11.4: colours 0..1, y down, alpha blending, scissor in window pixels, text top-left at (x,y).
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "bb/tween.hpp"

namespace bb {

struct ImageData {
    int w = 0, h = 0;
    std::vector<uint8_t> px;                        // RGBA, straight alpha, row major
    bool load(const std::string& fileBytes);        // png / jpg; false if not decodable (bytes may come from the network)
    std::string encodePng() const;                  // "" on failure
};

class Image {
public:
    ~Image();
    int width() const { return w_; }
    int height() const { return h_; }
    unsigned texture() const { return tex_; }       // GL texture name (usable as ImTextureID)
    void setNearest();                              // setFilter("nearest","nearest")

    int w_ = 0, h_ = 0;
    unsigned tex_ = 0;
};
using ImagePtr = std::shared_ptr<Image>;

// A TrueType font at a pixel size, metrics like LOVE 11.4 (FreeType, integer advances + kerning).
class Font {
public:
    ~Font();
    double getWidth(const std::string& utf8);  // widest line
    double getHeight() const;
    double getBaseline() const;

    struct Impl;
    std::unique_ptr<Impl> impl_;
};

namespace gfx {

// Both are cached and live until exit, so the returned pointers stay valid. path is relative (see bb::fs::resolve).
Font* font(const std::string& path, int size);
ImagePtr image(const std::string& path);                        // linear filtering
ImagePtr newImage(const ImageData& data, bool mipmaps = false);  // linear (mipmapped) filtering

void setColor(double r, double g, double b, double a = 1);
void setColor(const Rgba& c);
void setColor(const Col& c);
void setFont(Font* f);
void rectangle(double x, double y, double w, double h);  // "fill"
void setScissor(double x, double y, double w, double h);
void setScissor();                                       // off
void print(const std::string& utf8, double x, double y, double sx = 1, double sy = 1);  // handles "\n"
void printf(const std::string& utf8, double x, double y, double limit, const char* align);  // "left" / "center" / "right", word wrap
void draw(const ImagePtr& img, double x = 0, double y = 0, double r = 0, double s = 1);     // s scales both axes
void draw(const ImagePtr& img, double x, double y, double r, double sx, double sy);
// A rectangle fading from `top` to `bottom` (the 1x1 gradient mesh of Election24), tinted by the current colour.
void gradient(double x, double y, double w, double h, const Rgba& top, const Rgba& bottom);

// The role of lib/push: draw into a transparent off-screen picture of w x h, then put it on the window, scaled,
// centred and composited as push does. beginCanvas is false if the driver has no framebuffer objects.
bool beginCanvas(int w, int h);
void endCanvas(int windowW, int windowH);
void clear(double r, double g, double b, double a);  // whole window
// Set up projection for a window of w x h pixels; called by bb::run every frame.
void beginFrame(int w, int h);

}  // namespace gfx
}  // namespace bb
