// main.lua + conf.lua of VizHelper.
#include "helper.hpp"

#include <cstdio>

#include "imgui_impl_opengl2.h"
#include "imgui_impl_sdl2.h"

const char* const Version = "1.4.0";

bool connectedToViz = false;
bool showError = false;
std::string errorTitle, errorMessage;
ImFont *ScriptEditorFont = nullptr, *NCSEditorFont = nullptr, *TitleFont = nullptr, *TimingsFont = nullptr;
ImagePtr gearIcon;

static bool showLiveCon = false;

static char liveBugText[1024] = "";
static char liveBugText2[1024] = "";
static bool liveBugLive = true;
static bool liveBugShowTime = false;
static int liveBugTimeOffset = 0;
static int liveBugSide = 0;

// null when the connection could not even be started (the dummy object of the Lua)
static std::unique_ptr<bb::Client> GFX;

void showErrorPopup(const std::string& title, const std::string& message) {
    showError = true;
    errorTitle = title;
    errorMessage = message;
}

void sendRequest(const Value& data) {
    if (GFX) GFX->send("headline", data);
}

void sendEvent(const std::string& event) {
    if (GFX) GFX->send(event);
}

void disconnectViz() {
    if (GFX) GFX->disconnect();
}

std::string convertTableToCondensedString(std::initializer_list<double> numbers) {
    std::string str;
    for (const double num : numbers) {
        char buf[350];
        std::snprintf(buf, sizeof buf, "%.1f", num);
        if (!str.empty()) str += "/";
        str += buf;
    }
    return str;
}

static void registerCallbacks() {
    if (!GFX) return;
    GFX->on("connect", [](const Value&) {
        TickerControl::send();
        BrandingControl::send();
        connectedToViz = true;
    });

    GFX->on("disconnect", [](const Value&) { connectedToViz = false; });
}

static void connectViz() {
    auto client = std::make_unique<bb::Client>();
    std::string connectError;
    if (!client->connect(Settings::ip(), 10655, connectError)) {
        client.reset();
        showErrorPopup("Connection Error", "Couldn't connect to Viz2.0: \n" + connectError);
    }
    GFX = std::move(client);
    registerCallbacks();
}

