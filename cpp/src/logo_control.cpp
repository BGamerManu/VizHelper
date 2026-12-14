// Custom logos: an SVG (from a file or searched on Wikimedia Commons) replaces the BBC logo in the boxes of Viz2.0.
// svg.cpp draws it and Viz2.0 receives the picture as a PNG (and it recolours it). Port of modules/logo_control.lua.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "helper.hpp"

namespace LogoControl {

bool shouldShow = false;
void show() { shouldShow = true; }

namespace {

constexpr size_t MAX_SVG = 1024 * 1024;

// The logo in use: empty is the BBC logo
struct Logo {
    Value name;  // a string, but a preset may carry anything
    std::string svg, png;
    ImagePtr color, mask;
};
std::unique_ptr<Logo> current;
int modeBox = 0;  // 0 original colours, 1 one colour, 2 automatic
float colorBox[3] = {1, 1, 1};
const char* const MODES[] = {"original", "colour", "auto"};

char pathBox[1024] = "";
char queryBox[256] = "";
int broadcasterBox = 0;
struct Result {
    double index;
    std::string title, url;
    double size;
};
std::vector<Result> results;
int resultSelected = 0;
std::string status = "Drop an .svg file on VizHelper, type its path, or search online.";
bool busy = false;

const char* const BROADCASTERS[] = {
    "BBC News", "BBC World News", "CNN", "Sky News", "Al Jazeera", "Euronews", "France 24", "Deutsche Welle", "Rai News 24",
    "Sky TG24", "Fox News", "NBC News", "ABC News", "CBS News", "NHK World", "ITV News", "Channel 4 News", "TRT World",
    "Bloomberg Television", "RTVE", "TVE 24 horas", "La7", "Mediaset", "TF1", "ZDF", "ARD Tagesschau",
};
constexpr int BROADCASTER_COUNT = static_cast<int>(sizeof BROADCASTERS / sizeof *BROADCASTERS);

std::string numberText(double n) {  // tostring(number)
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.14g", n);
    return buf;
}

bool isSpace(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && isSpace(s[a])) a++;
    while (b > a && isSpace(s[b - 1])) b--;
    return s.substr(a, b - a);
}

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return s;
}

Value colorList() { return Value::list({double(colorBox[0]), double(colorBox[1]), double(colorBox[2])}); }

// ---------------------------------------------------------------------------------------------- the logo in use

// Draws the SVG; returns true, or false and a message
bool set(const std::string& text, const Value& name, std::string& err) {
    ImageData data;
    if (!svgRender(text, 512, data, err)) return false;

    ImageData mask = data;
    for (size_t i = 0; i + 3 < mask.px.size(); i += 4) mask.px[i] = mask.px[i + 1] = mask.px[i + 2] = 255;
    auto logo = std::make_unique<Logo>();
    logo->name = name;
    logo->svg = text;
    logo->png = data.encodePng();
    logo->color = bb::gfx::newImage(data);  // linear filtering
    logo->mask = bb::gfx::newImage(mask);
    current = std::move(logo);
    return true;
}

bool loadSvg(const std::string& text, const std::string& name) {
    std::string err;
    bool ok = set(text, name, err);
    status = ok ? "Logo set: " + name + ". Press Send Branding in Branding Control to put it on air."
                : "Not loaded: " + err;
    return ok;
}

// ---------------------------------------------------------------------------------------------- from a file

void loadFile(const std::string& path) {
    size_t slash = path.find_last_of("/\\");
    std::string name = slash != std::string::npos && slash + 1 < path.size() ? path.substr(slash + 1) : path;
    std::string low = lower(name);
    if (low.size() < 4 || low.compare(low.size() - 4, 4, ".svg") != 0) {
        status = "Only .svg files are accepted: " + name;
        return;
    }
    std::optional<std::string> text = bb::fs::readAbsolute(path);
    if (!text || text->size() > MAX_SVG) {
        status = "Cannot read " + name + " (or it is bigger than 1 MB)";
        return;
    }
    loadSvg(*text, name);
}

// ---------------------------------------------------------------------------------------------- search on Wikimedia Commons

