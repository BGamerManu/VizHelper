// wires.lua: the news feeds, with the small XML reader that replaces xml2lua + xmlhandler/tree.
#include "helper.hpp"

#include <cctype>
#include <cstring>

namespace Wires {

// Name shown in the Ticker Control dropdown, address of the feed
const std::vector<Feed> feeds = {
    {"BBC News UK", "https://feeds.bbci.co.uk/news/uk/rss.xml"},
    {"BBC World", "https://feeds.bbci.co.uk/news/world/rss.xml"},
    {"BBC News Top Stories", "https://feeds.bbci.co.uk/news/rss.xml"},
    {"Sky News", "https://feeds.skynews.com/feeds/rss/home.xml"},
    {"The Guardian World", "https://www.theguardian.com/world/rss"},
    {"Al Jazeera", "https://www.aljazeera.com/xml/rss/all.xml"},
    {"DW (Deutsche Welle)", "https://rss.dw.com/rdf/rss-en-all"},
    {"France 24", "https://www.france24.com/en/rss"},
    {"NPR", "https://feeds.npr.org/1001/rss.xml"},
    {"The New York Times", "https://rss.nytimes.com/services/xml/rss/nyt/HomePage.xml"},
    {"ANSA (Italiano)", "https://www.ansa.it/sito/ansait_rss.xml"},
    {"la Repubblica (Italiano)", "https://www.repubblica.it/rss/homepage/rss2.0.xml"},
};

// The Combo string of the feeds
std::string feedNames = [] {
    std::string names;
    for (const Feed& feed : feeds) {
        names += feed.name;
        names += '\0';
    }
    return names;
}();

std::vector<std::string> wireData;
std::string status = "Loading...";
std::function<void()> onUpdate;  // called when new headlines arrived

static int requested = 0;

namespace {

struct Node {
    std::string name;
    bool attr = false;      // has attributes
    int ntext = 0;          // number of text / CDATA pieces
    std::string text;       // the first one
    std::vector<int> kids;  // indices into the node list
};

// xmlhandler/tree turns an element with exactly one text and no attributes into a plain string
bool isString(const Node& n) { return n.ntext == 1 && !n.attr; }

bool isSpace(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }

void addText(Node& n, std::string text) {
    if (n.ntext++ == 0) n.text = std::move(text);
}

void replaceAll(std::string& s, const char* from, const char* to) {
    const size_t fromLen = std::strlen(from), toLen = std::strlen(to);
    std::string out;
    size_t last = 0;
    for (size_t p = s.find(from); p != std::string::npos; p = s.find(from, last)) {
        out.append(s, last, p - last).append(to, toLen);
        last = p + fromLen;
    }
    if (last == 0) return;
    out.append(s, last, std::string::npos);
    s.swap(out);
}

// Replaces every "&#<digits>;" (hex: "&#x<hex digits>;") with what `fn` makes of the number; fn false keeps it
template <class Fn>
void replaceNumeric(std::string& s, bool hex, Fn fn) {
    const char* head = hex ? "&#x" : "&#";
    const size_t headLen = hex ? 3 : 2;
    std::string out;
    size_t last = 0;
    for (size_t p = s.find(head); p != std::string::npos; p = s.find(head, p + 1)) {
        size_t q = p + headLen;
        unsigned long value = 0;
        for (; q < s.size(); ++q) {
            const char c = s[q];
            int d;
            if (c >= '0' && c <= '9') d = c - '0';
            else if (hex && c >= 'a' && c <= 'f') d = c - 'a' + 10;
            else if (hex && c >= 'A' && c <= 'F') d = c - 'A' + 10;
            else break;
            if (value < 100000000UL) value = value * (hex ? 16 : 10) + d;  // saturates, only small values matter
        }
        if (q == p + headLen || q >= s.size() || s[q] != ';') continue;
        std::string repl;
        if (!fn(value, repl)) continue;
        out.append(s, last, p - last).append(repl);
        last = q + 1;
        p = q;
    }
    if (last == 0) return;
    out.append(s, last, std::string::npos);
    s.swap(out);
}

// xmlparser's parseEntities. LuaJIT walks its table in a random order each run: &amp; last is used here.
std::string expandEntities(std::string s) {
    if (s.find('&') == std::string::npos) return s;
    auto byteChar = [](unsigned long n, std::string& out) {
        if (n >= 256) return false;
        out.assign(1, static_cast<char>(n));  // quirk: 128..255 become a single Latin-1 byte
        return true;
    };
    replaceAll(s, "&quot;", "\"");
    replaceAll(s, "&apos;", "'");
    replaceAll(s, "&lt;", "<");
    replaceNumeric(s, false, byteChar);
    replaceAll(s, "&gt;", ">");
    replaceNumeric(s, true, byteChar);
    replaceAll(s, "&amp;", "&");
    return s;
}

// true if the tag text after the name holds at least one name="value" or name='value'
bool hasAttributes(const std::string& body, size_t from) {
    for (size_t eq = body.find('=', from); eq != std::string::npos; eq = body.find('=', eq + 1)) {
        size_t a = eq;
        while (a > from && isSpace(body[a - 1])) --a;
        if (a == from) continue;
        const unsigned char before = static_cast<unsigned char>(body[a - 1]);
        if (!(std::isalnum(before) || before == '-' || before == ':' || before == '_')) continue;
        size_t b = eq + 1;
        while (b < body.size() && isSpace(body[b])) ++b;
        if (b < body.size() && (body[b] == '"' || body[b] == '\'') && body.find(body[b], b + 1) != std::string::npos)
            return true;
    }
    return false;
}

// nodes[0] is the root. false on anything xml2lua would refuse. Feeds are untrusted: no recursion, bounded depth.
bool parseXml(const std::string& xml, std::vector<Node>& nodes) {
    const size_t npos = std::string::npos, maxDepth = 256;
    nodes.assign(1, Node());
    std::vector<int> stack{0};
    size_t pos = 0;

    // text before the first element (a BOM for instance) makes xml2lua fail when that element closes
    auto closed = [&] { return !(stack.size() == 1 && nodes[0].ntext == 1); };
    auto startsAt = [&](size_t at, const char* s) { return xml.compare(at, std::strlen(s), s) == 0; };
    auto skipPast = [&](size_t from, const char* end) {
        const size_t e = xml.find(end, from);
        if (e == npos) return false;
        pos = e + std::strlen(end);
        return true;
    };

    for (;;) {
        const size_t lt = xml.find('<', pos);
        if (lt == npos) {
            for (size_t i = pos; i < xml.size(); ++i)
                if (!isSpace(xml[i])) return false;
            return stack.size() == 1;
        }

        size_t a = pos, b = lt;
        while (a < b && isSpace(xml[a])) ++a;
        while (b > a && isSpace(xml[b - 1])) --b;
        if (b > a) addText(nodes[stack.back()], expandEntities(xml.substr(a, b - a)));

        if (startsAt(lt, "<!--")) {
            if (!skipPast(lt + 4, "-->")) return false;
        } else if (startsAt(lt, "<![CDATA[")) {
            const size_t e = xml.find("]]>", lt + 9);
            if (e == npos) return false;
            addText(nodes[stack.back()], xml.substr(lt + 9, e - lt - 9));
            pos = e + 3;
        } else if (startsAt(lt, "<?")) {
            // the XML declaration must be the very first thing
            if (startsAt(lt, "<?xml") && lt + 5 < xml.size() && isSpace(xml[lt + 5]) && lt != 0) return false;
            if (!skipPast(lt + 2, "?>")) return false;
        } else if (startsAt(lt, "<!DOCTYPE")) {
            size_t i = lt + 9;
            while (i < xml.size() && xml[i] != '>' && xml[i] != '[') ++i;
            if (i < xml.size() && xml[i] == '[') i = xml.find(']', i);
            if (i >= xml.size() || !skipPast(i, ">")) return false;
        } else {
            size_t i = lt + 1;
            const bool closing = i < xml.size() && xml[i] == '/';
            if (closing) ++i;
            size_t j = i;
            char last = 0;  // last non blank character: a quote only opens a value after '='
            for (; j < xml.size() && xml[j] != '>'; ++j) {
                if ((xml[j] == '"' || xml[j] == '\'') && last == '=') {
                    j = xml.find(xml[j], j + 1);
                    if (j == npos) return false;
                }
                if (!isSpace(xml[j])) last = xml[j];
            }
            if (j >= xml.size()) return false;
            pos = j + 1;

            std::string body = xml.substr(i, j - i);
            const bool selfClosing = !body.empty() && body.back() == '/';
            if (selfClosing) body.pop_back();
            size_t n = 0;
            while (n < body.size() && !isSpace(body[n])) ++n;
            const std::string name = body.substr(0, n);
            const bool attr = hasAttributes(body, n);

            if (closing) {
                if (attr || stack.size() == 1 || nodes[stack.back()].name != name) return false;
                stack.pop_back();
                if (!closed()) return false;
            } else {
                if (stack.size() > maxDepth) return false;
                Node node;
                node.name = name;
                node.attr = attr;
                nodes[stack.back()].kids.push_back(static_cast<int>(nodes.size()));
                nodes.push_back(std::move(node));
                if (selfClosing) {
                    if (!closed()) return false;
                } else {
                    stack.push_back(static_cast<int>(nodes.size()) - 1);
                }
            }
        }
    }
}

std::vector<const Node*> childrenNamed(const std::vector<Node>& nodes, const Node* parent, const char* name) {
    std::vector<const Node*> list;
    if (parent && !isString(*parent))
        for (int k : parent->kids)
            if (nodes[k].name == name) list.push_back(&nodes[k]);
    return list;
}

// parent.name when it is a single element
const Node* only(const std::vector<Node>& nodes, const Node* parent, const char* name) {
    const auto list = childrenNamed(nodes, parent, name);
    return list.size() == 1 ? list[0] : nullptr;
}

std::string plain(const std::string& raw) {
    std::string text;
    for (size_t i = 0; i < raw.size();) {  // gsub("<[^>]*>", "")
        if (raw[i] == '<') {
            const size_t gt = raw.find('>', i + 1);
            if (gt != std::string::npos) {
                i = gt + 1;
                continue;
            }
            text.append(raw, i, std::string::npos);
            break;
        }
        text += raw[i++];
    }
    replaceNumeric(text, false, [](unsigned long n, std::string& out) {
        out.assign(1, n < 128 ? static_cast<char>(n) : '\'');
        return true;
    });
    replaceAll(text, "&quot;", "\"");
    replaceAll(text, "&apos;", "'");
    replaceAll(text, "&lt;", "<");
    replaceAll(text, "&gt;", ">");
    replaceAll(text, "&amp;", "&");

    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        if (!isSpace(text[i])) out += text[i];
        else if (i == 0 || !isSpace(text[i - 1])) out += ' ';
    }
    if (!out.empty() && out.front() == ' ') out.erase(0, 1);
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

// RSS 2.0 (rss.channel.item) and RSS 1.0 (rdf:RDF.item)
bool titlesOf(const std::string& xml, std::vector<std::string>& titles) {
    std::vector<Node> nodes;
    if (!parseXml(xml, nodes)) return false;
    const Node* root = &nodes[0];
    auto items = childrenNamed(nodes, only(nodes, only(nodes, root, "rss"), "channel"), "item");
    if (items.empty()) items = childrenNamed(nodes, only(nodes, root, "rdf:RDF"), "item");
    if (items.empty()) return false;
    // a feed whose only item is bare text stops the Lua version with an error
    if (items.size() == 1 && isString(*items[0])) return false;

    for (const Node* item : items) {
        const Node* title = only(nodes, item, "title");
        if (title && isString(*title) && !title->text.empty()) titles.push_back(plain(title->text));
    }
    return true;
}

}  // namespace

// Loads feed number i (1 based)
void fetch(int i) {
    if (i < 1 || i > static_cast<int>(feeds.size())) return;
    const Feed& feed = feeds[i - 1];
    status = std::string("Loading ") + feed.name + "...";
    wireData.clear();
    requested = i;

    Fetch::get(feed.url, 0, [i](bool ok, const std::string& body, const std::string& error) {
        if (requested != i) return;  // another feed was picked meanwhile
        const std::string name = feeds[i - 1].name;
        std::vector<std::string> titles;
        if (!ok || !titlesOf(body, titles)) {
            status = "Could not read " + name + ": " + (error.empty() ? "not an RSS feed" : error);
            return;
        }
        status = name + ": " + std::to_string(titles.size()) + " headlines";
        wireData = std::move(titles);
        if (onUpdate) onUpdate();
    });
}

}  // namespace Wires
