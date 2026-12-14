// modules/testing_area.lua
#include "helper.hpp"

namespace TestingArea {

bool shouldShow = false;

void show() { shouldShow = true; }

static void send(const char* requestType) { sendRequest(request(requestType)); }

void draw() {
    ImGui::Begin("Testing area", &shouldShow, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoResize);
    ImGui::SetWindowSize(ImVec2(560, 330));

    ImGui::PushFont(TimingsFont);
    ImGui::TextUnformatted("Testing area");
    ImGui::PopFont();
    ImGui::Separator();

    ImGui::PushFont(TitleFont);
    ImGui::TextUnformatted("Transition");
    ImGui::PopFont();
    if (ImGui::Button("Wipe transition")) send("Wipe");

    ImGui::PushFont(TitleFont);
    ImGui::TextUnformatted("News Bar");
    ImGui::PopFont();
    if (ImGui::Button("Show ticker only")) send("Show-TickerOnly");
    ImGui::SameLine();
    if (ImGui::Button("Hide ticker only")) send("Hide-TickerOnly");
    if (ImGui::Button("Show clock")) send("Show-Clock");
    ImGui::SameLine();
    if (ImGui::Button("Hide clock")) send("Hide-Clock");

    ImGui::PushFont(TitleFont);
    ImGui::TextUnformatted("Viz2.0 window");
    ImGui::PopFont();
    if (ImGui::Button("Toggle backdrop")) send("Toggle-Backdrop");
    ImGui::SameLine();
    if (ImGui::Button("Toggle scaled window")) send("Toggle-WindowMode");
    ImGui::End();
}

}  // namespace TestingArea