static void imguiInit() {
    ImGui::CreateContext();
    ImGui_ImplSDL2_InitForOpenGL(bb::window(), bb::glContext());
    ImGui_ImplOpenGL2_Init();

    ImGuiIO& imio = ImGui::GetIO();

    // same imgui.ini as cimgui's love binding
    static const std::string iniFilename = bb::fs::saveDir() + "imgui.ini";
    imio.IniFilename = iniFilename.c_str();

    imio.ConfigWindowsMoveFromTitleBarOnly = true;

    // Set imgui font
    ImFontConfig config;
    config.FontDataOwnedByAtlas = false;

    const float font_size = 18;
    static std::string content, contentBold;  // the atlas keeps pointing at these
    content = bb::fs::read("fonts/segoeui/segoeui.ttf").value_or("");
    contentBold = bb::fs::read("fonts/segoeui/segoeuib.ttf").value_or("");
    auto addFont = [&](std::string& data, float size) -> ImFont* {
        if (data.size() <= 100) return nullptr;  // missing file: ImGui's default font is used
        return imio.Fonts->AddFontFromMemoryTTF(&data[0], static_cast<int>(data.size()), size, &config);
    };
    ImFont* newfont = addFont(content, font_size);
    ScriptEditorFont = addFont(content, 22);
    NCSEditorFont = addFont(content, 25);
    TitleFont = addFont(contentBold, 18);
    TimingsFont = addFont(contentBold, 45);
    imio.FontDefault = newfont;

    ImGuiStyle& style = ImGui::GetStyle();
    const float hspacing = 8;
    const float vspacing = 6;
    imio.ConfigFlags = 0;  // the Lua only asks for docking, which this ImGui build does not have

    style.DisplaySafeAreaPadding = ImVec2(0, 0);
    style.WindowPadding = ImVec2(hspacing / 2, vspacing);
    style.FramePadding = ImVec2(hspacing, vspacing);
    style.ItemSpacing = ImVec2(hspacing, vspacing);
    style.ItemInnerSpacing = ImVec2(hspacing, vspacing);
    style.IndentSpacing = 20.0f;

    style.WindowRounding = 0;
    style.FrameRounding = 0;

    style.WindowBorderSize = 1;
    style.FrameBorderSize = 1;
    style.PopupBorderSize = 1;

    style.ScrollbarSize = 20;
    style.ScrollbarRounding = 0;
    style.GrabMinSize = 5;
    style.GrabRounding = 0;

    const ImVec4 white(0, 0, 0, 1);
    const ImVec4 transparent(1, 1, 1, 0);
    const ImVec4 darker(1, 1, 1, 0.5f);

    const ImVec4 background(0.05f, 0.05f, 0.05f, 1);
    const ImVec4 text(0.9f, 0.9f, 0.9f, 1);
    const ImVec4 border(0.4f, 0.4f, 0.4f, 1);
    const ImVec4 grab(0.31f, 0.31f, 0.31f, 1);
    const ImVec4 header(0.14f, 0.14f, 0.14f, 1);
    const ImVec4 active(0, 0.47f, 0.84f, 1);
    const ImVec4 hover(0, 0.47f, 0.84f, 0.2f);
    const ImVec4 tab(12 / 255.0f, 20 / 255.0f, 84 / 255.0f, 1);

    style.Colors[ImGuiCol_Text] = text;
    style.Colors[ImGuiCol_WindowBg] = background;
    style.Colors[ImGuiCol_ChildBg] = background;
    style.Colors[ImGuiCol_PopupBg] = white;
    style.Colors[ImGuiCol_TitleBg] = header;
    style.Colors[ImGuiCol_TitleBgActive] = white;
    style.Colors[ImGuiCol_TitleBgCollapsed] = header;
    style.Colors[ImGuiCol_TableHeaderBg] = header;
    style.Colors[ImGuiCol_Tab] = white;
    style.Colors[ImGuiCol_TabHovered] = hover;
    style.Colors[ImGuiCol_TabSelected] = tab;  // TabActive

    style.Colors[ImGuiCol_Border] = border;
    style.Colors[ImGuiCol_BorderShadow] = transparent;

    style.Colors[ImGuiCol_Button] = header;
    style.Colors[ImGuiCol_ButtonHovered] = hover;
    style.Colors[ImGuiCol_ButtonActive] = active;

    style.Colors[ImGuiCol_FrameBg] = white;
    style.Colors[ImGuiCol_FrameBgHovered] = hover;
    style.Colors[ImGuiCol_FrameBgActive] = active;

    style.Colors[ImGuiCol_MenuBarBg] = header;
    style.Colors[ImGuiCol_Header] = header;
    style.Colors[ImGuiCol_HeaderHovered] = hover;
    style.Colors[ImGuiCol_HeaderActive] = active;

    style.Colors[ImGuiCol_CheckMark] = text;
    style.Colors[ImGuiCol_SliderGrab] = grab;
    style.Colors[ImGuiCol_SliderGrabActive] = darker;

    style.Colors[ImGuiCol_ScrollbarBg] = header;
    style.Colors[ImGuiCol_ScrollbarGrab] = grab;
    style.Colors[ImGuiCol_ScrollbarGrabHovered] = hover;
    style.Colors[ImGuiCol_ScrollbarGrabActive] = active;

    SDL_SetWindowTitle(bb::window(), "VizHelper");
}

