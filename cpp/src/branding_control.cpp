// modules/branding_control.lua (its brandingControl.List table is read by nothing and is not ported)
#include <cstdio>

#include "helper.hpp"

namespace BrandingControl {

bool shouldShow = false;

static char brandingNameBox[1024] = "News Red Straps";
static char brandingThemeNameBox[1024] = "NEWS";
float brandingThemeColor[3] = {0.68f, 0, 0};
static bool brandingTickerOpaque = true;
static bool brandingColoredStrap = true;
static int clockModeBox = 0;
// 0 classic graphics, 1 the look of the BBC Election 2024 graphics in the colours of the branding
static int styleBox = 0;
// A colour of its own for the BREAKING graphics, otherwise they keep the red they always had
static bool separateBreaking = false;
static float breakingColor[3] = {0.72f, 0, 0};

static Value brandingPresets = Value::table();
// The program always starts with the first saved branding (News Red Straps)
static int brandingPresetSelected = 1;
static bool unreadable = false;  // branding.dat exists but cannot be decoded: never overwrite it

static Value preset(const char* name, const char* channelName, bool opaque, bool coloredStrap, Value themeColor, const char* clockMode) {
    Value t = Value::table();
    t.set("name", name);
    t.set("channelName", channelName);
    t.set("opaque", opaque);
    t.set("coloredStrap", coloredStrap);
    t.set("themeColor", themeColor);
    t.set("clockMode", clockMode);
    return t;
}

static Value color(double r, double g, double b) { return Value::list({r, g, b}); }

static bool load() {
    auto data = bb::fs::read("branding.dat");
    Value loaded;
    if (!data || !bb::bitserLoads(*data, loaded) || !loaded.isTable()) return false;
    brandingPresets = loaded;
    return true;
}

void init() {
    const bool found = bb::fs::exists("branding.dat");
    if (!found || !load()) {
        auto add = [](const char* name, const char* channelName, bool solid, Value themeColor, const char* mode, const char* clockMode) {
            Value t = preset(name, channelName, solid, solid, themeColor, clockMode);
            t.set("mode", mode);
            brandingPresets.push(t);
        };
        add("News Red Straps", "NEWS", true, color(0.68, 0, 0), "Channel", "default");
        add("News Channel Original", "NEWS", false, color(0.68, 0, 0), "Channel", "default");
        add("World News", "WORLD NEWS", false, color(0.68, 0, 0), "World", "off");
        add("Breakfast", "BREAKFAST", false, color(0.95, 0.3, 0), "Breakfast", "breakfast");
        add("Region Example (NWT)", "NORTH WEST TONIGHT", false, color(0.68, 0, 0), "Region", "default");
        unreadable = found;
        if (!found) bb::fs::write("branding.dat", bb::bitserDumps(brandingPresets));
    }

    // Always in the list of saved brandings (also for those who saved their own list before it existed)
    const char* election24Name = "Election 24 Viz - Experimental";
    bool hasElection24 = false;
    for (const Value& p : brandingPresets.arr()) {
        if (p.isNil()) break;
        if (p["name"].str() == election24Name) hasElection24 = true;
    }
    if (!hasElection24) {
        Value t = preset(election24Name, "NEWS", true, true, color(177.0 / 255, 0, 0), "default");
        t.set("style", "election24");
        brandingPresets.push(t);
    }
}

void save() {
    if (!unreadable) bb::fs::write("branding.dat", bb::bitserDumps(brandingPresets));
}

void show() { shouldShow = true; }

// Send what the boxes say (News Red Straps when the program starts) to Viz2.0
void send() {
    const char* xclockMode = "default";
    if (clockModeBox == 1) {
        xclockMode = "off";
    } else if (clockModeBox == 2) {
        xclockMode = "breakfast";
    }
    Value data = request("Set-Branding", {{"channelName", brandingThemeNameBox}, {"opaque", brandingTickerOpaque}, {"coloredStrap", brandingColoredStrap}, {"ThemeColor", Value::list({brandingThemeColor[0], brandingThemeColor[1], brandingThemeColor[2]})}, {"clockMode", xclockMode}});
    if (styleBox == 1) data.set("Style", "election24");
    if (separateBreaking) data.set("BreakingColor", Value::list({breakingColor[0], breakingColor[1], breakingColor[2]}));
    LogoControl::fields(data);
    sendRequest(data);
}

static const char* clockModeName() { return clockModeBox == 1 ? "off" : clockModeBox == 2 ? "breakfast" : "default"; }

// What "Save branding" keeps
static Value currentPreset() {
    Value t = preset(brandingNameBox, brandingThemeNameBox, brandingTickerOpaque, brandingColoredStrap,
                     Value::list({brandingThemeColor[0], brandingThemeColor[1], brandingThemeColor[2]}), clockModeName());
    t.set("logo", LogoControl::snapshot());
    if (styleBox == 1) t.set("style", "election24");
    if (separateBreaking) t.set("breakingColor", Value::list({breakingColor[0], breakingColor[1], breakingColor[2]}));
    return t;
}

static void setColor(float* box, const Value& c) {
    for (int k = 0; k < 3; k++)
        if (c.at(k + 1).isNumber()) box[k] = (float)c.at(k + 1).num();
}

static void select(const Value& v) {
    if (v["name"].isString()) std::snprintf(brandingNameBox, sizeof brandingNameBox, "%s", v["name"].str().c_str());
    if (v["channelName"].isString()) std::snprintf(brandingThemeNameBox, sizeof brandingThemeNameBox, "%s", v["channelName"].str().c_str());
    setColor(brandingThemeColor, v["themeColor"]);
    brandingTickerOpaque = v["opaque"].truthy();
    brandingColoredStrap = v["coloredStrap"].truthy();

    if (v["clockMode"].str() == "default") {
        clockModeBox = 0;
    } else if (v["clockMode"].str() == "off") {
        clockModeBox = 1;
    } else if (v["clockMode"].str() == "breakfast") {
        clockModeBox = 2;
    }

    styleBox = v["style"].str() == "election24" ? 1 : 0;
    separateBreaking = !v["breakingColor"].isNil();
    setColor(breakingColor, v["breakingColor"]);
    LogoControl::restore(v["logo"]);

    send();
}

void draw() {
    ImGui::Begin("Branding Control", &shouldShow, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoResize);
    ImGui::SetWindowSize(ImVec2(800, 630));

    ImGui::PushFont(TimingsFont);
    ImGui::Text("Branding");
    ImGui::PopFont();
    ImGui::Text("Controls branding of all onscreen graphics");
    ImGui::Separator();
    ImGui::Separator();

    ImGui::Text("Branding Theme name");
    ImGui::SameLine();
    ImGui::InputText("###brandingThemeName", brandingNameBox, 1024);

    ImGui::Text("Channel name");
    ImGui::SameLine();
    ImGui::InputText("###brandingNameInput", brandingThemeNameBox, 1024);

    ImGui::Text("Graphics style");
    ImGui::SameLine();
    ImGui::Combo("###brandingStyle", &styleBox, "Classic\0Election 24 Viz - Experimental\0");

    ImGui::Text("Theme colour");
    ImGui::SameLine();
    ImGui::ColorEdit3("###brandingColorInput", brandingThemeColor, ImGuiColorEditFlags_None);

    ImGui::Text("Breaking accent colour");
    ImGui::SameLine();
    ImGui::Checkbox("Separate from the theme colour###separateBreaking", &separateBreaking);
    if (separateBreaking) {
        ImGui::Text("Breaking colour");
        ImGui::SameLine();
        ImGui::ColorEdit3("###breakingColorInput", breakingColor, ImGuiColorEditFlags_None);
    }

    ImGui::Text("Clock mode");
    ImGui::SameLine();
    if (comboPick("###clockModeCombo", &clockModeBox, "On\0Off\0Breakfast Clock\0")) {
        // nothing selected (after a removal) is an error in Lua
        if (brandingPresetSelected >= 1 && brandingPresetSelected <= (int)brandingPresets.arr().size()) {
            Value p = brandingPresets.arr()[brandingPresetSelected - 1];  // shares the table
            if (p.isTable()) p.set("clockMode", clockModeName());
        }
    }

    ImGui::Checkbox("Opaque ticker", &brandingTickerOpaque);
    ImGui::SameLine();
    ImGui::Checkbox("Coloured Straps", &brandingColoredStrap);

    Value::Array& presets = brandingPresets.arr();
    if (presets.empty() || presets[0]["name"].str() != "News Red Straps") {
        presets.insert(presets.begin(), preset("News Red Straps", "NEWS", true, true, color(0.68, 0, 0), "default"));
    }

    ImGui::Text("Saved brandings");
    ImGui::SameLine();
    // EndListBox only when it opened (the Lua calls it regardless)
    if (ImGui::BeginListBox("###brandingPresetList", ImVec2(300, 130))) {
        int i = 0;
        for (const Value& v : presets) {
            if (v.isNil()) break;
            i++;
            const std::string n = std::to_string(i);
            const bool selected = brandingPresetSelected == i;

            if (ImGui::Selectable((v["name"].str() + "###" + n).c_str(), selected)) {
                brandingPresetSelected = i;
                select(v);
            }
            ImGui::SameLine();
            const Value& c = v["themeColor"];
            ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4((float)c.at(1).num(), (float)c.at(2).num(), (float)c.at(3).num(), 1));
            ImGui::BeginChild(("###brandingPresetColExample" + n).c_str(), ImVec2(30, 18));
            ImGui::EndChild();
            ImGui::PopStyleColor();
        }
        ImGui::EndListBox();
    }

    ImGui::SetCursorPosX(110);

    if (ImGui::Button("Save branding")) brandingPresets.push(currentPreset());

    ImGui::SameLine();

    if (ImGui::Button("Remove selected branding")) {
        // table.remove: a position of 0 removes nothing
        if (brandingPresetSelected >= 1 && brandingPresetSelected <= (int)presets.size()) {
            presets.erase(presets.begin() + (brandingPresetSelected - 1));
        }
        brandingPresetSelected = 0;
    }

    ImGui::SameLine();

    if (ImGui::Button("Send Branding")) send();

    ImGui::TextUnformatted(("Logo: " + LogoControl::name()).c_str());
    ImGui::SameLine();
    if (ImGui::Button("Custom logos...")) LogoControl::show();

    ImGui::End();
}

}  // namespace BrandingControl
