// Window, main loop, clock, files, sound and video: the rest of what LOVE 11.4 provided.
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00  // Windows 10: SetCurrentProcessExplicitAppUserModelID and friends
#endif
#ifndef NTDDI_VERSION
#define NTDDI_VERSION 0x0A000000
#endif
#include "bb/platform.hpp"

#include "bb/gfx.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shobjidl.h>
#include <io.h>

#include <SDL_image.h>
#include <SDL_mixer.h>
#include <SDL_opengl.h>
#include <SDL_syswm.h>
#include <SDL_ttf.h>
#include <theora/theoradec.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <exception>
#include <thread>
#include <vector>

namespace bb {
namespace {

SDL_Window* gWindow = nullptr;
SDL_GLContext gContext = nullptr;
std::string gIdentity;

std::wstring widen(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    if (n) MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

// UTF-8, with forward slashes
std::string narrowPath(const wchar_t* w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (n <= 1) return "";
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr);
    s.resize(n - 1);
    std::replace(s.begin(), s.end(), '\\', '/');
    return s;
}

// LOVE shows its error screen when a callback raises; here the operation is dropped and the program goes on.
template <class F>
void guarded(F&& f) {
    try {
        f();
    } catch (const std::exception& e) {
        SDL_Log("error ignored: %s", e.what());
    }
}

// Windows runs its own message loop while the window is dragged or resized: a timer keeps the frames coming.
std::function<void()>* gModalFrame = nullptr;

void CALLBACK modalTimer(HWND, UINT, UINT_PTR, DWORD) {
    GUITHREADINFO info{};
    info.cbSize = sizeof(info);
    if (gModalFrame && GetGUIThreadInfo(GetCurrentThreadId(), &info) && (info.flags & GUI_INMOVESIZE))
        (*gModalFrame)();
}

}  // namespace

// ------------------------------------------------------------------------------------------------ window

bool init(const AppConfig& config) {
    gIdentity = config.identity;
    if (config.appId) SetCurrentProcessExplicitAppUserModelID(config.appId);

    SDL_SetMainReady();
    // no DPI awareness, as love.exe: on a scaled display Windows stretches the window to the same size as before
    SDL_SetHint(SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS, "0");
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");  // as LOVE: the click that focuses the window counts
    if (SDL_Init(SDL_INIT_VIDEO) != 0) return false;

    Uint32 flags = SDL_WINDOW_OPENGL | (config.resizable ? SDL_WINDOW_RESIZABLE : 0);
    gWindow = SDL_CreateWindow(config.title.c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, config.width,
                               config.height, flags);
    if (!gWindow) return false;
    gContext = SDL_GL_CreateContext(gWindow);
    if (!gContext) return false;
    SDL_GL_SetSwapInterval(1);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    SDL_GL_SwapWindow(gWindow);

    if (TTF_Init() != 0) return false;
    IMG_Init(IMG_INIT_PNG | IMG_INIT_JPG);
    // no audio device is not fatal: sounds just fail to load
    if (Mix_OpenAudio(44100, AUDIO_S16SYS, 2, 1024) == 0) Mix_AllocateChannels(32);
    return true;
}

SDL_Window* window() { return gWindow; }
SDL_GLContext glContext() { return gContext; }

void setWindowIcon(const std::string& path) {
    auto data = fs::read(path);
    if (!gWindow || !data || data->empty()) return;
    SDL_Surface* icon = IMG_Load_RW(SDL_RWFromConstMem(data->data(), (int)data->size()), 1);
    if (!icon) return;
    SDL_SetWindowIcon(gWindow, icon);
    SDL_FreeSurface(icon);
}

void setWindowSize(int w, int h, bool resizable) {
    if (!gWindow) return;
    SDL_RestoreWindow(gWindow);
    SDL_SetWindowResizable(gWindow, resizable ? SDL_TRUE : SDL_FALSE);
    SDL_SetWindowSize(gWindow, w, h);
    int display = std::max(0, SDL_GetWindowDisplayIndex(gWindow));
    SDL_SetWindowPosition(gWindow, SDL_WINDOWPOS_CENTERED_DISPLAY(display), SDL_WINDOWPOS_CENTERED_DISPLAY(display));
}

void errorBox(const std::string& title, const std::string& message) {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title.c_str(), message.c_str(), gWindow);
}

