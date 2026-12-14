// modules/settings.lua
#include "helper.hpp"

#include <cstdio>

namespace Settings {

static char licenseText[38500];
static Value data;

static void SaveSettings(bool isNew = false) {
    if (isNew) {
        Value connections = Value::table();
        connections.set("IP", "localhost");
        data = Value::table();
        data.set("Connections", connections);
    }
    bb::fs::write("settings.json", bb::jsonEncodePretty(data));
}

bool shouldShow = false;

void show() { shouldShow = true; }

static const char* const settingsList[] = {"Connections", "About", "Licenses"};

static std::string selectedSetting = "Connections";

static char conIpInput[1024] = "";

std::string ip() {
    const Value& value = data["Connections"]["IP"];
    return value.isString() ? value.str() : "localhost";
}

// LOAD IN SETTINGS
void init() {
    std::snprintf(licenseText, sizeof licenseText, "%s", bb::fs::read("LICENSE").value_or("").c_str());

    const auto saved = bb::fs::read("settings.json");
    if (!saved) {
        SaveSettings(true);
    } else if (!bb::jsonDecode(*saved, data) || !data.isTable()) {
        // unreadable file: defaults in memory, the file is left as it is until the address is edited
        data = Value::table();
    }

    std::snprintf(conIpInput, sizeof conIpInput, "%s", ip().c_str());
}

static void connectionsWindow() {
    ImGui::TextUnformatted("IP Address: ");
    ImGui::SameLine();
    if (ImGui::InputText("###conIpInput", conIpInput, 1024)) {
        // disconnect from current connection
        sendEvent("disconnect");
        disconnectViz();
        Value connections = data["Connections"];
        if (!connections.isTable()) {
            connections = Value::table();
            data.set("Connections", connections);
        }
        connections.set("IP", conIpInput);
        SaveSettings();
    }

    ImGui::SameLine();

    // remembered: the button changes connectedToViz between Begin and End
    const bool disabled = !connectedToViz;
    if (disabled) ImGui::BeginDisabled();

    if (ImGui::Button("Force disconnect")) {
        disconnectViz();
        connectedToViz = false;
    }

    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Use only if VizHelper still thinks it's connected to Viz2.0 even when it's not");
    if (disabled) ImGui::EndDisabled();

    ImGui::SameLine();
}

void draw() {
    ImGui::Begin("Settings", &shouldShow, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoResize);
    ImGui::SetWindowSize(ImVec2(800, 350));

    ImGui::BeginChild("SettingsList", ImVec2(200, 300), ImGuiChildFlags_Borders);
    for (const char* v : settingsList)
        if (ImGui::Selectable(v)) selectedSetting = v;
    ImGui::EndChild();

    ImGui::SameLine();
    ImGui::BeginChild("SettingsWindow", ImVec2(580, 300), ImGuiChildFlags_Borders);

    ImGui::SameLine();
    ImGui::PushFont(TimingsFont);
    ImGui::TextUnformatted(selectedSetting.c_str());
    ImGui::PopFont();

    if (selectedSetting == "Connections") {
        connectionsWindow();
    } else if (selectedSetting == "About") {
        ImGui::TextUnformatted("VizHelper BETA");
        ImGui::TextUnformatted((std::string("Version: ") + Version).c_str());
        ImGui::TextUnformatted("Made by playsamay4");
        ImGui::TextUnformatted(
            "                    VizHelper makes use of the following libraries / frameworks:\n"
            "                    - SDL2, SDL2_ttf, SDL2_image and SDL2_mixer\n"
            "                    - Dear ImGui\n"
            "                    - ENet by Lee Salzman\n"
            "                    - libogg and libtheora by Xiph.Org\n"
            "                    - WinHTTP (part of Windows)\n"
            "\n"
            "                    C++ port of code based on:\n"
            "                    - sock.lua by camchenry\n"
            "                    - bitser.lua by Jasmijn Wellner\n"
            "            \n"
            "                    Segoe UI font by Microsoft Corporation\n"
            "                    \n"
            "                    Gear Icon: gear-6263756 by Frank Hamaty - The Noun Project\n"
            "                    \n"
            "                    Viz2.0 is licensed under the GNU General Public License v3.0.\n"
            "        \n"
            "                ");
    } else if (selectedSetting == "Licenses") {
        ImGui::InputTextMultiline("licenseText", licenseText, sizeof licenseText, ImVec2(560, 250),
                                  ImGuiInputTextFlags_ReadOnly);
    }

    ImGui::EndChild();

    ImGui::End();
}

}  // namespace Settings
