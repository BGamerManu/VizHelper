// modules/aston_control.lua
#include <cstdio>

#include "helper.hpp"

namespace AstonControl {

bool shouldShow = false;

static char lowerThirdText[1024] = "";
static char lowerThirdText2[1024] = "";
static char lowerThirdText3[1024] = "";
static char lowerThirdText4[1024] = "";

static char breakingTitle[1024] = "";
static char breakingText[1024] = "";
static char breakingText1[1024] = "";
static char breakingText2[1024] = "";

static char badgeText[1024] = "";
static float badgeBGColor[3] = {0.68f, 0, 0};
static float badgeTextColor[3] = {1, 1, 1};

static char socialBadgeText[1024] = "";
static char creditBadgeText[1024] = "";

static char nameStrapText1[1024] = "";
static char nameStrapText2[1024] = "";

static Value presetBadges = Value::table();
static bool unreadable = false;  // badges.dat exists but cannot be decoded: never overwrite it

// Quirk of the Lua: "Remove selected badge" reads a global that is never set to an index (see the button below)
static bool removeUsed = false;

static void preset(const char* name, Value bcolor, Value tcolor) {
    Value t = Value::table();
    t.push(name);
    t.set("bcolor", bcolor);
    t.set("tcolor", tcolor);
    presetBadges.push(t);
}

void init() {
    const bool found = bb::fs::exists("badges.dat");
    if (found) {
        auto data = bb::fs::read("badges.dat");
        Value loaded;
        if (data && bb::bitserLoads(*data, loaded) && loaded.isTable()) {
            presetBadges = loaded;
            return;
        }
    }
    auto c = [](double r, double g, double b, double a) { return Value::list({r, g, b, a}); };
    preset("ACROSS THE UK", c(.7, 0, 0, 1), c(1, 1, 1, 1));
    preset("WORLD NEWS TODAY", c(.9, 0, 0, 1), c(1, 1, 1, 1));
    preset("THE WORLD TODAY", c(.9, 0, 0, 1), c(1, 1, 1, 1));
    preset("NEWS NOW", c(.9, 0, 0, 1), c(1, 1, 1, 1));
    preset("THE CONTEXT", c(1, 1, 1, 1), c(.9, 0, 0, 1));
    preset("THE CONTEXT USA", c(.9, 0, 0, 1), c(1, 1, 1, 1));
    preset("BUSINESS TODAY", c(.9, 0, 0, 1), c(1, 1, 1, 1));
    preset("NEWSROOM LIVE", c(1, 1, 1, 1), c(.7, 0, 0, 0));
    preset("AFTERNOON LIVE", c(1, 0.3, 0, 1), c(1, 1, 1, 1));
    preset("NEWSDAY", c(1, 0.4, 0, 1), c(1, 1, 1, 1));
    preset("GLOBAL", c(0.1, 0.6, 0.6, 1), c(1, 1, 1, 1));
    preset("NICKY CAMPBELL", c(0, 0.7, 0.7, 1), c(0, 0, 0, 1));
    preset("FOCUS ON AFRICA", c(0.3, 0.5, 0, 1), c(1, 1, 1, 1));
    preset("G M T", c(0.6, 0, 0.5, 1), c(1, 1, 1, 1));
    preset("SPORTSDAY", c(0.9, 0.7, 0, 1), c(0, 0, 0, 1));
    preset("YOUR QUESTIONS ANSWERED", c(0.4, 0.4, 0.4, 1), c(1, 1, 1, 1));
    unreadable = found;
    if (!found) bb::fs::write("badges.dat", bb::bitserDumps(presetBadges));
}

void save() {
    if (!unreadable) bb::fs::write("badges.dat", bb::bitserDumps(presetBadges));
}

void show() { shouldShow = true; }

// The Lua returns from the middle of draw() here; the ImGui stacks have to be closed by hand
static void missedField(const char* message) {
    showErrorPopup("You missed a field!", message);
    ImGui::EndTabItem();
    ImGui::EndTabBar();
    ImGui::End();
}

static void setColor(float* box, const Value& color) {
    for (int k = 0; k < 3; k++)
        if (color.at(k + 1).isNumber()) box[k] = (float)color.at(k + 1).num();
}

static std::string condensed(const float* c) { return convertTableToCondensedString({c[0], c[1], c[2]}); }

void draw() {
    ImGui::Begin("Aston Control", &shouldShow, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoResize);
    ImGui::SetWindowSize(ImVec2(800, 450));
    ImGui::PushFont(TitleFont);
    ImGui::PopFont();

    ImGui::Separator();

    if (ImGui::BeginTabBar("Tabs")) {
        if (ImGui::BeginTabItem("Text Strap")) {
            ImGui::PushFont(TimingsFont);
            ImGui::Text("Text Strap");
            ImGui::PopFont();
            ImGui::InputTextWithHint("###lowerThirdTopLineText", "Top line text", lowerThirdText, 1024);
            ImGui::InputTextWithHint("###lowerThirdBottomLineText1", "Bottom line text (1/2) Leave blank for a single line strap", lowerThirdText2, 1024);
            ImGui::InputTextWithHint("###lowerThirdBottomLineText2", "Bottom line (2/2) Leave blank if you don't want it to scroll", lowerThirdText3, 1024);
            ImGui::InputTextWithHint("###lowerThirdTextBadgeText", "Text to appear next to logo (Ex. IN BRIEF) leave blank for none", lowerThirdText4, 1024);

            if (ImGui::Button("Show/Update Strap")) {
                if (!lowerThirdText[0]) {
                    missedField("You need to input text for the top line");
                    return;
                }

                sendRequest(request("Show-LowerThirdText", {{"Text", std::string(lowerThirdText) + "\n" + lowerThirdText2 + "\n" + lowerThirdText3}, {"BoxText", lowerThirdText4}}));
            }

            ImGui::SameLine();

            if (ImGui::Button("Hide Strap")) sendRequest(request("Hide-LowerThirdText"));
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("Breaking Strap")) {
            ImGui::PushFont(TimingsFont);
            ImGui::Text("Breaking Strap");
            ImGui::PopFont();

            ImGui::InputTextWithHint("###breakingTitle", "Title of breaking news story (Appears after BREAKING, optional)", breakingTitle, 1024);
            ImGui::InputTextWithHint("###breakingTopLine", "Text to appear on the top line", breakingText, 1024);
            ImGui::InputTextWithHint("###breakingBottomLine1", "Text to appear on the bottom line (1/2) Leave blank for a single line strap", breakingText1, 1024);
            ImGui::InputTextWithHint("###breakingBottomLine2", "Bottom line (2/2) Leave blank if you don't want it to scroll", breakingText2, 1024);

            ImGui::Text("Show/Update again with new text to change it without taking the strap down");

            if (ImGui::Button("Show/Update BREAKING")) sendRequest(request("Show-BreakingTitle", {{"Text", breakingTitle}}));

            ImGui::SameLine();

            if (ImGui::Button("Scroll BREAKING")) sendRequest(request("Advance-BreakingTitle"));

            ImGui::SameLine();

            if (ImGui::Button("Show/Update Strap###breaking")) {
                if (!breakingText[0]) {
                    missedField("You need to input the breaking strap's top line");
                    return;
                }

                sendRequest(request("Show-BreakingLowerThird", {{"Text", std::string(breakingText) + "\n" + breakingText1 + "\n" + breakingText2}}));
            }

            ImGui::SameLine();

            if (ImGui::Button("Hide Strap###breakingHideStrap")) sendRequest(request("Hide-BreakingLowerThird"));
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("Name Strap")) {
            ImGui::PushFont(TimingsFont);
            ImGui::Text("Name Strap");
            ImGui::PopFont();

            ImGui::InputTextWithHint("##nameStrap1", "Text to appear on the top line", nameStrapText1, 1024);
            ImGui::InputTextWithHint("##nameStrap2", "Text to appear on the bottom line, leave empty for top only", nameStrapText2, 1024);

            if (ImGui::Button("Show Name Strap")) {
                if (!nameStrapText1[0]) {
                    missedField("You need at least input text for the top line");
                    return;
                }

                if (!nameStrapText2[0]) {
                    sendRequest(request("Show-PresenterName", {{"Text", nameStrapText1}}));
                } else {
                    sendRequest(request("Show-PresenterName", {{"Text", std::string(nameStrapText1) + "\n" + nameStrapText2}}));
                }
            }

            ImGui::SameLine();

            if (ImGui::Button("Hide Name Strap")) sendRequest(request("Hide-PresenterName"));
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("Programme Badge")) {
            ImGui::PushFont(TimingsFont);
            ImGui::Text("Programme Badge");
            ImGui::PopFont();

            ImGui::Text("Badge Text");
            ImGui::SameLine();
            ImGui::InputText("###lowerThirdBadgeText", badgeText, 1024);

            ImGui::Text("Background Colour");
            ImGui::SameLine();
            ImGui::ColorEdit3("###lowerThirdBadgeBGColor", badgeBGColor, ImGuiColorEditFlags_None);

            ImGui::Text("Text Colour");
            ImGui::SameLine();
            ImGui::ColorEdit3("###lowerThirdBadgeTextColor", badgeTextColor, ImGuiColorEditFlags_None);

            if (ImGui::Button("Set Badge")) {
                sendRequest(request("Set-ProgramBadge", {{"Text", badgeText}, {"TextColor", condensed(badgeTextColor)}, {"BackgroundColor", condensed(badgeBGColor)}}));
            }

            ImGui::SameLine();

            if (ImGui::Button("Remove Badge")) sendRequest(request("Remove-ProgramBadge"));

            ImGui::SameLine();

            if (ImGui::Button("Show Badge")) {
                std::puts(condensed(badgeTextColor).c_str());
                sendRequest(request("Show-ProgramBadge", {{"Text", badgeText}, {"TextColor", condensed(badgeTextColor)}, {"BackgroundColor", condensed(badgeBGColor)}}));
            }

            ImGui::SameLine();

            if (ImGui::Button("Hide Badge")) sendRequest(request("Hide-ProgramBadge"));

            ImGui::SameLine();
            ImGui::SetCursorPosX(400);

            // EndListBox only when it opened (the Lua calls it regardless)
            if (ImGui::BeginListBox("###programBadgeList", ImVec2(300, 80))) {
                int i = 0;
                for (const Value& v : presetBadges.arr()) {
                    if (v.isNil()) break;
                    i++;
                    const std::string n = std::to_string(i);

                    // never highlighted: the Lua tests the unset global, not the field it assigns
                    if (ImGui::Selectable((v.at(1).str() + "###" + n).c_str(), false)) {
                        if (v.at(1).isString()) std::snprintf(badgeText, sizeof badgeText, "%s", v.at(1).str().c_str());
                        setColor(badgeTextColor, v["tcolor"]);
                        setColor(badgeBGColor, v["bcolor"]);
                    }
                    ImGui::SameLine();
                    const Value& b = v["bcolor"];
                    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4((float)b.at(1).num(), (float)b.at(2).num(), (float)b.at(3).num(), 1));
                    ImGui::BeginChild(("###programBadgeColExample" + n).c_str(), ImVec2(30, 18));
                    ImGui::EndChild();
                    ImGui::PopStyleColor();
                }
                ImGui::EndListBox();
            }

            ImGui::SetCursorPosX(420);

            if (ImGui::Button("Save badge")) {
                Value t = Value::table();
                t.push(badgeText);
                t.set("tcolor", Value::list({badgeTextColor[0], badgeTextColor[1], badgeTextColor[2]}));
                t.set("bcolor", Value::list({badgeBGColor[0], badgeBGColor[1], badgeBGColor[2]}));
                presetBadges.push(t);
            }

            ImGui::SameLine();

            if (ImGui::Button("Remove selected badge")) {
                // table.remove(presetBadges, presetBadgeSelected) with the global: nil the first time (removes
                // the last badge, whatever was clicked), 0 ever after (removes nothing)
                if (!removeUsed && !presetBadges.arr().empty()) presetBadges.arr().pop_back();
                removeUsed = true;
            }
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("Other badges")) {
            ImGui::PushFont(TimingsFont);
            ImGui::Text("Misc. badges");
            ImGui::PopFont();

            ImGui::Text("Socials badge text:");
            ImGui::SameLine();
            ImGui::InputText("###socialBadgeTextInput", socialBadgeText, 1024);
            ImGui::SameLine();
            if (ImGui::Button("Show###socialBadgeButtonShow")) sendRequest(request("Show-SocialsBadge", {{"Text", socialBadgeText}}));
            ImGui::SameLine();
            if (ImGui::Button("Hide###socialBadgeButtonHide")) sendRequest(request("Hide-SocialsBadge"));

            ImGui::Text("Credit badge text:");
            ImGui::SameLine();
            ImGui::InputText("###creditBadgeTextInput", creditBadgeText, 1024);
            ImGui::SameLine();
            if (ImGui::Button("Show###creditBadgeButtonShow")) sendRequest(request("Show-CreditBadge", {{"Text", creditBadgeText}}));
            ImGui::SameLine();
            if (ImGui::Button("Hide###creditBadgeButtonHide")) sendRequest(request("Hide-CreditBadge"));
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("Misc.")) {
            ImGui::PushFont(TimingsFont);
            ImGui::Text("Miscellaneous");
            ImGui::PopFont();

            if (ImGui::Button("Hide clock")) sendRequest(request("Hide-Clock"));
            ImGui::EndTabItem();
        }

        ImGui::EndTabBar();
    }

    ImGui::Separator();

    ImGui::SetCursorPosY(400);
    if (ImGui::Button("Show News Bar", ImVec2(400, 40))) sendRequest(request("ShowLowerThird"));
    ImGui::SameLine();
    if (ImGui::Button("Hide News Bar", ImVec2(380, 40))) sendRequest(request("HideLowerThird"));

    ImGui::End();
}

}  // namespace AstonControl
