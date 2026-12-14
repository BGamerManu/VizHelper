// modules/ticker_control.lua
#include <algorithm>
#include <cstdio>

#include "helper.hpp"

namespace TickerControl {

// What a row of "My text" is: its ticker code, what the row is called in the list, and whether it carries text
struct Kind {
    const char *code, *label;
    bool text;
};
static const Kind KINDS[] = {
    {"!hh", "HEADLINES label", false},
    {"!h", "Headline", true},
    {"!bb", "BREAKING label", false},
    {"!b", "Breaking story", true},
    {"!ii", "INTERACTIVE label", false},
    {"!i", "Interactive message", true},
};
static const char KIND_LIST[] = "HEADLINES label\0Headline\0BREAKING label\0Breaking story\0INTERACTIVE label\0Interactive message\0";

static const int MAX_TEXT = 512;

static int nextId = 0;
struct Row {
    int id, kind;
    char text[MAX_TEXT];
};
static std::vector<Row> rows;

static Row newRow(int kind, const std::string& text = "") {
    Row row{++nextId, kind, {}};
    std::snprintf(row.text, MAX_TEXT, "%s", text.c_str());
    return row;
}

// Same format as ticker.txt and the Viz2.0 GetTickerText request: one coded line per row
static std::string toText() {
    std::string out;
    for (const Row& row : rows) {
        const Kind& kind = KINDS[row.kind];
        if (kind.text && !row.text[0]) continue;
        if (!out.empty()) out += '\n';
        out += kind.code;
        if (kind.text) out += std::string(" ") + row.text;
    }
    return out;
}

static void fromText(const std::string& text) {
    rows.clear();
    for (size_t a = text.find_first_not_of("\r\n"); a != std::string::npos;) {
        const size_t b = text.find_first_of("\r\n", a);
        const std::string line = text.substr(a, b == std::string::npos ? b : b - a);
        for (int kind = 0; kind < 6; kind++) {
            const std::string code = KINDS[kind].code;
            if (KINDS[kind].text && line.compare(0, code.size() + 1, code + " ") == 0) {
                rows.push_back(newRow(kind, line.substr(code.size() + 1)));
                break;
            } else if (!KINDS[kind].text && line.compare(0, code.size(), code) == 0) {
                rows.push_back(newRow(kind));
                break;
            }
        }
        a = text.find_first_not_of("\r\n", b);
    }
}

// Adds a row at the end, with its section label first when the list is not already in that section
static void addRow(int kind) {
    const int label = kind - 1;  // the section label that goes with each text kind (1, 3, 5)
    int current = -1;
    for (auto row = rows.rbegin(); row != rows.rend(); ++row) {
        if (!KINDS[row->kind].text) {
            current = row->kind;
            break;
        }
    }
    if (current != label) rows.push_back(newRow(label));
    rows.push_back(newRow(kind));
}

bool shouldShow = false;
static char defaultTickerText[1024] = "bbc.co.uk/news";

static bool usingRSS = false;
static int rssFeed = 0;
static int rssLimit = 0;

// Changes in the list that are not on air yet
static bool dirty = false;

static void sendWires() {
    Value lines = Value::table();
    for (const std::string& line : Wires::wireData) lines.push(line);
    sendRequest(request("GetTickerTextTable", {{"Limit", rssLimit}, {"Text", lines}, {"DefaultText", defaultTickerText}}));
}

static void sendText() {
    sendRequest(request("GetTickerText", {{"Text", toText()}, {"DefaultText", defaultTickerText}}));
}

// Puts the ticker text (own lines or RSS, whichever is picked) on air, and keeps the own lines for the next start
void send() {
    if (usingRSS) {
        sendWires();
    } else {
        sendText();
        bb::fs::write("ticker.txt", toText());
    }
    dirty = false;
}

void init() {
    // Check if ticker.txt exists
    auto saved = bb::fs::read("ticker.txt");
    if (!saved) {
        saved = "!hh\n!h Edit the text in VizHelper\n!ii\n!i Edit the text in VizHelper";
        bb::fs::write("ticker.txt", *saved);
    }
    fromText(*saved);

    // The headlines of a feed arrive some time after it was picked
    Wires::onUpdate = [] {
        if (usingRSS) sendWires();
    };
    Wires::fetch(1);
}

void show() { shouldShow = true; }

static bool colorButton(const char* label, float r, float g, float b, const ImVec2& size) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(r, g, b, 1));
    const bool clicked = ImGui::Button(label, size);
    ImGui::PopStyleColor();
    return clicked;
}