void search() {
    std::string query = trim(queryBox);
    if (query.empty() || busy) return;
    if (lower(query).find("logo") == std::string::npos) query += " logo";

    busy = true;
    status = "Searching Wikimedia Commons...";
    results.clear();
    resultSelected = 0;
    // filetype:drawing is how Commons calls SVG
    std::string url = "https://commons.wikimedia.org/w/api.php?action=query&format=json&generator=search&gsrnamespace=6&gsrlimit=30&gsrsearch=" +
                      Http::encode(query + " filetype:drawing") + "&prop=imageinfo&iiprop=url|mime|size";
    Fetch::get(url, 0, [](bool ok, const std::string& body, const std::string& error) {
        busy = false;
        Value answer;
        if (!ok || !bb::jsonDecode(body, answer) || !answer.isTable()) {
            status = "Search failed: " + (error.empty() ? std::string("bad answer") : error);
            return;
        }
        std::vector<Result> pages;
        // answer.query.pages is an object keyed by page id
        auto add = [&](const Value& page) {
            const Value& info = page["imageinfo"].at(1);
            if (info["mime"].str() == "image/svg+xml" && info["size"].isNumber() && info["size"].num() <= MAX_SVG &&
                page["title"].isString()) {
                std::string title = page["title"].str();
                if (title.compare(0, 5, "File:") == 0) title.erase(0, 5);
                pages.push_back({page["index"].num(), title, info["url"].str(), info["size"].num()});
            }
        };
        const Value& found = answer["query"]["pages"];
        for (const auto& page : found.arr()) add(page);
        for (const auto& entry : found.map()) add(entry.second);
        std::stable_sort(pages.begin(), pages.end(), [](const Result& a, const Result& b) { return a.index < b.index; });
        results = std::move(pages);
        status = std::to_string(results.size()) + " SVG logos found. Click one to use it.";
    });
}

void download(const Result& result) {
    busy = true;
    status = "Downloading " + result.title + "...";
    std::string title = result.title;
    Fetch::get(result.url, MAX_SVG, [title](bool ok, const std::string& body, const std::string& error) {
        busy = false;
        if (!ok) {
            status = "Download failed: " + (error.empty() ? std::string("nil") : error);
            return;
        }
        loadSvg(body, title);
    });
}

// ---------------------------------------------------------------------------------------------- window

// The 460x70 canvas of the Lua, drawn straight into the window
void drawPreview() {
    const float* box = BrandingControl::brandingThemeColor;
    ImDrawList* list = ImGui::GetWindowDrawList();
    ImVec2 at = ImGui::GetCursorScreenPos();
    list->AddRectFilled(at, ImVec2(at.x + 460, at.y + 70), ImGui::GetColorU32(ImVec4(box[0], box[1], box[2], 1)));
    if (current) {
        ImagePtr image = current->mask;
        double tint[3] = {colorBox[0], colorBox[1], colorBox[2]};
        if (modeBox == 0) {
            image = current->color;
            tint[0] = tint[1] = tint[2] = 1;
        } else if (modeBox == 2) {
            double luma = 0.2126 * box[0] + 0.7152 * box[1] + 0.0722 * box[2];
            tint[0] = tint[1] = tint[2] = luma > 0.6 ? 0.1 : 1;
        }
        // "Load SVG" may replace the logo after it has been queued for this frame: keep its texture until the next one
        static ImagePtr onScreen;
        onScreen = image;
        if (image && image->width() > 0 && image->height() > 0) {
            // The slot of the logo in the News Bar, twice as big
            double w = 230.4, h = 66;
            double iw = image->width(), ih = image->height();
            double scale = std::min(w / iw, h / ih);
            ImVec2 a(static_cast<float>(at.x + 13 * 2 + (w - iw * scale) / 2), static_cast<float>(at.y + 2 + (h - ih * scale) / 2));
            ImVec2 b(static_cast<float>(a.x + iw * scale), static_cast<float>(a.y + ih * scale));
            list->AddImage(textureId(image), a, b, ImVec2(0, 0), ImVec2(1, 1),
                           ImGui::GetColorU32(ImVec4(float(tint[0]), float(tint[1]), float(tint[2]), 1)));
        }
    }
    ImGui::Dummy(ImVec2(460, 70));
}

}  // namespace

// ---------------------------------------------------------------------------------------------- the logo in use

bool active() { return current != nullptr; }

std::string name() {
    if (current && current->name.isString()) return current->name.str();
    if (current && current->name.isNumber()) return numberText(current->name.num());
    return "BBC (default)";
}

void clear() { current.reset(); }

// What Set-Branding carries (nothing for the BBC logo)
void fields(Value& t) {
    if (!current) return;
    t.set("LogoPNG", current->png);
    t.set("LogoMode", modeBox >= 0 && modeBox <= 2 ? Value(MODES[modeBox]) : Value());
    t.set("LogoColor", colorList());
}

// Saved with the branding preset
Value snapshot() {
    if (!current) return Value();
    Value t = Value::table();
    t.set("name", current->name);
    t.set("svg", current->svg);
    t.set("mode", modeBox);
    t.set("color", colorList());
    return t;
}

