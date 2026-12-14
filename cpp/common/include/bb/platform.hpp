// Window, main loop, clock, files, sound and video: the rest of what LOVE provided.
#pragma once
#include <SDL.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace bb {

struct AppConfig {
    std::string title;
    std::string identity;  // save folder: %APPDATA%\LOVE\<identity>, the same one the Lua program uses
    int width = 1280, height = 720;
    bool resizable = false;
    const wchar_t* appId = nullptr;  // Windows taskbar AppUserModelID
};

// Window (not DPI aware, as LOVE) with an OpenGL (compatibility) context, vsync, TTF, image and audio set up. false on failure.
bool init(const AppConfig& config);
SDL_Window* window();
SDL_GLContext glContext();
void setWindowIcon(const std::string& path);
void setWindowSize(int w, int h, bool resizable);
void errorBox(const std::string& title, const std::string& message);

struct Loop {
    std::function<void(double dt)> update;
    std::function<void()> draw;                     // the frame is already cleared and gfx::beginFrame'd
    std::function<void(const SDL_Event&)> event;    // every event, SDL_QUIT included (the loop then ends)
    double clearR = 0, clearG = 0, clearB = 0, clearA = 0;
};
void run(const Loop& loop);  // returns when the window is closed

double getTime();  // seconds, monotonic, sub-millisecond
std::string dateHM(double offsetSeconds = 0);  // os.date("%H:%M", os.time() + offset)

namespace fs {
// As love.filesystem: relative paths are looked up in the save folder first, then in the program folder.
std::string sourceDir();  // folder of the exe, with trailing slash (UTF-8)
std::string saveDir();    // %APPDATA%\LOVE\<identity>\ , created on demand
std::string resolve(const std::string& path);  // full path of the file that would be read ("" if none)
bool exists(const std::string& path);          // file or folder
std::optional<std::string> read(const std::string& path);
bool write(const std::string& path, const std::string& data);  // into the save folder, atomically enough not to lose data
std::optional<std::string> readAbsolute(const std::string& utf8Path);  // io.open(path, "rb")
}  // namespace fs

// love.audio "static" source
class Sound {
public:
    static std::shared_ptr<Sound> load(const std::string& path);  // nullptr if it cannot be loaded
    ~Sound();
    void play();    // resumes when paused, no effect when already playing
    void pause();
    void stop();    // and rewinds
    void setVolume(double v);
    void rewind();  // seek(0)

    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// love.graphics.newVideo (Ogg Theora, plus the Vorbis track the clip may carry)
class Video {
public:
    static std::shared_ptr<Video> open(const std::string& path);  // nullptr if it cannot be opened
    ~Video();
    void play();
    void pause();
    void draw(double x, double y);  // advances with the clock while playing; tinted by the current gfx colour

    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace bb