void draw() {
    ImGui::Begin("Ticker Control", &shouldShow, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoResize);
    ImGui::SetWindowSize(ImVec2(760, 560));

    ImGui::PushFont(TimingsFont);
    ImGui::Text("Ticker");
    ImGui::PopFont();

    if (colorButton("Ticker ON", 0, 0.5f, 0, ImVec2(160, 36))) sendRequest(request("ResumeTicker"));
    ImGui::SameLine();
    if (colorButton("Ticker OFF", 0.55f, 0, 0, ImVec2(160, 36))) sendRequest(request("KillTicker", {{"Text", defaultTickerText}}));
    ImGui::SameLine();
    ImGui::TextDisabled("OFF leaves only the default text");

    ImGui::Separator();

    ImGui::Text("Default text");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(300);
    if (ImGui::InputText("###defaultTickerText", defaultTickerText, 1024)) dirty = true;

    ImGui::Text("Source");
    ImGui::SameLine();
    if (ImGui::RadioButton("My text###srcOwn", !usingRSS) && usingRSS) {
        usingRSS = false;
        sendText();
    }
    ImGui::SameLine();
    if (ImGui::RadioButton("RSS feed###srcRss", usingRSS) && !usingRSS) {
        usingRSS = true;
        sendWires();
    }

    ImGui::Separator();

    if (usingRSS == false) {
        ImGui::BeginChild("###tickerRows", ImVec2(0, 300), ImGuiChildFlags_Borders);
        if (rows.empty()) ImGui::TextDisabled("Nothing here yet: add a headline below.");

        int remove = 0, up = 0, down = 0;  // 1-based row, 0 = none
        int i = 0;
        for (Row& row : rows) {
            i++;
            const Kind& kind = KINDS[row.kind];
            ImGui::PushID(row.id);

            ImGui::SetNextItemWidth(190);
            if (comboPick("###kind", &row.kind, KIND_LIST)) dirty = true;
            ImGui::SameLine();
            if (kind.text) {
                ImGui::SetNextItemWidth(330);
                if (ImGui::InputTextWithHint("###text", "Text", row.text, MAX_TEXT)) dirty = true;
            } else {
                ImGui::SetNextItemWidth(330);
                ImGui::TextDisabled("(label shown for 3 s)");
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Up")) up = i;
            ImGui::SameLine();
            if (ImGui::SmallButton("Dn")) down = i;
            ImGui::SameLine();
            if (ImGui::SmallButton("X")) remove = i;

            ImGui::PopID();
        }

        if (remove) rows.erase(rows.begin() + (remove - 1));
        if (up > 1) std::swap(rows[up - 1], rows[up - 2]);
        if (down && down < (int)rows.size()) std::swap(rows[down - 1], rows[down]);
        if (remove || up || down) dirty = true;
        ImGui::EndChild();

        ImGui::Text("Add");
        ImGui::SameLine();
        if (ImGui::Button("+ Headline")) {
            addRow(1);
            dirty = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("+ Breaking story")) {
            addRow(3);
            dirty = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("+ Interactive message")) {
            addRow(5);
            dirty = true;
        }
    } else {
        ImGui::Text("Feed");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(300);
        if (comboPick("###rssFeedList", &rssFeed, Wires::feedNames.c_str())) Wires::fetch(rssFeed + 1);
        ImGui::TextUnformatted(Wires::status.c_str());

        ImGui::Text("Show at most");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(120);
        if (ImGui::InputInt("headlines (0 = all)###tickerLimit", &rssLimit, 1, 2)) {
            rssLimit = std::max(0, std::min(rssLimit, (int)Wires::wireData.size()));
            sendWires();
        }
    }

    ImGui::Separator();

    if (usingRSS == false) {
        if (colorButton("Apply to ticker", 0, 0.35f, 0.7f, ImVec2(200, 36))) send();
        ImGui::SameLine();
        if (dirty) {
            ImGui::TextColored(ImVec4(1, 0.7f, 0.2f, 1), "Changes not on air yet");
        } else {
            ImGui::TextDisabled("On air");
        }
    } else {
        ImGui::TextDisabled("RSS headlines go on air by themselves.");
    }
    ImGui::End();
}

}  // namespace TickerControl
