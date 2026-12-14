// modules/title_control.lua
#include "helper.hpp"

namespace TitleControl {

bool shouldShow = false;

void show() { shouldShow = true; }

void draw() {
    ImGui::Begin("Title Control", &shouldShow, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoResize);
    ImGui::SetWindowSize(ImVec2(620, 230));

    ImGui::PushFont(TitleFont);
    ImGui::TextUnformatted("Titles (BBC News, Chameleon)");
    ImGui::PopFont();
    ImGui::TextUnformatted("The text under the BBC blocks is the channel name from Branding Control");

    // The titles are BBC graphics: they are not used with another logo
    const bool locked = LogoControl::active();
    if (locked) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 0.6f, 0.2f, 1));
        ImGui::TextUnformatted(
            ("Locked: the logo in Branding Control is not the BBC one (" + LogoControl::name() + ").").c_str());
        ImGui::PopStyleColor();
        ImGui::BeginDisabled();
    }

    if (ImGui::Button("Show Title")) sendRequest(request("Show-TitleLogo", {{"Style", "chameleon"}}));
    ImGui::SameLine();
    if (ImGui::Button("Hide Title")) sendRequest(request("Hide-TitleLogo"));

    ImGui::Separator();

    ImGui::PushFont(TitleFont);
    ImGui::TextUnformatted("Legacy titles (Red boxed BBC News Logo)");
    ImGui::PopFont();

    if (ImGui::Button("Show Legacy Title")) sendRequest(request("Show-TitleLogo", {{"Style", "legacy"}}));
    ImGui::SameLine();
    if (ImGui::Button("Hide Legacy Title")) sendRequest(request("Hide-TitleLogo"));

    if (locked) ImGui::EndDisabled();
    ImGui::End();
}

}  // namespace TitleControl