// love.draw
static void drawUI() {
    int width = 0, height = 0;
    SDL_GetWindowSize(bb::window(), &width, &height);
    const float w = static_cast<float>(width), h = static_cast<float>(height);

    ImGui::Begin("VizHelper Hub", nullptr,
                 ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus);
    ImGui::SetWindowSize(ImVec2(w, 1));
    ImGui::SetWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImVec2(500, h - 80));
    ImGui::Begin("VizHelper Main", nullptr,
                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoTitleBar |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoBringToFrontOnFocus);

    ImGui::SetWindowPos(ImVec2(30, 50));

    ImGui::TextUnformatted("Welcome to VizHelper");
    ImGui::Separator();
    if (ImGui::Button("Aston\nControl", ImVec2(100, 100))) AstonControl::show();
    ImGui::SameLine();
    if (ImGui::Button("Ticker Control", ImVec2(100, 100))) TickerControl::show();
    ImGui::SameLine();
    if (ImGui::Button("Branding\nControl", ImVec2(100, 100))) BrandingControl::show();
    ImGui::SameLine();
    if (ImGui::Button("Headline\nControl", ImVec2(100, 100))) HeadlineControl::show();

    if (ImGui::Button("Title Control", ImVec2(100, 100))) {
        ImGui::SetNextWindowPos(ImVec2(500, 120));
        TitleControl::show();
    }
    ImGui::SameLine();
    if (ImGui::Button("Live Bug\nControl", ImVec2(100, 100))) {
        ImGui::SetNextWindowPos(ImVec2(500, 120));
        showLiveCon = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Testing area", ImVec2(100, 100))) {
        ImGui::SetNextWindowPos(ImVec2(500, 120));
        TestingArea::show();
    }

    const char* connectText = connectedToViz ? "Connected to Viz2.0" : "Connect to Viz2.0";
    ImGui::PushStyleColor(ImGuiCol_Button, connectedToViz ? ImVec4(0, 0.5f, 0, 1) : ImVec4(0.5f, 0, 0, 1));
    if (ImGui::Button(connectText)) {
        if (!connectedToViz) connectViz();
        else disconnectViz();
    }
    ImGui::PopStyleColor();

    ImGui::SameLine();
    ImGui::SetCursorPosX(ImGui::GetCursorStartPos().x);  // the older ImGui ran this line across the window

    ImGui::Separator();

    ImGui::TextUnformatted("BETA - A MUCH EASIER AND CLEANER VERSION IS IN DEVELOPMENT");

    ImGui::SetCursorPosY(h - 140);
    const bool gear = gearIcon ? ImGui::ImageButton("gearicon", textureId(gearIcon), ImVec2(29, 25))
                               : ImGui::Button("gearicon");
    if (gear) {
        ImGui::SetNextWindowPos(ImVec2(200, 220));
        Settings::show();
    }
    ImGui::End();

    if (TitleControl::shouldShow) TitleControl::draw();

    if (TestingArea::shouldShow) TestingArea::draw();

    if (AstonControl::shouldShow) AstonControl::draw();

    if (HeadlineControl::shouldShow) HeadlineControl::draw();

    if (showLiveCon) {
        ImGui::Begin("Live Control", &showLiveCon, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoResize);
        ImGui::SetWindowSize(ImVec2(800, 400));

        ImGui::TextUnformatted("Control live straps");

        // Drop down
        ImGui::Separator();
        ImGui::Separator();

        ImGui::PushFont(TimingsFont);
        ImGui::TextUnformatted("Live Bug");
        ImGui::PopFont();
        ImGui::TextUnformatted("Location");
        ImGui::SameLine();
        ImGui::InputText("###liveBug1", liveBugText, 1024);

        ImGui::Checkbox("Live###LiveCheckbox", &liveBugLive);
        ImGui::SameLine();
        ImGui::Checkbox("Show Time###TimeLiveCheckbox", &liveBugShowTime);

        ImGui::TextUnformatted("Side");
        ImGui::SameLine();
        ImGui::Combo("###liveBugSide", &liveBugSide, "Left\0Right\0Both\0");

        if (liveBugShowTime) {
            ImGui::InputInt("Offset in hours###liveOffsetInput", &liveBugTimeOffset, 1, 2);

            if (liveBugTimeOffset < -12) liveBugTimeOffset = -12;
            if (liveBugTimeOffset > 12) liveBugTimeOffset = 12;
        }

        if (ImGui::Button("Show Bug")) {
            const std::string prefix = liveBugLive ? "LIVE   " : "";
            const std::string text = prefix + liveBugText;
            // The right hand bug of "Both" has its own location
            const Value text2 = liveBugSide == 2 ? Value(prefix + liveBugText2) : Value();
            static const char* const sides[] = {"left", "right", "both"};
            const char* side = sides[liveBugSide];
            if (!liveBugShowTime) {
                sendRequest(request("Show-PlaceName", {{"Text", text}, {"Text2", text2}, {"Side", side}}));
            } else {
                sendRequest(request("Show-PlaceNameWithTime",
                                    {{"Text", text}, {"Text2", text2}, {"Offset", liveBugTimeOffset}, {"Side", side}}));
            }
        }

        ImGui::SameLine();

        if (ImGui::Button("Hide Bug")) sendRequest(request("Hide-PlaceName"));
        ImGui::End();
    }

    if (TickerControl::shouldShow) TickerControl::draw();

    if (BrandingControl::shouldShow) BrandingControl::draw();

    if (LogoControl::shouldShow) LogoControl::draw();

    if (showError) {
        const char* title = errorTitle.empty() ? "Error" : errorTitle.c_str();  // ImGui wants a name
        ImGui::OpenPopup(title);
        const ImVec2 center(w / 2, h / 2);
        ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));

        if (ImGui::BeginPopupModal(title, nullptr,
                                   ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                                       ImGuiWindowFlags_NoMove)) {
            ImGui::TextUnformatted(errorMessage.c_str());

            ImGui::Separator();
            if (ImGui::Button("OK", ImVec2(120, 0))) {
                ImGui::CloseCurrentPopup();
                showError = false;
            }
            ImGui::EndPopup();
        }
    }

    if (Settings::shouldShow) Settings::draw();

    ImGui::End();
}

