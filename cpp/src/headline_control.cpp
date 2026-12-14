// modules/headline_control.lua
#include "helper.hpp"

namespace HeadlineControl {

bool shouldShow = false;

void show() { shouldShow = true; }

static char headlineStrap1[1024] = "";
static int headlineStrapBadge = 0;
static bool headlineStrapNoBBC = false;

void draw() {
    ImGui::Begin("Headline Control", &shouldShow, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoResize);
    ImGui::SetWindowSize(ImVec2(800, 250));

    ImGui::PushFont(TimingsFont);
    ImGui::TextUnformatted("Headline Strap");
    ImGui::PopFont();
    ImGui::InputTextWithHint("###headlineStrap1", "Headline text (one line, a long headline shrinks to fit)",
                             headlineStrap1, 1024);

    ImGui::TextUnformatted("Badge");
    ImGui::SameLine();
    ImGui::Combo("###headlineStrapBadge", &headlineStrapBadge, "None\0Coming Up\0In brief\0");
    ImGui::SameLine();
    ImGui::Checkbox("No BBC News###headlineStrapNoBBC", &headlineStrapNoBBC);

    ImGui::SetCursorPosY(200);
    if (ImGui::Button("Show Strap", ImVec2(400, 40))) {
        static const char* const styles[] = {"", "ComingUp", "InBrief"};
        std::string style = styles[headlineStrapBadge];
        if (headlineStrapNoBBC) style += " NoBBC";

        sendRequest(request("Show-Headline", {{"Text", headlineStrap1}, {"Style", style}}));
    }

    ImGui::SameLine();

    if (ImGui::Button("Hide Strap", ImVec2(400, 40))) sendRequest(request("Hide-Headline"));

    ImGui::End();
}

}  // namespace HeadlineControl