// ------------------------------------------------------------------------------------------------ main loop

void run(const Loop& loop) {
    if (!gWindow) return;
    double last = getTime();
    int width = 1, height = 1;
    bool inFrame = false;

    auto event = [&](const SDL_Event& e) {
        if (loop.event) guarded([&] { loop.event(e); });
    };
    auto frame = [&] {
        inFrame = true;
        double now = getTime();
        double dt = now - last;
        last = now;
        if (loop.update) guarded([&] { loop.update(dt); });

        int w = 0, h = 0;
        SDL_GL_GetDrawableSize(gWindow, &w, &h);
        if (w > 0 && h > 0) width = w, height = h;  // 0x0 while minimised: keep the old size, as LOVE does
        gfx::clear(loop.clearR, loop.clearG, loop.clearB, loop.clearA);
        gfx::beginFrame(width, height);
        if (loop.draw) guarded([&] { loop.draw(); });
        SDL_GL_SwapWindow(gWindow);
        inFrame = false;
    };

    std::function<void()> modalFrame = [&] {
        if (inFrame) return;  // a message box opened by update/draw is being dragged
        SDL_Event e;
        while (SDL_PeepEvents(&e, 1, SDL_GETEVENT, SDL_WINDOWEVENT, SDL_WINDOWEVENT) > 0) event(e);
        frame();
    };
    SDL_SysWMinfo wm;
    SDL_VERSION(&wm.version);
    HWND hwnd = SDL_GetWindowWMInfo(gWindow, &wm) ? wm.info.win.window : nullptr;
    const UINT_PTR timerId = 0xBB;
    gModalFrame = &modalFrame;
    if (hwnd) SetTimer(hwnd, timerId, 10, modalTimer);

    for (bool running = true; running;) {
        SDL_Event e;
        while (running && SDL_PollEvent(&e)) {
            event(e);
            if (e.type == SDL_QUIT) running = false;
        }
        if (!running) break;
        frame();
        SDL_Delay(1);  // love.timer.sleep(0.001)
    }

    if (hwnd) KillTimer(hwnd, timerId);
    gModalFrame = nullptr;
}

// ------------------------------------------------------------------------------------------------ clock

double getTime() {
    static const double frequency = (double)SDL_GetPerformanceFrequency();
    return (double)SDL_GetPerformanceCounter() / frequency;
}

std::string dateHM(double offsetSeconds) {
    double t = (double)std::time(nullptr) + offsetSeconds;
    if (!(t >= 0 && t < 32503680000.0)) return "";  // also NaN: the offset comes from the network
    time_t when = (time_t)t;
    struct tm local;
    if (localtime_s(&local, &when) != 0) return "";
    char out[16];
    std::strftime(out, sizeof(out), "%H:%M", &local);
    return out;
}

// ------------------------------------------------------------------------------------------------ files