int main(int, char**) {
    SDL_SetMainReady();

    bb::AppConfig conf;
    conf.title = "VizHelper BETA";
    conf.identity = "VizHelper";
    conf.width = 1280;
    conf.height = 720;
    conf.resizable = true;
    // Own taskbar identity, so Windows does not group VizHelper with Viz2.0
    conf.appId = L"beebViz.VizHelper";
    if (!bb::init(conf)) {
        bb::errorBox("Error", "Couldn't start VizHelper.");
        return 1;
    }

    // the order of the requires in main.lua
    AstonControl::init();
    TickerControl::init();
    BrandingControl::init();
    gearIcon = bb::gfx::image("assets/gear.png");
    Settings::init();
    connectViz();

    imguiInit();
    SDL_EventState(SDL_DROPFILE, SDL_ENABLE);

    bb::Loop loop;
    loop.clearA = 1;
    loop.update = [](double) {
        if (GFX) GFX->update();
        Fetch::update();
    };
    loop.draw = [] {
        // the whole ImGui frame is here, so that a skipped draw never leaves a frame open
        ImGui_ImplOpenGL2_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();
        drawUI();
        ImGui::Render();
        ImGui_ImplOpenGL2_RenderDrawData(ImGui::GetDrawData());
    };
    loop.event = [](const SDL_Event& e) {
        ImGui_ImplSDL2_ProcessEvent(&e);
        if (e.type == SDL_DROPFILE && e.drop.file) {
            LogoControl::dropped(e.drop.file);
            SDL_free(e.drop.file);
        }
    };
    bb::run(loop);

    // love.quit
    AstonControl::save();
    BrandingControl::save();
    GFX.reset();
    ImGui_ImplOpenGL2_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    return 0;
}
