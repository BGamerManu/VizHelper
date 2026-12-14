// love.graphics / love.image on SDL2 + OpenGL fixed function, behaving like LOVE 11.4 (Font.cpp, TrueTypeRasterizer.cpp).
#include "bb/gfx.hpp"
#include "bb/platform.hpp"

#include <SDL.h>
#include <SDL_image.h>
#include <SDL_opengl.h>
#include <SDL_ttf.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <new>
#include <unordered_map>

namespace bb {

namespace {

struct Glyph {
    int advance = 0;
    bool built = false;  // texture made on first draw: measuring needs no GL
    GLuint tex = 0;
    int w = 0, h = 0, ox = 0, oy = 0;  // bitmap size and position from (pen, baseline)
};

}  // namespace

struct Font::Impl {
    TTF_Font* ttf = nullptr;
    void* data = nullptr;  // file bytes, read by FreeType as long as the font lives
    double height = 0, baseline = 0;
    std::unordered_map<uint32_t, Glyph> glyphs;

    Glyph& glyph(uint32_t cp) {
        auto it = glyphs.find(cp);
        if (it != glyphs.end()) return it->second;
        Glyph g;
        // LOVE draws a tab as four spaces when the font has no tab glyph
        bool tab = cp == '\t' && !TTF_GlyphIsProvided32(ttf, cp);
        int adv = 0;
        if (TTF_GlyphMetrics32(ttf, tab ? ' ' : cp, nullptr, nullptr, nullptr, nullptr, &adv) == 0)
            g.advance = tab ? adv * 4 : adv;
        if (tab) g.built = true;
        return glyphs.emplace(cp, g).first->second;
    }
    int kerning(uint32_t left, uint32_t right) {  // the legacy "kern" table only, as LOVE
        // -1 also means "error" to SDL_ttf, but that cannot happen for glyphs of an open font
        return left ? TTF_GetFontKerningSizeGlyphs32(ttf, left, right) : 0;
    }
    void build(uint32_t cp, Glyph& g);
};

namespace {

// ------------------------------------------------------------------------------------------------- state
double gColor[4] = {1, 1, 1, 1};
Font* gFont = nullptr;
int gWinW = 0, gWinH = 0;
bool gScissorOn = false;
int gScissor[4] = {0, 0, 0, 0};  // game coordinates

// UTF-8 to code points; false where LOVE would raise "UTF-8 decoding error"
bool decode(const std::string& s, std::u32string& out) {
    static const uint32_t least[] = {0, 0x80, 0x800, 0x10000};
    for (size_t i = 0; i < s.size();) {
        unsigned char c = s[i++];
        uint32_t cp;
        int n;
        if (c < 0x80) cp = c, n = 0;
        else if ((c >> 5) == 6) cp = c & 31, n = 1;
        else if ((c >> 4) == 14) cp = c & 15, n = 2;
        else if ((c >> 3) == 30) cp = c & 7, n = 3;
        else return false;
        for (int k = 0; k < n; k++) {
            if (i >= s.size() || (static_cast<unsigned char>(s[i]) >> 6) != 2) return false;
            cp = (cp << 6) | (s[i++] & 63);
        }
        if (cp < least[n] || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
        out.push_back(cp);
    }
    return true;
}

// ------------------------------------------------------------------------------------------------- font metrics
// LOVE reads FreeType's face->size->metrics, which SDL_ttf does not expose (it rounds differently), so they are
// recomputed here from the font's tables the way FreeType does it.
uint32_t be16(const uint8_t* p) { return (p[0] << 8) | p[1]; }
uint32_t be32(const uint8_t* p) { return (be16(p) << 16) | be16(p + 2); }

const uint8_t* table(const uint8_t* d, size_t n, const char* tag, size_t need) {
    if (n < 12) return nullptr;
    size_t count = be16(d + 4);
    for (size_t i = 0; i < count && 12 + 16 * (i + 1) <= n; i++) {
        const uint8_t* r = d + 12 + 16 * i;
        if (std::memcmp(r, tag, 4) != 0) continue;
        size_t off = be32(r + 8);
        return off <= n && need <= n - off ? d + off : nullptr;
    }
    return nullptr;
}

bool loveMetrics(const uint8_t* d, size_t n, int size, double& height, double& baseline) {
    const uint8_t* head = table(d, n, "head", 20);
    const uint8_t* hhea = table(d, n, "hhea", 10);
    if (!head || !hhea) return false;
    int64_t upem = be16(head + 18);
    int asc = static_cast<int16_t>(be16(hhea + 4)), desc = static_cast<int16_t>(be16(hhea + 6));
    int gap = static_cast<int16_t>(be16(hhea + 8));
    if (upem == 0 || (asc == 0 && desc == 0)) return false;
    int64_t scale = ((static_cast<int64_t>(size) * 64 << 16) + upem / 2) / upem;  // FT_DivFix
    auto mul = [scale](int64_t a) {                                                // FT_MulFix
        int64_t v = (std::llabs(a) * scale + 0x8000) >> 16;
        return a < 0 ? -v : v;
    };
    baseline = static_cast<double>((mul(asc) + 63) >> 6);  // ascender rounded up, line height to nearest
    height = static_cast<double>((mul(asc - desc + gap) + 32) >> 6);
    return true;
}

// ------------------------------------------------------------------------------------------------- textures
GLuint makeTexture(int w, int h, GLint format, const void* pixels, bool mipmaps) {
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, mipmaps ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    if (mipmaps) glTexParameteri(GL_TEXTURE_2D, GL_GENERATE_MIPMAP, GL_TRUE);
    glTexImage2D(GL_TEXTURE_2D, 0, format, w, h, 0, format, GL_UNSIGNED_BYTE, pixels);
    return tex;
}

void texturedQuad(GLuint tex, double x, double y, double w, double h) {
    glBindTexture(GL_TEXTURE_2D, tex);
    glBegin(GL_QUADS);
    glTexCoord2d(0, 0), glVertex2d(x, y);
    glTexCoord2d(1, 0), glVertex2d(x + w, y);
    glTexCoord2d(1, 1), glVertex2d(x + w, y + h);
    glTexCoord2d(0, 1), glVertex2d(x, y + h);
    glEnd();
}

// Font::generateVertices: glyphs from (ox, oy), the top left of the text
void emit(Font::Impl& f, const std::u32string& text, double ox, double oy) {
    double dx = ox, dy = oy;
    uint32_t prev = 0;
    glEnable(GL_TEXTURE_2D);
    for (uint32_t cp : text) {
        if (cp == '\n') {
            dy += std::floor(f.height + 0.5);
            dx = ox;
            prev = 0;
            continue;
        }
        if (cp == '\r') continue;
        Glyph& g = f.glyph(cp);
        if (!g.built) f.build(cp, g);
        dx += f.kerning(prev, cp);
        if (g.tex) texturedQuad(g.tex, dx + g.ox - 1, dy + f.baseline + g.oy - 1, g.w + 2, g.h + 2);
        dx += g.advance;
        prev = cp;
    }
    glDisable(GL_TEXTURE_2D);
}

// Font::getWrap
void wrapText(Font::Impl& f, const std::u32string& text, double limit, std::vector<std::u32string>& lines,
              std::vector<double>& widths) {
    double width = 0, widthBeforeLastSpace = 0, widthOfTrailingSpace = 0;
    uint32_t prev = 0;
    long long lastSpace = -1;
    std::u32string line;
    size_t i = 0;
    while (i < text.size()) {
        uint32_t c = text[i];
        if (c == '\n') {
            lines.push_back(line);
            widths.push_back(width - widthOfTrailingSpace);  // trailing spaces are not measured
            width = widthBeforeLastSpace = widthOfTrailingSpace = 0;
            prev = 0;
            lastSpace = -1;
            line.clear();
            i++;
            continue;
        }
        if (c == '\r') {
            i++;
            continue;
        }
        double charWidth = f.glyph(c).advance + f.kerning(prev, c);
        double newWidth = width + charWidth;
        if (c != ' ' && newWidth > limit) {
            if (line.empty()) {
                i++;  // a first character wider than the limit is dropped
            } else if (lastSpace != -1) {
                while (!line.empty() && line.back() != ' ') line.pop_back();
                width = widthBeforeLastSpace;
                i = static_cast<size_t>(lastSpace) + 1;  // the next line starts after the space
            }
            lines.push_back(line);
            widths.push_back(width);
            prev = 0;
            width = widthBeforeLastSpace = widthOfTrailingSpace = 0;
            line.clear();
            lastSpace = -1;
            continue;
        }
        if (prev != ' ' && c == ' ') widthBeforeLastSpace = width;
        width = newWidth;
        prev = c;
        line.push_back(c);
        if (c == ' ') {
            lastSpace = static_cast<long long>(i);
            widthOfTrailingSpace += charWidth;
        } else {
            widthOfTrailingSpace = 0;
        }
        i++;
    }
    lines.push_back(line);
    widths.push_back(width - widthOfTrailingSpace);
}

// ------------------------------------------------------------------------------------------------- transform
void applyScissor() {
    if (!gScissorOn) {
        glDisable(GL_SCISSOR_TEST);
        return;
    }
    const double x0 = gScissor[0], y0 = gScissor[1];
    const double x1 = x0 + gScissor[2], y1 = y0 + gScissor[3];
    auto px = [](double v) { return static_cast<int>(std::lround(std::max(-1e6, std::min(1e6, v)))); };
    glEnable(GL_SCISSOR_TEST);
    glScissor(px(x0), gWinH - px(y1), std::max(0, px(x1) - px(x0)), std::max(0, px(y1) - px(y0)));
}

void applyTransform() {
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
}

ImagePtr emptyImage() { return std::make_shared<Image>(); }

}  // namespace

// The bitmap comes from SDL_ttf as a surface as tall as the font with the baseline at its ascent (moved down or right
// when the glyph sticks out above or to the left).
void Font::Impl::build(uint32_t cp, Glyph& g) {
    g.built = true;
    int minx = 0, maxy = 0;
    if (TTF_GlyphMetrics32(ttf, cp, &minx, nullptr, nullptr, &maxy, nullptr) != 0) return;
    SDL_Surface* raw = TTF_RenderGlyph32_Blended(ttf, cp, SDL_Color{255, 255, 255, 255});
    if (!raw) return;
    SDL_Surface* s = SDL_ConvertSurfaceFormat(raw, SDL_PIXELFORMAT_RGBA32, 0);
    SDL_FreeSurface(raw);
    if (!s) return;
    g.w = s->w;
    g.h = s->h;
    g.ox = std::min(0, minx);
    g.oy = -std::max(TTF_FontAscent(ttf), maxy);
    // 1 px transparent border, as LOVE's glyph atlas, so that scaled text has smooth edges
    std::vector<uint8_t> a(static_cast<size_t>(g.w + 2) * (g.h + 2), 0);
    for (int y = 0; y < g.h; y++) {
        const uint8_t* row = static_cast<const uint8_t*>(s->pixels) + static_cast<size_t>(y) * s->pitch;
        for (int x = 0; x < g.w; x++) a[static_cast<size_t>(y + 1) * (g.w + 2) + x + 1] = row[x * 4 + 3];
    }
    SDL_FreeSurface(s);
    g.tex = makeTexture(g.w + 2, g.h + 2, GL_ALPHA, a.data(), false);
}

// ------------------------------------------------------------------------------------------------- ImageData, Image
bool ImageData::load(const std::string& fileBytes) {
    if (fileBytes.empty() || fileBytes.size() > INT_MAX) return false;
    SDL_RWops* rw = SDL_RWFromConstMem(fileBytes.data(), static_cast<int>(fileBytes.size()));
    if (!rw) return false;
    SDL_Surface* raw = IMG_isPNG(rw) || IMG_isJPG(rw) ? IMG_Load_RW(rw, 0) : nullptr;
    SDL_RWclose(rw);
    if (!raw) return false;
    SDL_Surface* s = SDL_ConvertSurfaceFormat(raw, SDL_PIXELFORMAT_RGBA32, 0);
    SDL_FreeSurface(raw);
    if (!s) return false;
    bool ok = s->w > 0 && s->h > 0;
    try {
        if (ok) {
            size_t row = static_cast<size_t>(s->w) * 4;
            std::vector<uint8_t> out(row * s->h);
            for (int y = 0; y < s->h; y++)
                std::memcpy(&out[row * y], static_cast<const uint8_t*>(s->pixels) + static_cast<size_t>(y) * s->pitch, row);
            px.swap(out);
            w = s->w;
            h = s->h;
        }
    } catch (const std::bad_alloc&) {
        ok = false;
    }
    SDL_FreeSurface(s);
    return ok;
}

std::string ImageData::encodePng() const {
    if (w <= 0 || h <= 0 || w > 16384 || h > 16384 || px.size() < static_cast<size_t>(w) * h * 4) return "";
    std::string out;
    try {
        out.resize(static_cast<size_t>(w) * h * 5 + 65536);  // more than a PNG of this size can take
    } catch (const std::bad_alloc&) {
        return "";
    }
    SDL_Surface* s = SDL_CreateRGBSurfaceWithFormatFrom(const_cast<uint8_t*>(px.data()), w, h, 32, w * 4,
                                                        SDL_PIXELFORMAT_RGBA32);
    SDL_RWops* rw = SDL_RWFromMem(&out[0], static_cast<int>(out.size()));
    bool ok = s && rw && IMG_SavePNG_RW(s, rw, 0) == 0;
    out.resize(ok ? static_cast<size_t>(SDL_RWtell(rw)) : 0);
    if (rw) SDL_RWclose(rw);
    SDL_FreeSurface(s);
    return out;
}

Image::~Image() {
    if (tex_ && SDL_GL_GetCurrentContext()) glDeleteTextures(1, &tex_);
}

void Image::setNearest() {
    if (!tex_) return;
    glBindTexture(GL_TEXTURE_2D, tex_);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
}

// ------------------------------------------------------------------------------------------------- Font
Font::~Font() {
    // Fonts live until exit (gfx::font), so their textures and TTF handles go with the process.
}

double Font::getWidth(const std::string& utf8) {
    std::u32string text;
    if (!impl_ || !impl_->ttf || !decode(utf8, text)) return 0;
    double width = 0, widest = 0;
    uint32_t prev = 0;
    for (uint32_t cp : text) {
        if (cp == '\n') {
            widest = std::max(widest, width);
            width = 0;
            prev = 0;
            continue;
        }
        if (cp == '\r') continue;
        width += impl_->glyph(cp).advance + impl_->kerning(prev, cp);
        prev = cp;
    }
    return std::max(widest, width);
}

double Font::getHeight() const { return impl_ ? impl_->height : 0; }
double Font::getBaseline() const { return impl_ ? impl_->baseline : 0; }

namespace gfx {

namespace {
// Read a whole file found by bb::fs::resolve; SDL takes UTF-8 paths
void* load(const std::string& path, size_t& size) {
    std::string full = fs::resolve(path);
    return full.empty() ? nullptr : SDL_LoadFile(full.c_str(), &size);
}
}  // namespace

Font* font(const std::string& path, int size) {
    static auto& cache = *new std::map<std::pair<std::string, int>, Font*>();  // never destroyed
    Font*& slot = cache[{path, size}];
    if (slot) return slot;
    slot = new Font();
    slot->impl_ = std::make_unique<Font::Impl>();
    Font::Impl& f = *slot->impl_;
    if (!TTF_WasInit()) TTF_Init();
    size_t n = 0;
    f.data = size > 0 && size <= 4096 ? load(path, n) : nullptr;
    if (f.data && n <= INT_MAX) f.ttf = TTF_OpenFontRW(SDL_RWFromConstMem(f.data, static_cast<int>(n)), 1, size);
    if (!f.ttf) {
        std::fprintf(stderr, "Font not loaded: %s (%d)\n", path.c_str(), size);
    } else if (!loveMetrics(static_cast<const uint8_t*>(f.data), n, size, f.height, f.baseline)) {
        f.height = TTF_FontHeight(f.ttf);
        f.baseline = TTF_FontAscent(f.ttf);
    }
    return slot;
}

ImagePtr newImage(const ImageData& data, bool mipmaps) {
    ImagePtr img = emptyImage();
    GLint max = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max);
    if (data.w <= 0 || data.h <= 0 || data.w > max || data.h > max ||
        data.px.size() < static_cast<size_t>(data.w) * data.h * 4)
        return img;
    img->w_ = data.w;
    img->h_ = data.h;
    img->tex_ = makeTexture(data.w, data.h, GL_RGBA, data.px.data(), mipmaps);
    return img;
}

ImagePtr image(const std::string& path) {
    static auto& cache = *new std::map<std::string, ImagePtr>();
    ImagePtr& slot = cache[path];
    if (slot) return slot;
    size_t n = 0;
    void* bytes = load(path, n);
    ImageData data;
    bool ok = bytes && data.load(std::string(static_cast<const char*>(bytes), n));
    SDL_free(bytes);
    slot = ok ? newImage(data) : emptyImage();
    if (!slot->tex_) std::fprintf(stderr, "Image not loaded: %s\n", path.c_str());
    return slot;
}

void setColor(double r, double g, double b, double a) {
    gColor[0] = r, gColor[1] = g, gColor[2] = b, gColor[3] = a;
    glColor4dv(gColor);
}
void setColor(const Rgba& c) { setColor(c[0], c[1], c[2], c[3]); }
void setColor(const Col& c) {
    if (c) setColor(*c);
}

void setFont(Font* f) { gFont = f; }

void rectangle(double x, double y, double w, double h) {
    glBegin(GL_QUADS);
    glVertex2d(x, y);
    glVertex2d(x + w, y);
    glVertex2d(x + w, y + h);
    glVertex2d(x, y + h);
    glEnd();
}

void setScissor(double x, double y, double w, double h) {
    int r[4];
    const double v[4] = {x, y, w, h};
    for (int i = 0; i < 4; i++) {
        if (!std::isfinite(v[i])) return;
        r[i] = static_cast<int>(std::max(-1e9, std::min(1e9, v[i])));  // LOVE truncates to integers
    }
    if (r[2] < 0 || r[3] < 0) return;  // an error in LOVE
    std::memcpy(gScissor, r, sizeof r);
    gScissorOn = true;
    applyScissor();
}

void setScissor() {
    gScissorOn = false;
    applyScissor();
}

void print(const std::string& utf8, double x, double y, double sx, double sy) {
    std::u32string text;
    if (!gFont || !gFont->impl_ || !gFont->impl_->ttf || !decode(utf8, text)) return;
    glPushMatrix();
    glTranslated(x, y, 0);
    glScaled(sx, sy, 1);
    emit(*gFont->impl_, text, 0, 0);
    glPopMatrix();
}

void printf(const std::string& utf8, double x, double y, double limit, const char* align) {
    std::u32string text;
    if (!gFont || !gFont->impl_ || !gFont->impl_->ttf || !decode(utf8, text)) return;
    Font::Impl& f = *gFont->impl_;
    limit = std::max(limit, 0.0);
    std::vector<std::u32string> lines;
    std::vector<double> widths;
    wrapText(f, text, limit, lines, widths);
    glPushMatrix();
    glTranslated(x, y, 0);
    double ly = 0;
    for (size_t i = 0; i < lines.size(); i++) {
        double lx = 0;
        if (std::strcmp(align, "right") == 0) lx = std::floor(limit - widths[i]);
        else if (std::strcmp(align, "center") == 0) lx = std::floor((limit - widths[i]) / 2);
        emit(f, lines[i], lx, std::floor(ly));
        ly += f.height;
    }
    glPopMatrix();
}

void draw(const ImagePtr& img, double x, double y, double r, double s) { draw(img, x, y, r, s, s); }

void draw(const ImagePtr& img, double x, double y, double r, double sx, double sy) {
    if (!img || !img->tex_) return;
    glPushMatrix();
    glTranslated(x, y, 0);
    glRotated(r * (180 / 3.14159265358979323846), 0, 0, 1);
    glScaled(sx, sy, 1);
    glEnable(GL_TEXTURE_2D);
    texturedQuad(img->tex_, 0, 0, img->w_, img->h_);
    glDisable(GL_TEXTURE_2D);
    glPopMatrix();
}

void gradient(double x, double y, double w, double h, const Rgba& top, const Rgba& bottom) {
    auto colour = [](const Rgba& c) {
        glColor4d(c[0] * gColor[0], c[1] * gColor[1], c[2] * gColor[2], c[3] * gColor[3]);
    };
    glBegin(GL_QUADS);
    colour(top);
    glVertex2d(x, y);
    glVertex2d(x + w, y);
    colour(bottom);
    glVertex2d(x + w, y + h);
    glVertex2d(x, y + h);
    glEnd();
    glColor4dv(gColor);
}

namespace {
PFNGLBINDFRAMEBUFFERPROC bindFramebuffer = nullptr;
GLuint gCanvasFbo = 0, gCanvasTex = 0;
int gCanvasW = 0, gCanvasH = 0;
}  // namespace

bool beginCanvas(int w, int h) {
    if (!gCanvasFbo) {
        auto generate = reinterpret_cast<PFNGLGENFRAMEBUFFERSPROC>(SDL_GL_GetProcAddress("glGenFramebuffers"));
        auto attach = reinterpret_cast<PFNGLFRAMEBUFFERTEXTURE2DPROC>(SDL_GL_GetProcAddress("glFramebufferTexture2D"));
        auto status = reinterpret_cast<PFNGLCHECKFRAMEBUFFERSTATUSPROC>(SDL_GL_GetProcAddress("glCheckFramebufferStatus"));
        bindFramebuffer = reinterpret_cast<PFNGLBINDFRAMEBUFFERPROC>(SDL_GL_GetProcAddress("glBindFramebuffer"));
        if (!generate || !attach || !status || !bindFramebuffer) return false;
        glGenTextures(1, &gCanvasTex);
        glBindTexture(GL_TEXTURE_2D, gCanvasTex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        GLuint fbo = 0;
        generate(1, &fbo);
        bindFramebuffer(GL_FRAMEBUFFER, fbo);
        attach(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gCanvasTex, 0);
        const bool complete = status(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        bindFramebuffer(GL_FRAMEBUFFER, 0);
        if (!complete) return false;
        gCanvasFbo = fbo, gCanvasW = w, gCanvasH = h;
    }
    beginFrame(gCanvasW, gCanvasH);
    bindFramebuffer(GL_FRAMEBUFFER, gCanvasFbo);
    clear(0, 0, 0, 0);
    return true;
}

void endCanvas(int windowW, int windowH) {
    if (!gCanvasFbo) return;
    if (windowW <= 0 || windowH <= 0) {
        bindFramebuffer(GL_FRAMEBUFFER, 0);
        return;
    }
    beginFrame(windowW, windowH);
    clear(0, 0, 0, 1);
    const double s = std::min(windowW / double(gCanvasW), windowH / double(gCanvasH));
    const double w = gCanvasW * s, h = gCanvasH * s, x = (windowW - w) / 2, y = (windowH - h) / 2;
    gColor[0] = gColor[1] = gColor[2] = gColor[3] = 1;  // push:finish leaves white set
    glColor4dv(gColor);
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, gCanvasTex);
    // lib/push composites canvas -> render canvas -> screen with "alpha": over black that is colour * a * a
    const GLenum passes[2][2] = {{GL_SRC_ALPHA, GL_ZERO}, {GL_ZERO, GL_SRC_ALPHA}};
    for (const auto& pass : passes) {
        glBlendFunc(pass[0], pass[1]);
        glBegin(GL_QUADS);  // the framebuffer is bottom-up: t = 1 is the top of the picture
        glTexCoord2f(0, 1), glVertex2d(x, y);
        glTexCoord2f(1, 1), glVertex2d(x + w, y);
        glTexCoord2f(1, 0), glVertex2d(x + w, y + h);
        glTexCoord2f(0, 0), glVertex2d(x, y + h);
        glEnd();
    }
    glDisable(GL_TEXTURE_2D);
}

void clear(double r, double g, double b, double a) {
    glDisable(GL_SCISSOR_TEST);
    glClearColor(static_cast<float>(r), static_cast<float>(g), static_cast<float>(b), static_cast<float>(a));
    glClear(GL_COLOR_BUFFER_BIT);
    applyScissor();
}

void beginFrame(int w, int h) {
    if (bindFramebuffer) bindFramebuffer(GL_FRAMEBUFFER, 0);
    gWinW = w, gWinH = h;
    gScissorOn = false;
    glViewport(0, 0, w, h);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, w, h, 0, -1, 1);
    applyTransform();
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_LIGHTING);
    glDisable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    // LOVE's "alpha" blend mode: the alpha channel accumulates as coverage (matters for keying the output)
    static auto separate = reinterpret_cast<PFNGLBLENDFUNCSEPARATEPROC>(SDL_GL_GetProcAddress("glBlendFuncSeparate"));
    glEnable(GL_BLEND);
    if (separate) separate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    else glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    applyScissor();
    glColor4dv(gColor);
}

}  // namespace gfx
}  // namespace bb