// A damaged preset (where the Lua would raise an error) leaves the BBC logo
void restore(const Value& saved) {
    current.reset();
    const Value& mode = saved["mode"];
    if (!mode.isNumber()) return;
    double m = mode.num();
    modeBox = m > -2147483648.0 && m < 2147483647.0 ? static_cast<int>(m) : -1;
    const Value& color = saved["color"];
    for (int i = 1; i <= 3; i++)
        if (!color.at(i).isNumber()) return;
    for (int i = 0; i < 3; i++) colorBox[i] = static_cast<float>(color.at(i + 1).num());
    const Value& text = saved["svg"];
    if (!text.isString()) return;
    std::string err;
    if (!set(text.str(), saved["name"], err)) status = "Saved logo not loaded: " + err;
}

// love.filedropped
void dropped(const std::string& path) {
    loadFile(path);
    shouldShow = true;
}

void draw() {
    ImGui::Begin("Custom Logos", &shouldShow, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoResize);
    ImGui::SetWindowSize(ImVec2(820, 660));

    ImGui::PushFont(TimingsFont);
    ImGui::TextUnformatted("Custom logos");
    ImGui::PopFont();
    ImGui::TextUnformatted("Replaces the BBC logo in the News Bar and headline box. SVG only, so the colour can change.");
    ImGui::TextUnformatted("While a custom logo is set the Title Control is locked (the titles are BBC graphics).");
    ImGui::Separator();

    ImGui::TextUnformatted(("Logo in use: " + name()).c_str());
    if (current) {
        ImGui::SameLine();
        if (ImGui::Button("Back to the BBC logo")) {
            clear();
            status = "BBC logo. Press Send Branding in Branding Control to put it on air.";
        }
    }

    drawPreview();

    ImGui::TextUnformatted("Colour");
    ImGui::SameLine();
    ImGui::Combo("###logoMode", &modeBox,
                 "Original colours of the SVG\0One colour\0Automatic (black or white, whichever reads on the graphic)\0");
    if (modeBox == 1) {
        ImGui::TextUnformatted("Logo colour");
        ImGui::SameLine();
        ImGui::ColorEdit3("###logoColor", colorBox, ImGuiColorEditFlags_None);
    }

    ImGui::Separator();
    ImGui::PushFont(TitleFont);
    ImGui::TextUnformatted("From a file");
    ImGui::PopFont();
    ImGui::InputText("###logoPath", pathBox, sizeof pathBox);
    ImGui::SameLine();
    if (ImGui::Button("Load SVG")) {
        // gsub('^%s*"?', ""):gsub('"?%s*$', "")
        std::string path = pathBox;
        size_t a = 0;
        while (a < path.size() && isSpace(path[a])) a++;
        if (a < path.size() && path[a] == '"') a++;
        path.erase(0, a);
        while (!path.empty() && isSpace(path.back())) path.pop_back();
        if (!path.empty() && path.back() == '"') path.pop_back();
        loadFile(path);
    }
    ImGui::TextUnformatted("(or drop an .svg file on this program)");

    ImGui::Separator();
    ImGui::PushFont(TitleFont);
    ImGui::TextUnformatted("Search online (Wikimedia Commons)");
    ImGui::PopFont();
    ImGui::TextUnformatted("Broadcaster");
    ImGui::SameLine();
    // Not ImGui::Combo: the Lua one also searches when the broadcaster already shown is picked
    bool picked = false;
    if (ImGui::BeginCombo("###logoBroadcaster", BROADCASTERS[broadcasterBox])) {
        for (int i = 0; i < BROADCASTER_COUNT; i++) {
            ImGui::PushID(i);
            bool selected = i == broadcasterBox;
            if (ImGui::Selectable(BROADCASTERS[i], selected)) {
                broadcasterBox = i;
                picked = true;
            }
            if (selected) ImGui::SetItemDefaultFocus();
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    if (picked) {
        std::snprintf(queryBox, sizeof queryBox, "%s", BROADCASTERS[broadcasterBox]);
        search();
    }
    ImGui::TextUnformatted("Search");
    ImGui::SameLine();
    if (ImGui::InputText("###logoQuery", queryBox, sizeof queryBox, ImGuiInputTextFlags_EnterReturnsTrue)) search();
    ImGui::SameLine();
    if (ImGui::Button("Search")) search();

    if (ImGui::BeginListBox("###logoResults", ImVec2(-1, 100))) {
        // by index: download() leaves the list alone, search() cannot run from here
        for (size_t i = 0; i < results.size(); i++) {
            const Result& result = results[i];
            int n = static_cast<int>(i) + 1;
            std::string label = result.title + " (" + numberText(std::ceil(result.size / 1024)) + " KB)###logoResult" + std::to_string(n);
            if (ImGui::Selectable(label.c_str(), resultSelected == n) && !busy) {
                resultSelected = n;
                download(result);
            }
        }
        ImGui::EndListBox();
    }

    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(status.c_str());
    ImGui::TextUnformatted("Logos are trademarks of their owners: check that you may use them. Pictures that are made of text or use filters and masks may not draw correctly.");
    ImGui::PopTextWrapPos();
    ImGui::End();
}

}  // namespace LogoControl