namespace fs {
namespace {

// %APPDATA%\LOVE\<identity>\ without creating it
std::string savePath() {
    DWORD n = GetEnvironmentVariableW(L"APPDATA", nullptr, 0);
    if (!n) return "";
    std::wstring appData(n, L'\0');
    appData.resize(GetEnvironmentVariableW(L"APPDATA", &appData[0], n));
    if (appData.empty()) return "";
    return narrowPath(appData.c_str()) + "/LOVE/" + gIdentity + "/";
}

// The rules of love.filesystem (PhysFS): no ".", "..", "\" or ":"; extra slashes are dropped.
bool clean(const std::string& path, std::string& out) {
    if (path.find_first_of(std::string("\\:\0", 3)) != std::string::npos) return false;
    out.clear();
    for (size_t i = 0; i < path.size();) {
        size_t j = path.find('/', i);
        if (j == std::string::npos) j = path.size();
        std::string part = path.substr(i, j - i);
        i = j + 1;
        if (part.empty()) continue;
        if (part.find_first_not_of(". ") == std::string::npos) return false;  // Windows reads ".. " as ".."
        if (!out.empty()) out += '/';
        out += part;
    }
    return true;
}

std::string find(const std::string& path, bool filesOnly) {
    std::string relative;
    if (!clean(path, relative)) return "";
    for (const std::string& root : {savePath(), sourceDir()}) {
        if (root.empty()) continue;
        std::string full = root + relative;
        DWORD attributes = GetFileAttributesW(widen(full).c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) continue;
        if (filesOnly && (attributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        return full;
    }
    return "";
}

}  // namespace

std::string sourceDir() {
    static const std::string dir = [] {
        std::wstring exe(32768, L'\0');
        exe.resize(GetModuleFileNameW(nullptr, &exe[0], (DWORD)exe.size()));
        std::string path = narrowPath(exe.c_str());
        return path.substr(0, path.rfind('/') + 1);
    }();
    return dir;
}

std::string saveDir() {
    std::string path = savePath();
    std::wstring w = widen(path);
    for (size_t i = w.find(L'/', 3); i != std::wstring::npos; i = w.find(L'/', i + 1))
        CreateDirectoryW(w.substr(0, i).c_str(), nullptr);
    return path;
}

std::string resolve(const std::string& path) { return find(path, true); }

bool exists(const std::string& path) { return !find(path, false).empty(); }

std::optional<std::string> readAbsolute(const std::string& utf8Path) {
    if (utf8Path.find('\0') != std::string::npos) return std::nullopt;
    FILE* f = _wfopen(widen(utf8Path).c_str(), L"rb");
    if (!f) return std::nullopt;
    std::optional<std::string> data{std::in_place};
    try {
        char buffer[65536];
        size_t n;
        while ((n = std::fread(buffer, 1, sizeof(buffer), f)) > 0) data->append(buffer, n);
        if (std::ferror(f)) data.reset();
    } catch (const std::exception&) {  // out of memory on a huge file
        data.reset();
    }
    std::fclose(f);
    return data;
}

std::optional<std::string> read(const std::string& path) {
    std::string full = resolve(path);
    if (full.empty()) return std::nullopt;
    return readAbsolute(full);
}

bool write(const std::string& path, const std::string& data) {
    std::string relative;
    if (!clean(path, relative) || relative.empty()) return false;
    std::string dir = saveDir();
    if (dir.empty()) return false;
    // written aside and renamed over: a crash half way leaves the old file
    std::wstring target = widen(dir + relative), temp = target + L".tmp";
    FILE* f = _wfopen(temp.c_str(), L"wb");
    if (!f) return false;
    bool ok = std::fwrite(data.data(), 1, data.size(), f) == data.size();
    ok = std::fflush(f) == 0 && ok;
    ok = _commit(_fileno(f)) == 0 && ok;
    ok = std::fclose(f) == 0 && ok;
    if (ok && MoveFileExW(temp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    DeleteFileW(temp.c_str());
    return false;
}

}  // namespace fs

// ------------------------------------------------------------------------------------------------ sound

// A love "static" source: one decoded chunk, on a mixer channel while playing or paused.
struct Sound::Impl {
    Mix_Chunk* chunk = nullptr;
    int channel = -1;
    bool paused = false;

    // false once the sound ended (the channel may since belong to another one)
    bool active() const { return channel >= 0 && Mix_Playing(channel) && Mix_GetChunk(channel) == chunk; }
};

namespace {
// a whole audio file held in memory; nullptr if the mixer cannot decode it
std::shared_ptr<Sound> decodeSound(const std::string& data) {
    if (data.empty() || data.size() > 0x7fffffff) return nullptr;
    Mix_Chunk* chunk = Mix_LoadWAV_RW(SDL_RWFromConstMem(data.data(), (int)data.size()), 1);
    if (!chunk) return nullptr;
    auto sound = std::make_shared<Sound>();
    sound->impl_ = std::make_unique<Sound::Impl>();
    sound->impl_->chunk = chunk;
    return sound;
}
}  // namespace

std::shared_ptr<Sound> Sound::load(const std::string& path) {
    auto data = fs::read(path);
    return data ? decodeSound(*data) : nullptr;
}

Sound::~Sound() {
    if (!impl_) return;
    stop();
    Mix_FreeChunk(impl_->chunk);
}

void Sound::play() {
    if (impl_->active()) {
        if (impl_->paused) Mix_Resume(impl_->channel);
    } else {
        impl_->channel = Mix_PlayChannel(-1, impl_->chunk, 0);
    }
    impl_->paused = false;
}

void Sound::pause() {
    if (!impl_->active()) return;
    Mix_Pause(impl_->channel);
    impl_->paused = true;
}

void Sound::stop() {
    if (impl_->active()) Mix_HaltChannel(impl_->channel);
    impl_->channel = -1;
    impl_->paused = false;
}

void Sound::setVolume(double v) {
    if (std::isnan(v)) return;
    Mix_VolumeChunk(impl_->chunk, (int)std::lround(std::clamp(v, 0.0, 1.0) * MIX_MAX_VOLUME));
}

void Sound::rewind() {
    if (!impl_->active()) return;  // stopped: already at the start
    if (impl_->paused)
        stop();  // the next play() starts from 0
    else
        impl_->channel = Mix_PlayChannel(impl_->channel, impl_->chunk, 0);
}

// ------------------------------------------------------------------------------------------------ video

struct Video::Impl {
    FILE* file = nullptr;
    ogg_sync_state sync;
    ogg_stream_state stream;
    bool hasStream = false;
    th_info info;
    th_comment comment;
    th_setup_info* setup = nullptr;
    th_dec_ctx* decoder = nullptr;
    ImageData picture;
    ImagePtr image;
    bool playing = false;
    double position = 0, startedAt = 0;  // position = seconds played before the last play()
    double frameEnd = 0;                 // when the decoded frame is shown
    bool decoded = false, ended = false;
    std::shared_ptr<Sound> track;  // the clip's own audio, if it has one

    Impl() {
        ogg_sync_init(&sync);
        th_info_init(&info);
        th_comment_init(&comment);
    }
    ~Impl() {
        if (decoder) th_decode_free(decoder);
        if (setup) th_setup_free(setup);
        th_comment_clear(&comment);
        th_info_clear(&info);
        if (hasStream) ogg_stream_clear(&stream);
        ogg_sync_clear(&sync);
        if (file) std::fclose(file);
    }

    bool nextPage(ogg_page& page) {
        for (;;) {
            int got = ogg_sync_pageout(&sync, &page);
            if (got == 1) return true;
            if (got < 0) continue;  // skipped some junk
            char* buffer = ogg_sync_buffer(&sync, 65536);
            if (!buffer) return false;
            size_t n = std::fread(buffer, 1, 65536, file);
            if (n == 0) return false;
            ogg_sync_wrote(&sync, (long)n);
        }
    }

    // the pages of the first Vorbis stream, which on their own are a complete .ogg file ("" if there is none)
    std::string vorbisPages() {
        std::string out;
        bool found = false;
        int serial = 0;
        ogg_page page;
        while (out.size() < (256u << 20) && nextPage(page)) {
            if (ogg_page_bos(&page)) {
                if (!found && page.body_len >= 7 && std::memcmp(page.body, "\x01vorbis", 7) == 0)
                    found = true, serial = ogg_page_serialno(&page);
            } else if (!found) {
                break;  // every stream announces itself before the first other page
            }
            if (found && ogg_page_serialno(&page) == serial) {
                out.append(reinterpret_cast<const char*>(page.header), page.header_len);
                out.append(reinterpret_cast<const char*>(page.body), page.body_len);
            }
        }
        return out;
    }

    // the next theora packet, left in the stream
    bool peekPacket(ogg_packet& packet) {
        for (;;) {
            int got = ogg_stream_packetpeek(&stream, &packet);
            if (got == 1) return true;
            if (got < 0) continue;  // a hole in the data
            ogg_page page;
            if (!nextPage(page)) return false;
            ogg_stream_pagein(&stream, &page);  // refuses pages of other streams
        }
    }

    bool open() {
        // the first pages announce the streams: keep the theora one
        ogg_page page;
        while (nextPage(page)) {
            if (!ogg_page_bos(&page)) {
                if (hasStream) ogg_stream_pagein(&stream, &page);
                break;
            }
            if (hasStream) continue;
            ogg_stream_state candidate;
            if (ogg_stream_init(&candidate, ogg_page_serialno(&page)) != 0) return false;
            ogg_packet packet;
            ogg_stream_pagein(&candidate, &page);
            if (ogg_stream_packetpeek(&candidate, &packet) == 1 &&
                th_decode_headerin(&info, &comment, &setup, &packet) > 0) {
                ogg_stream_packetout(&candidate, &packet);
                stream = candidate;
                hasStream = true;
            } else {
                ogg_stream_clear(&candidate);
            }
        }
        if (!hasStream) return false;

        // the other headers; 0 means the first picture, which stays in the stream
        ogg_packet packet;
        while (peekPacket(packet)) {
            int got = th_decode_headerin(&info, &comment, &setup, &packet);
            if (got < 0) return false;
            if (got == 0) break;
            ogg_stream_packetout(&stream, &packet);
        }

        const ogg_uint32_t limit = 8192;
        if (!info.pic_width || !info.pic_height || info.frame_width > limit || info.frame_height > limit) return false;
        decoder = th_decode_alloc(&info, setup);
        if (!decoder) return false;

        // black until played, as a love Video
        picture.w = (int)info.pic_width;
        picture.h = (int)info.pic_height;
        picture.px.assign((size_t)picture.w * picture.h * 4, 0);
        for (size_t i = 3; i < picture.px.size(); i += 4) picture.px[i] = 255;
        image = gfx::newImage(picture);
        return image != nullptr;
    }

    // BT.601 studio range, the matrix of LOVE's video shader
    void convert() {
        th_ycbcr_buffer yuv;
        if (th_decode_ycbcr_out(decoder, yuv) != 0) return;
        const int hshift = !(info.pixel_fmt & 1), vshift = !(info.pixel_fmt & 2);
        auto clamp8 = [](int v) { return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); };
        const int cw = std::max(1, picture.w >> hshift), ch = std::max(1, picture.h >> vshift);
        const int cx0 = (int)info.pic_x >> hshift, cy0 = (int)info.pic_y >> vshift;
        std::vector<int> xat(picture.w);  // chroma x of each column, 24.8
        for (int col = 0; col < picture.w; ++col)
            xat[col] = (int)(std::clamp((col + 0.5f) * cw / picture.w - 0.5f, 0.0f, cw - 1.0f) * 256 + 0.5f);
        auto rows = [&](int from, int to) {
            uint8_t* out = picture.px.data() + (size_t)from * picture.w * 4;  // BGRA, the order the driver keeps
            // LOVE: chroma planes of floor(picture / 2), linearly filtered over the picture
            std::vector<int> u(cw + 1), v(cw + 1);  // this row's chroma, blended vertically, x256
            for (int row = from; row < to; ++row) {
                const unsigned char* luma = yuv[0].data + (ptrdiff_t)((int)info.pic_y + row) * yuv[0].stride + info.pic_x;
                const float fy = std::clamp((row + 0.5f) * ch / picture.h - 0.5f, 0.0f, ch - 1.0f);
                const int y0 = (int)fy, y1 = std::min(y0 + 1, ch - 1), wy = (int)((fy - y0) * 256 + 0.5f);
                auto blend = [&](const th_img_plane& p, std::vector<int>& line) {
                    const unsigned char* a = p.data + (ptrdiff_t)(cy0 + y0) * p.stride + cx0;
                    const unsigned char* b = p.data + (ptrdiff_t)(cy0 + y1) * p.stride + cx0;
                    for (int i = 0; i < cw; ++i) line[i] = a[i] * (256 - wy) + b[i] * wy - (128 << 8);
                    line[cw] = line[cw - 1];
                };
                blend(yuv[1], u);
                blend(yuv[2], v);
                for (int col = 0; col < picture.w; ++col, out += 4) {
                    const int x = xat[col] >> 8, w = xat[col] & 255;
                    const int cb = (u[x] * (256 - w) + u[x + 1] * w) >> 10, cr = (v[x] * (256 - w) + v[x + 1] * w) >> 10;  // x64
                    const int l = (luma[col] - 16) * 76309 + 32768;
                    out[0] = clamp8((l + ((132252 * cb) >> 6)) >> 16);
                    out[1] = clamp8((l - ((25625 * cb + 53281 * cr) >> 6)) >> 16);
                    out[2] = clamp8((l + ((104595 * cr) >> 6)) >> 16);
                }
            }
        };
        // a 1080p frame is too much for one core between two vsyncs
        const int band = picture.h / 4;
        std::thread helpers[3];
        for (int i = 0; i < 3; ++i) helpers[i] = std::thread(rows, i * band, (i + 1) * band);
        rows(3 * band, picture.h);
        for (auto& helper : helpers) helper.join();
    }

    void show() {
        GLint bound = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
        glBindTexture(GL_TEXTURE_2D, image->texture());
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, picture.w, picture.h, GL_BGRA, GL_UNSIGNED_BYTE, picture.px.data());
        glBindTexture(GL_TEXTURE_2D, (GLuint)bound);
    }

    // decodes the next frame that differs from the current one; false at the end of the stream
    bool decodeNext(ogg_int64_t& granule) {
        ogg_packet packet;
        while (peekPacket(packet)) {
            granule = -1;
            int got = th_decode_packetin(decoder, &packet, &granule);
            ogg_stream_packetout(&stream, &packet);
            if (got == 0) return true;
        }
        return false;
    }

    // as LOVE: a frame is shown when its time ends, and only once the next one could be read
    void advance(double time) {
        ogg_int64_t granule = -1;
        if (!decoded) ended = !decodeNext(granule), decoded = true;
        while (!ended && time >= frameEnd) {
            convert();
            if (!decodeNext(granule)) {
                ended = true;
                break;
            }
            show();
            frameEnd = th_granule_time(decoder, granule);
        }
    }
};

std::shared_ptr<Video> Video::open(const std::string& path) {
    std::string full = fs::resolve(path);
    if (full.empty()) return nullptr;
    auto impl = std::make_unique<Impl>();
    impl->file = _wfopen(widen(full).c_str(), L"rb");  // streamed: the clips can be large
    if (!impl->file || !impl->open()) return nullptr;
    // love.graphics.newVideo also plays the clip's own Vorbis track, at full volume
    Impl reader;
    reader.file = _wfopen(widen(full).c_str(), L"rb");
    if (reader.file) impl->track = decodeSound(reader.vorbisPages());
    auto video = std::make_shared<Video>();
    video->impl_ = std::move(impl);
    return video;
}

Video::~Video() = default;

void Video::play() {
    if (impl_->playing) return;
    impl_->startedAt = getTime();
    impl_->playing = true;
    if (impl_->track) impl_->track->play();
}

void Video::pause() {
    if (!impl_->playing) return;
    impl_->position += getTime() - impl_->startedAt;
    impl_->playing = false;
    if (impl_->track) impl_->track->pause();
}

void Video::draw(double x, double y) {
    double now = impl_->position + (impl_->playing ? getTime() - impl_->startedAt : 0);
    if (impl_->playing || now > 0) impl_->advance(now);
    gfx::draw(impl_->image, x, y);
}

}  // namespace bb
