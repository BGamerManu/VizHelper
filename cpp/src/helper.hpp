// Shared state of VizHelper (C++). One .cpp per Lua file, names kept as in the Lua source.
// Lua globals are globals here; each module's top-level code is its init() function.
#pragma once
#include <cstring>
#include <functional>
#include <initializer_list>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "imgui.h"

#include "bb/gfx.hpp"
#include "bb/net.hpp"
#include "bb/platform.hpp"
#include "bb/value.hpp"

using bb::ImageData;
using bb::ImagePtr;
using bb::Value;

// ---------------------------------------------------------------------------------------------- main.lua (main.cpp)
extern const char* const Version;  // "1.4.0"
extern bool connectedToViz;
extern bool showError;
extern std::string errorTitle, errorMessage;
extern ImFont *ScriptEditorFont, *NCSEditorFont, *TitleFont, *TimingsFont;
extern ImagePtr gearIcon;

void showErrorPopup(const std::string& title, const std::string& message);  // showError = true, ...
void sendRequest(const Value& data);  // GFX:send("headline", data); safe without a connection
void sendEvent(const std::string& event);  // GFX:send(event)
void disconnectViz();                      // GFX:disconnect()
std::string convertTableToCondensedString(std::initializer_list<double> numbers);  // "%.1f/%.1f/%.1f"

// ImGui::Combo that also returns true when the item already shown is picked again, as the Lua's older ImGui does
inline bool comboPick(const char* label, int* current, const char* items) {  // items: "a\0b\0"
    std::vector<const char*> list;
    for (const char* p = items; *p; p += std::strlen(p) + 1) list.push_back(p);
    const int count = static_cast<int>(list.size());
    bool picked = false;
    if (ImGui::BeginCombo(label, *current >= 0 && *current < count ? list[*current] : "")) {
        for (int i = 0; i < count; i++) {
            ImGui::PushID(i);
            const bool selected = i == *current;
            if (ImGui::Selectable(list[i], selected)) *current = i, picked = true;
            if (selected) ImGui::SetItemDefaultFocus();
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    return picked;
}

// A request table: request("Show-PlaceName", {{"Text", text}, {"Side", side}}); nil values are left out.
inline Value request(const char* type, std::initializer_list<std::pair<const char*, Value>> fields = {}) {
    Value t = Value::table();
    t.set("Type", type);
    for (const auto& f : fields) t.set(f.first, f.second);
    return t;
}

// ImGui::Image / ImageButton handle of a picture
inline ImTextureID textureId(const ImagePtr& img) { return (ImTextureID)(intptr_t)img->texture(); }

// ---------------------------------------------------------------------------------------------- modules/*.lua
namespace AstonControl {
extern bool shouldShow;
void init();  // loads or creates badges.dat
void show();
void draw();
void save();  // on quit: badges.dat
}  // namespace AstonControl

namespace TickerControl {
extern bool shouldShow;
void init();  // ticker.txt, fetches feed 1
void show();
void draw();
void send();
}  // namespace TickerControl

namespace BrandingControl {
extern bool shouldShow;
extern float brandingThemeColor[3];
void init();  // loads or creates branding.dat
void show();
void draw();
void send();
void save();  // on quit: branding.dat
}  // namespace BrandingControl

namespace HeadlineControl {
extern bool shouldShow;
void show();
void draw();
}  // namespace HeadlineControl

namespace TitleControl {
extern bool shouldShow;
void show();
void draw();
}  // namespace TitleControl

namespace TestingArea {
extern bool shouldShow;
void show();
void draw();
}  // namespace TestingArea

namespace LogoControl {
extern bool shouldShow;
void show();
void draw();
void dropped(const std::string& path);  // love.filedropped
bool active();
std::string name();
void clear();
void fields(Value& request);             // adds LogoPNG, LogoMode, LogoColor
Value snapshot();                        // nil for the BBC logo
void restore(const Value& saved);
}  // namespace LogoControl

namespace Settings {
extern bool shouldShow;
void init();  // loads or creates settings.json
void show();
void draw();
std::string ip();  // settings.data.Connections.IP
}  // namespace Settings

// ---------------------------------------------------------------------------------------------- wires.lua
namespace Wires {
struct Feed {
    const char *name, *url;
};
extern const std::vector<Feed> feeds;
extern std::string feedNames;  // "a\0b\0...\0\0" for ImGui::Combo
extern std::vector<std::string> wireData;
extern std::string status;
extern std::function<void()> onUpdate;
void fetch(int i);  // 1-based as in Lua
}  // namespace Wires

// ---------------------------------------------------------------------------------------------- lib/fetch.lua + http.lua
namespace Fetch {
// callback(ok, body, error) runs on the main thread from update(). maxBytes 0 = 4 MB.
using Callback = std::function<void(bool ok, const std::string& body, const std::string& error)>;
void get(const std::string& url, size_t maxBytes, Callback callback);
void update();
}  // namespace Fetch
namespace Http {
std::string encode(const std::string& s);  // percent-encode
}

// ---------------------------------------------------------------------------------------------- lib/svg.lua
// Rasterises to at most maxSide pixels, cropped to the drawing. false with a message as in Lua.
bool svgRender(const std::string& text, int maxSide, ImageData& out, std::string& error);
