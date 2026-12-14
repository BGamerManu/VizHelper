// Port of lib/svg.lua. A small SVG rasterizer: svgRender(text, maxSide, out, error) -> RGBA picture cropped to the
// drawing. Shapes are scan converted (4 sub-scanlines per pixel, exact horizontal coverage).
// shortcut: no text, images, filters, masks, clip paths, markers or dashed strokes, gradients become their average
// colour, group opacity is multiplied into each child. Upgrade when a logo needs one of them.
// The input is untrusted (disk, Wikimedia Commons): all parsing is iterative or depth bounded, and WORK_LIMIT caps the
// drawing (where the Lua would freeze or run out of memory, this one answers "too complex").
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "helper.hpp"

namespace {

using std::string;
using std::string_view;
constexpr size_t npos = string_view::npos;
constexpr double PI = 3.14159265358979323846;
const char* const TOO_COMPLEX = "This SVG is too complex to draw";

// shortcut: one budget for everything (1 unit = 1 pixel of a shape's box; about a few seconds in total).
// Raise it if a real logo is refused.
constexpr double WORK_LIMIT = 1e9;
constexpr double COST_BYTE = 4, COST_RULE = 4, COST_CROSSING = 100, COST_POINT = 800;
constexpr size_t MAX_STYLE_BYTES = 4 * 1024 * 1024;  // <style> text (unclosed <style> tags would copy it over and over)

// ------------------------------------------------------------------------------------------------- characters

bool isSpace(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }  // %s
bool isDigit(char c) { return c >= '0' && c <= '9'; }
bool isAlpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool isAlnum(char c) { return isAlpha(c) || isDigit(c); }
bool isHex(char c) { return isDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
bool isNameChar(char c) { return isAlnum(c) || c == '_' || c == ':' || c == '.' || c == '-'; }
bool isWordDash(char c) { return isAlnum(c) || c == '_' || c == '-'; }  // [%w_%-]
size_t skipSpace(string_view s, size_t i) {
    while (i < s.size() && isSpace(s[i])) i++;
    return i;
}
bool startsWith(string_view s, size_t at, string_view what) { return s.compare(at, what.size(), what) == 0; }
string_view trim(string_view s) {
    size_t a = 0, b = s.size();
    while (a < b && isSpace(s[a])) a++;
    while (b > a && isSpace(s[b - 1])) b--;
    return s.substr(a, b - a);
}

// tonumber()
std::optional<double> toNumber(string_view v) {
    string s(trim(v));
    if (s.empty() || s.find('\0') != npos) return std::nullopt;
    char* end = nullptr;
    double n = std::strtod(s.c_str(), &end);
    if (end != s.c_str() + s.size()) return std::nullopt;
    return n;
}

// ------------------------------------------------------------------------------------------------- XML

struct Decl {
    string key, value;
};
using Decls = std::vector<Decl>;

// Elements are {name, attr, children, text}; text only matters for <style>
struct El {
    string name;
    std::map<string, string> attr;
    std::vector<El*> children;
    string text;
    bool hasText = false;
    // Filled once the document is read
    Decls style;              // declarations of the style attribute
    std::set<string> classes;
    double cost = 0;          // bytes of the attributes

    const string* get(const char* key) const {
        auto it = attr.find(key);
        return it == attr.end() ? nullptr : &it->second;
    }
};

string unescape(string_view s) {
    string out;
    size_t n = s.size();
    for (size_t i = 0; i < n;) {
        if (s[i] != '&') {
            out += s[i++];
            continue;
        }
        size_t j = i + 1;
        if (j < n && s[j] == '#') j++;
        size_t k = j;
        while (k < n && isAlnum(s[k])) k++;
        if (k == j || k >= n || s[k] != ';') {
            out += s[i++];
            continue;
        }
        string_view e = s.substr(i + 1, k - i - 1);
        if (e == "amp") out += '&';
        else if (e == "lt") out += '<';
        else if (e == "gt") out += '>';
        else if (e == "quot") out += '"';
        else if (e == "apos") out += '\'';
        else {
            int code = -1;
            int base = 0;
            size_t from = 0;
            if (e.size() > 2 && e[0] == '#' && e[1] == 'x') base = 16, from = 2;
            else if (e.size() > 1 && e[0] == '#') base = 10, from = 1;
            if (base) {
                code = 0;
                for (size_t d = from; d < e.size(); d++) {
                    char c = e[d];
                    if (!(base == 16 ? isHex(c) : isDigit(c))) {
                        code = -1;
                        break;
                    }
                    int v = isDigit(c) ? c - '0' : (c | 32) - 'a' + 10;
                    code = std::min(1000, code * base + v);
                }
            }
            out += code >= 0 && code < 128 ? static_cast<char>(code) : '?';
        }
        i = k + 1;
    }
    return out;
}

string removeAll(string_view s, string_view what) {
    string out;
    size_t pos = 0;
    for (size_t f; (f = s.find(what, pos)) != npos; pos = f + what.size()) out.append(s.substr(pos, f - pos));
    out.append(s.substr(pos));
    return out;
}

// arena[0] is the "#root" element
bool parseXML(string_view s, std::deque<El>& arena, string& error) {
    arena.emplace_back();
    arena.back().name = "#root";
    std::vector<El*> stack{&arena.back()};
    size_t pos = 0, n = s.size(), styleBytes = 0;
    while (pos < n) {
        size_t lt = s.find('<', pos);
        if (lt == npos) break;
        El* top = stack.back();
        if (startsWith(s, lt, "<!--")) {
            size_t e = s.find("-->", lt + 4);
            pos = e != npos ? e + 3 : n;
        } else if (startsWith(s, lt, "<![CDATA[")) {
            size_t e = s.find("]]>", lt + 9);
            if (e == npos) e = n - 1;  // (the Lua drops the last character)
            if (e > lt + 9) top->text.append(s.substr(lt + 9, e - (lt + 9)));
            top->hasText = true;
            pos = e + 3;
        } else if (startsWith(s, lt, "<?")) {
            size_t e = s.find("?>", lt + 2);
            pos = (e != npos ? e : n - 1) + 2;
        } else if (startsWith(s, lt, "<!")) {
            size_t e = npos;
            bool subset = false;
            if (startsWith(s, lt, "<!DOCTYPE")) {
                size_t k = lt + 9;
                while (k < n && s[k] != '>' && s[k] != '[') k++;
                subset = k < n && s[k] == '[';
            }
            if (subset) {
                e = s.find("]>", lt);
                if (e != npos) e++;
            } else {
                e = s.find('>', lt);
            }
            pos = e != npos ? e + 1 : n;
        } else if (startsWith(s, lt, "</")) {
            if (stack.size() > 1) stack.pop_back();
            size_t e = s.find('>', lt);
            pos = e != npos ? e + 1 : n;
        } else {
            size_t p = lt + 1;
            while (p < n && isNameChar(s[p])) p++;
            if (p == lt + 1) {
                error = "Not an SVG file";
                return false;
            }
            string_view full = s.substr(lt + 1, p - lt - 1);
            arena.emplace_back();
            El* el = &arena.back();
            size_t colon = full.rfind(':');
            el->name = string(colon == npos ? full : full.substr(colon + 1));
            for (;;) {
                size_t a = skipSpace(s, p), b = a;
                while (b < n && isNameChar(s[b])) b++;
                if (b == a) break;
                size_t q = skipSpace(s, b);
                if (q >= n || s[q] != '=') break;
                q = skipSpace(s, q + 1);
                if (q >= n || (s[q] != '"' && s[q] != '\'')) break;
                size_t close = s.find(s[q], q + 1);
                if (close == npos) break;
                el->attr[string(s.substr(a, b - a))] = unescape(s.substr(q + 1, close - q - 1));
                p = close + 1;
            }
            size_t q = skipSpace(s, p);
            bool slash = q < n && s[q] == '/';
            if (slash) q++;
            if (q >= n || s[q] != '>') {
                error = "Broken SVG tag";
                return false;
            }
            top->children.push_back(el);
            if (!slash) stack.push_back(el);
            pos = q + 1;
            // Text of <style> (only element whose text is read)
            if (el->name == "style" && !slash) {
                size_t e = s.find("</", pos);
                if (e == npos) e = n;
                styleBytes += e - pos;
                if (styleBytes > MAX_STYLE_BYTES) {
                    error = TOO_COMPLEX;
                    return false;
                }
                el->text = removeAll(removeAll(s.substr(pos, e - pos), "<![CDATA["), "]]>");
                el->hasText = true;
            }
        }
    }
    return true;
}

// ------------------------------------------------------------------------------------------------- styles

struct Rgb {
    double r, g, b;
};

const std::map<string, Rgb> NAMED = {
    {"black", {0, 0, 0}}, {"white", {1, 1, 1}}, {"red", {1, 0, 0}}, {"green", {0, 128.0 / 255, 0}}, {"blue", {0, 0, 1}},
    {"yellow", {1, 1, 0}}, {"orange", {1, 165.0 / 255, 0}}, {"gray", {128.0 / 255, 128.0 / 255, 128.0 / 255}},
    {"grey", {128.0 / 255, 128.0 / 255, 128.0 / 255}}, {"silver", {192.0 / 255, 192.0 / 255, 192.0 / 255}},
    {"lightgray", {211.0 / 255, 211.0 / 255, 211.0 / 255}}, {"lightgrey", {211.0 / 255, 211.0 / 255, 211.0 / 255}},
    {"darkgray", {169.0 / 255, 169.0 / 255, 169.0 / 255}}, {"darkgrey", {169.0 / 255, 169.0 / 255, 169.0 / 255}},
    {"navy", {0, 0, 128.0 / 255}}, {"maroon", {128.0 / 255, 0, 0}}, {"purple", {128.0 / 255, 0, 128.0 / 255}},
    {"teal", {0, 128.0 / 255, 128.0 / 255}}, {"lime", {0, 1, 0}}, {"aqua", {0, 1, 1}}, {"cyan", {0, 1, 1}},
    {"magenta", {1, 0, 1}}, {"fuchsia", {1, 0, 1}}, {"olive", {128.0 / 255, 128.0 / 255, 0}},
    {"brown", {165.0 / 255, 42.0 / 255, 42.0 / 255}}, {"pink", {1, 192.0 / 255, 203.0 / 255}},
    {"gold", {1, 215.0 / 255, 0}}, {"crimson", {220.0 / 255, 20.0 / 255, 60.0 / 255}}, {"darkblue", {0, 0, 139.0 / 255}},
    {"darkred", {139.0 / 255, 0, 0}}, {"darkgreen", {0, 100.0 / 255, 0}},
    {"royalblue", {65.0 / 255, 105.0 / 255, 225.0 / 255}},
};

// The first INHERITED ones are inherited, the others belong to the element
enum Prop {
    FILL, FILL_OPACITY, FILL_RULE, STROKE, STROKE_WIDTH, STROKE_OPACITY, STROKE_LINECAP, VISIBILITY, COLOR,
    OPACITY, DISPLAY, STOP_COLOR, STOP_OPACITY, PROPS
};
constexpr int INHERITED = OPACITY;
const char* const PROP_NAMES[PROPS] = {"fill", "fill-opacity", "fill-rule", "stroke", "stroke-width", "stroke-opacity",
    "stroke-linecap", "visibility", "color", "opacity", "display", "stop-color", "stop-opacity"};
// Values point into the document and the CSS rules, which do not change while drawing
using Style = std::array<std::optional<string_view>, PROPS>;

int propIndex(const string& k) {
    for (int i = 0; i < PROPS; i++)
        if (k == PROP_NAMES[i]) return i;
    return -1;
}

// "a:b; c:d" -> list
Decls declarations(string_view s) {
    Decls list;
    auto isKey = [](char c) { return isAlnum(c) || c == '-'; };
    size_t i = 0, n = s.size();
    while (i < n) {
        if (!isKey(s[i])) {
            i++;
            continue;
        }
        size_t j = i;
        while (j < n && isKey(s[j])) j++;
        size_t k = skipSpace(s, j);
        if (k >= n || s[k] != ':') {
            i = j;
            continue;
        }
        size_t w = skipSpace(s, k + 1), from = w;
        if (w >= n || s[w] == ';') {
            if (w == k + 1) {
                i = j;
                continue;
            }
            from = w - 1;
        }
        size_t end = s.find(';', from);
        if (end == npos) end = n;
        string_view v = trim(s.substr(from, end - from));
        // gsub("%s*!important", "")
        string value;
        size_t pos = 0;
        for (size_t f; (f = v.find("!important", pos)) != npos; pos = f + 10) {
            size_t a = f;
            while (a > pos && isSpace(v[a - 1])) a--;
            value.append(v.substr(pos, a - pos));
        }
        value.append(v.substr(pos));
        list.push_back({string(s.substr(i, j - i)), std::move(value)});
        i = end;
    }
    return list;
}

struct Rule {
    string tag;
    std::optional<string> id;
    std::vector<string> classes;
    std::shared_ptr<const Decls> decl;
};

// Rules like ".st0{fill:#fff}" or "path, .a{...}". Selectors with spaces or > are ignored.
std::vector<Rule> parseCSS(string_view source) {
    // Comments out
    string text;
    size_t pos = 0;
    for (size_t open; (open = source.find("/*", pos)) != npos;) {
        size_t close = source.find("*/", open + 2);
        if (close == npos) break;
        text.append(source.substr(pos, open - pos));
        pos = close + 2;
    }
    text.append(source.substr(pos));

    std::vector<Rule> rules;
    string_view t = text;
    size_t i = 0, n = t.size();
    while (i < n) {
        if (t[i] == '{' || t[i] == '}') {
            i++;
            continue;
        }
        size_t j = t.find_first_of("{}", i);
        if (j == npos) break;
        if (t[j] == '}') {
            i = j + 1;
            continue;
        }
        size_t k = t.find('}', j + 1);
        if (k == npos) break;
        string_view sels = t.substr(i, j - i);
        auto decl = std::make_shared<const Decls>(declarations(t.substr(j + 1, k - j - 1)));
        for (size_t a = 0; a < sels.size();) {
            size_t b = sels.find(',', a);
            if (b == npos) b = sels.size();
            string_view sel = trim(sels.substr(a, b - a));
            a = b + 1;
            if (sel.empty() || sel.find_first_of(" \t\n\v\f\r>+~:[") != npos) continue;
            Rule rule;
            rule.decl = decl;
            size_t p = 0;
            while (p < sel.size() && (isAlnum(sel[p]) || sel[p] == '*')) p++;
            rule.tag = string(sel.substr(0, p));
            for (size_t c = 0; c < sel.size(); c++) {
                if (sel[c] != '#' && sel[c] != '.') continue;
                size_t d = c + 1;
                while (d < sel.size() && isWordDash(sel[d])) d++;
                if (d == c + 1) continue;
                if (sel[c] == '.') rule.classes.emplace_back(sel.substr(c + 1, d - c - 1));
                else if (!rule.id) rule.id = string(sel.substr(c + 1, d - c - 1));
            }
            rules.push_back(std::move(rule));
        }
        i = k + 1;
    }
    return rules;
}

// ------------------------------------------------------------------------------------------------- numbers, transforms

// Number at position i of path data; false when there is none
bool pathNumber(string_view d, size_t i, double& value, size_t& next) {
    size_t n = d.size();
    while (i < n && (isSpace(d[i]) || d[i] == ',')) i++;
    size_t j = i;
    bool digit = false;
    if (j < n && (d[j] == '+' || d[j] == '-')) j++;
    while (j < n && isDigit(d[j])) j++, digit = true;
    if (j < n && d[j] == '.') j++;
    while (j < n && isDigit(d[j])) j++, digit = true;
    if (!digit) return false;
    if (j < n && (d[j] == 'e' || d[j] == 'E')) {
        size_t k = j + 1;
        if (k < n && (d[k] == '+' || d[k] == '-')) k++;
        if (k < n && isDigit(d[k])) {
            while (k < n && isDigit(d[k])) k++;
            j = k;
        }
    }
    value = std::strtod(string(d.substr(i, j - i)).c_str(), nullptr);
    next = j;
    return true;
}

// All the numbers of a string (transform arguments, viewBox, points)
std::vector<double> numbers(string_view s) {
    std::vector<double> list;
    size_t i = 0;
    double v;
    while (pathNumber(s, i, v, i)) list.push_back(v);
    return list;
}

using Matrix = std::array<double, 6>;

Matrix mul(const Matrix& p, const Matrix& q) {
    return {
        p[0] * q[0] + p[2] * q[1], p[1] * q[0] + p[3] * q[1],
        p[0] * q[2] + p[2] * q[3], p[1] * q[2] + p[3] * q[3],
        p[0] * q[4] + p[2] * q[5] + p[4], p[1] * q[4] + p[3] * q[5] + p[5],
    };
}

double rad(double deg) { return deg * (PI / 180); }

Matrix parseTransform(string_view s) {
    Matrix m = {1, 0, 0, 1, 0, 0};
    size_t i = 0, n = s.size();
    while (i < n) {
        if (!isAlpha(s[i])) {
            i++;
            continue;
        }
        size_t j = i;
        while (j < n && isAlpha(s[j])) j++;
        size_t k = skipSpace(s, j);
        if (k >= n || s[k] != '(') {
            i = j;
            continue;
        }
        size_t close = s.find(')', k + 1);
        if (close == npos) break;
        string_view name = s.substr(i, j - i);
        std::vector<double> a = numbers(s.substr(k + 1, close - k - 1));
        i = close + 1;
        size_t c = a.size();
        Matrix t;
        if (name == "matrix" && c >= 6) t = {a[0], a[1], a[2], a[3], a[4], a[5]};
        else if (name == "translate") t = {1, 0, 0, 1, c > 0 ? a[0] : 0, c > 1 ? a[1] : 0};
        else if (name == "scale") t = {c > 0 ? a[0] : 1, 0, 0, c > 1 ? a[1] : c > 0 ? a[0] : 1, 0, 0};
        else if (name == "rotate") {
            double r = rad(c > 0 ? a[0] : 0);
            t = {std::cos(r), std::sin(r), -std::sin(r), std::cos(r), 0, 0};
            if (c > 1) {
                double cy = c > 2 ? a[2] : 0;
                t = mul(mul({1, 0, 0, 1, a[1], cy}, t), {1, 0, 0, 1, -a[1], -cy});
            }
        } else if (name == "skewX") t = {1, 0, std::tan(rad(c > 0 ? a[0] : 0)), 1, 0, 0};
        else if (name == "skewY") t = {1, std::tan(rad(c > 0 ? a[0] : 0)), 0, 1, 0, 0};
        else continue;
        m = mul(m, t);
    }
    return m;
}

// A flat x,y array, closed marks z
struct Sub {
    std::vector<double> p;
    bool closed = false;
};
using Subs = std::vector<Sub>;
using Polys = std::vector<std::vector<double>>;

double dist(double x0, double y0, double x1, double y1) {
    double dx = x1 - x0, dy = y1 - y0;
    return std::sqrt(dx * dx + dy * dy);
}

// ------------------------------------------------------------------------------------------------- strokes -> polygons

std::vector<double> orient(std::vector<double> p) {
    double area = 0;
    size_t n = p.size() / 2;
    for (size_t k = 0; k < n; k++) {
        size_t k2 = (k + 1) % n;
        area = area + p[2 * k] * p[2 * k2 + 1] - p[2 * k2] * p[2 * k + 1];
    }
    if (area < 0) {
        std::vector<double> r;
        r.reserve(p.size());
        for (size_t k = n; k-- > 0;) r.push_back(p[2 * k]), r.push_back(p[2 * k + 1]);
        return r;
    }
    return p;
}

std::vector<double> disc(double x, double y, double r) {
    std::vector<double> p;
    p.reserve(16);
    for (int k = 0; k < 8; k++) {
        double a = k * PI / 4 + PI / 8;
        p.push_back(x + r * std::cos(a));
        p.push_back(y + r * std::sin(a));
    }
    return p;
}

Polys strokePolys(const Subs& subs, double width, bool roundCaps) {
    Polys out;
    double hw = width / 2;
    for (const Sub& sub : subs) {
        const std::vector<double>& p = sub.p;
        size_t n = p.size() / 2;
        size_t segs = sub.closed ? n : n - 1;
        for (size_t k = 0; k < segs; k++) {
            size_t k2 = (k + 1) % n;
            double x0 = p[2 * k], y0 = p[2 * k + 1], x1 = p[2 * k2], y1 = p[2 * k2 + 1];
            double len = dist(x0, y0, x1, y1);
            if (len > 1e-6) {
                double nx = -(y1 - y0) / len * hw, ny = (x1 - x0) / len * hw;
                out.push_back(orient({x0 + nx, y0 + ny, x1 + nx, y1 + ny, x1 - nx, y1 - ny, x0 - nx, y0 - ny}));
            }
        }
        for (size_t k = 0; k < n; k++) {
            bool interior = sub.closed || (k > 0 && k + 1 < n);
            if (interior || roundCaps) out.push_back(orient(disc(p[2 * k], p[2 * k + 1], hw)));
        }
    }
    return out;
}

// ------------------------------------------------------------------------------------------------- drawing

constexpr int SS = 4;  // sub-scanlines per pixel

struct Crossing {
    int si, dir;
    double x;
};

// tonumber(v and v:match("^%s*([%-+]?[%d%.]+)"))
std::optional<double> len(std::optional<string_view> v) {
    if (!v) return std::nullopt;
    size_t i = skipSpace(*v, 0), j = i;
    if (j < v->size() && ((*v)[j] == '-' || (*v)[j] == '+')) j++;
    size_t first = j;
    while (j < v->size() && (isDigit((*v)[j]) || (*v)[j] == '.')) j++;
    if (j == first) return std::nullopt;
    return toNumber(v->substr(i, j - i));
}

std::optional<string_view> attr(const El& el, const char* key) {
    const string* s = el.get(key);
    if (!s) return std::nullopt;
    return string_view(*s);
}

// string.format("%f") / tostring(number); "inf" and "nan" then stop the path parser
string fmtNumber(double v, const char* format) {
    if (std::isnan(v)) return "nan";
    if (std::isinf(v)) return v > 0 ? "inf" : "-inf";
    int n = std::snprintf(nullptr, 0, format, v);
    string s(n > 0 ? n : 0, '\0');
    if (n > 0) std::snprintf(&s[0], n + 1, format, v);
    return s;
}

// The "M%f %f H%f ..." strings of the basic shapes
string pathText(const char* pattern, std::initializer_list<double> values) {
    string out;
    auto value = values.begin();
    for (const char* c = pattern; *c; c++) {
        if (*c == '%' && value != values.end()) out += fmtNumber(*value++, "%f");
        else out += *c;
    }
    return out;
}

uint8_t toByte(double v) {
    v = std::floor(v * 255 + 0.5);
    if (v > 255) v = 255;
    if (!(v > -2147483648.0)) return 0;
    return static_cast<uint8_t>(static_cast<int>(v));  // negative values (opacity above 1) wrap, as with the FFI
}

struct Renderer {
    std::map<string, El*> ids;
    std::vector<Rule> rules;
    std::map<std::pair<const El*, int>, Rgb> gradients;  // same result every time: computed once
    double work = 0;

    int W = 0, H = 0, painted = 0;
    std::vector<float> px, row;
    std::vector<Crossing> crossings;

    bool spend(double units) {
        work += units;
        return work <= WORK_LIMIT;
    }
    bool exhausted() const { return work > WORK_LIMIT; }

    // ---- styles

    bool ruleMatches(const Rule& rule, const El& el) {
        if (!rule.tag.empty() && rule.tag != "*" && rule.tag != el.name) return false;
        if (rule.id) {
            const string* id = el.get("id");
            if (!id || *id != *rule.id) return false;
        }
        for (const string& c : rule.classes)
            if (!spend(COST_RULE) || !el.classes.count(c)) return false;
        return true;
    }

    static void apply(Style& st, const Decls& decls) {
        for (const Decl& kv : decls) {
            int k = propIndex(kv.key);
            if (k >= 0) st[k] = string_view(kv.value);
        }
    }

    Style styleOf(const El& el, const Style& parent) {
        Style st;
        for (int k = 0; k < INHERITED; k++) st[k] = parent[k];
        for (const auto& a : el.attr) {
            int k = propIndex(a.first);
            if (k >= 0) st[k] = trim(a.second);
        }
        if (!spend(COST_RULE * rules.size() + COST_BYTE * el.cost)) return st;
        for (const Rule& rule : rules) {
            if (ruleMatches(rule, el)) {
                if (!spend(COST_RULE * rule.decl->size())) break;
                apply(st, *rule.decl);
            }
        }
        apply(st, el.style);
        return st;
    }

    // ---- colours

    // A gradient is painted with the average of its stops
    Rgb gradientColour(const El& el, int depth) {
        if (depth > 4 || exhausted()) return {0, 0, 0};
        auto key = std::make_pair(&el, depth);
        auto known = gradients.find(key);
        if (known != gradients.end()) return known->second;
        double r = 0, g = 0, b = 0;
        int n = 0;
        if (!spend(COST_RULE * el.children.size())) return {0, 0, 0};
        for (const El* child : el.children) {
            if (child->name != "stop") continue;
            Style st = styleOf(*child, Style{});
            std::optional<Rgb> c = colour(st[STOP_COLOR] ? st[STOP_COLOR] : string_view("black"), nullptr, depth + 1);
            Rgb v = c ? *c : Rgb{0, 0, 0};
            r += v.r, g += v.g, b += v.b, n++;
        }
        Rgb result{0, 0, 0};
        if (n == 0) {
            const string* href = el.get("xlink:href");
            if (!href) href = el.get("href");
            if (href && href->size() > 1 && (*href)[0] == '#') {
                auto it = ids.find(href->substr(1));
                if (it != ids.end()) result = gradientColour(*it->second, depth + 1);
            }
        } else {
            result = {r / n, g / n, b / n};
        }
        gradients[key] = result;
        return result;
    }

    // Returns {r, g, b} (0..1) or nothing for "no paint". st is null for the empty style {}
    std::optional<Rgb> colour(std::optional<string_view> value, const Style* st, int depth) {
        if (!value || !spend(COST_BYTE * value->size())) return std::nullopt;
        string v(trim(*value));
        for (char& c : v)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
        if (v.empty() || v == "none" || v == "transparent") return std::nullopt;
        if (v == "currentcolor")
            return colour(st && (*st)[COLOR] ? (*st)[COLOR] : string_view("black"), nullptr, depth + 1);
        size_t n = v.size();
        if (v[0] == '#' && n > 1 && std::all_of(v.begin() + 1, v.end(), isHex)) {
            auto hex = [&](size_t i) { return isDigit(v[i]) ? v[i] - '0' : v[i] - 'a' + 10; };
            size_t digits = n - 1;
            if (digits == 3 || digits == 4) return Rgb{hex(1) / 15.0, hex(2) / 15.0, hex(3) / 15.0};
            if (digits >= 6)
                return Rgb{(hex(1) * 16 + hex(2)) / 255.0, (hex(3) * 16 + hex(4)) / 255.0, (hex(5) * 16 + hex(6)) / 255.0};
            return Rgb{0, 0, 0};
        }
        if (startsWith(v, 0, "rgb(") || startsWith(v, 0, "rgba(")) {
            size_t open = v.find('('), close = v.find(')', open);
            if (close != npos) {
                double c[3] = {0, 0, 0};
                int count = 0;
                for (size_t i = open + 1; i < close && count < 3;) {
                    if (!isDigit(v[i]) && v[i] != '.') {
                        i++;
                        continue;
                    }
                    size_t j = i;
                    while (j < close && (isDigit(v[j]) || v[j] == '.')) j++;
                    double num = toNumber(string_view(v).substr(i, j - i)).value_or(0);
                    bool pct = j < close && v[j] == '%';
                    c[count++] = pct ? num / 100 : num / 255;
                    i = pct ? j + 1 : j;
                }
                return Rgb{c[0], c[1], c[2]};
            }
        }
        if (startsWith(v, 0, "url(")) {
            // ^url%(#?['\"]?#?([^)'\"]+)  (the value was lower cased: ids with capitals are not found)
            for (int a = 1; a >= 0; a--)
                for (int q = 1; q >= 0; q--)
                    for (int b = 1; b >= 0; b--) {
                        size_t i = 4;
                        if (a) {
                            if (i < n && v[i] == '#') i++;
                            else continue;
                        }
                        if (q) {
                            if (i < n && (v[i] == '\'' || v[i] == '"')) i++;
                            else continue;
                        }
                        if (b) {
                            if (i < n && v[i] == '#') i++;
                            else continue;
                        }
                        size_t end = i;
                        while (end < n && v[end] != ')' && v[end] != '\'' && v[end] != '"') end++;
                        if (end == i) continue;
                        auto it = ids.find(v.substr(i, end - i));
                        if (it == ids.end()) return std::nullopt;
                        return gradientColour(*it->second, depth);
                    }
        }
        auto it = NAMED.find(v);
        return it != NAMED.end() ? it->second : Rgb{0, 0, 0};
    }

    // ---- paths -> polygons (device space)

    void buildPath(string_view d, const Matrix& m, Subs& subs) {
        size_t i = 0, n = d.size();
        double cx = 0, cy = 0, sx = 0, sy = 0;  // current and start point (user space)
        int cur = -1;
        std::optional<double> lastC2x, lastQx;
        double lastC2y = 0, lastQy = 0;

        auto point = [&](double x, double y) {
            std::vector<double>& p = subs[cur].p;
            p.push_back(m[0] * x + m[2] * y + m[4]);
            p.push_back(m[1] * x + m[3] * y + m[5]);
        };
        auto moveTo = [&](double x, double y) {
            if (!spend(COST_POINT)) return;
            subs.emplace_back();
            cur = static_cast<int>(subs.size()) - 1;
            point(x, y);
            cx = x, cy = y, sx = x, sy = y;
        };
        auto lineTo = [&](double x, double y) {
            if (cur < 0) moveTo(cx, cy);
            if (cur < 0 || !spend(COST_POINT)) return;
            point(x, y);
            cx = x, cy = y;
        };
        auto cubicTo = [&](double x1, double y1, double x2, double y2, double x, double y) {
            if (cur < 0) moveTo(cx, cy);
            if (cur < 0) return;
            std::vector<double>& p = subs[cur].p;
            size_t k = p.size();
            double X0 = p[k - 2], Y0 = p[k - 1];
            auto tx = [&](double px_, double py_, double& X, double& Y) {
                X = m[0] * px_ + m[2] * py_ + m[4];
                Y = m[1] * px_ + m[3] * py_ + m[5];
            };
            double X1, Y1, X2, Y2, X3, Y3;
            tx(x1, y1, X1, Y1);
            tx(x2, y2, X2, Y2);
            tx(x, y, X3, Y3);
            double length = dist(X0, Y0, X1, Y1) + dist(X1, Y1, X2, Y2) + dist(X2, Y2, X3, Y3);
            double q = std::ceil(length / 4);
            int steps = !(q < 64) ? 64 : q < 4 ? 4 : static_cast<int>(q);
            if (!spend(COST_POINT * steps)) return;
            for (int s = 1; s <= steps; s++) {
                double t = static_cast<double>(s) / steps;
                double u = 1 - t;
                double a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, e = t * t * t;
                p.push_back(a * X0 + b * X1 + c * X2 + e * X3);
                p.push_back(a * Y0 + b * Y1 + c * Y2 + e * Y3);
            }
            cx = x, cy = y;
        };
        auto quadTo = [&](double qx, double qy, double x, double y) {
            cubicTo(cx + 2.0 / 3 * (qx - cx), cy + 2.0 / 3 * (qy - cy), x + 2.0 / 3 * (qx - x), y + 2.0 / 3 * (qy - y), x, y);
        };
        auto arcTo = [&](double rx, double ry, double phiDeg, double fa, double fs, double x2, double y2) {
            double x1 = cx, y1 = cy;
            if (x1 == x2 && y1 == y2) return;
            rx = std::fabs(rx), ry = std::fabs(ry);
            if (rx == 0 || ry == 0) {
                lineTo(x2, y2);
                return;
            }
            double phi = rad(phiDeg);
            double c = std::cos(phi), s = std::sin(phi);
            double dx = (x1 - x2) / 2, dy = (y1 - y2) / 2;
            double x1p = c * dx + s * dy, y1p = -s * dx + c * dy;
            double lam = x1p * x1p / (rx * rx) + y1p * y1p / (ry * ry);
            if (lam > 1) {
                double sl = std::sqrt(lam);
                rx = rx * sl, ry = ry * sl;
            }
            double num = rx * rx * (ry * ry) - rx * rx * (y1p * y1p) - ry * ry * (x1p * x1p);
            double den = rx * rx * (y1p * y1p) + ry * ry * (x1p * x1p);
            double co = std::sqrt(std::max(0.0, num / den));
            if (fa == fs) co = -co;
            double cxp = co * rx * y1p / ry, cyp = -co * ry * x1p / rx;
            double ccx = c * cxp - s * cyp + (x1 + x2) / 2, ccy = s * cxp + c * cyp + (y1 + y2) / 2;
            double th1 = std::atan2((y1p - cyp) / ry, (x1p - cxp) / rx);
            double th2 = std::atan2((-y1p - cyp) / ry, (-x1p - cxp) / rx);
            double dth = th2 - th1;
            if (fs == 0 && dth > 0) dth = dth - 2 * PI;
            else if (fs == 1 && dth < 0) dth = dth + 2 * PI;
            if (!std::isfinite(dth)) return;
            int segs = std::max(1, static_cast<int>(std::ceil(std::fabs(dth) / (PI / 2) - 1e-9)));
            double delta = dth / segs;
            double sq = std::sin(delta / 4);
            double t = 8.0 / 3 * (sq * sq) / std::sin(delta / 2);
            auto map = [&](double u, double v, double& X, double& Y) {
                X = ccx + rx * c * u - ry * s * v;
                Y = ccy + rx * s * u + ry * c * v;
            };
            for (int k = 0; k < segs && !exhausted(); k++) {
                double a1 = th1 + k * delta;
                double a2 = a1 + delta;
                double c1 = std::cos(a1), s1 = std::sin(a1), c2 = std::cos(a2), s2 = std::sin(a2);
                double p1x, p1y, p2x, p2y, ex, ey;
                map(c1 - t * s1, s1 + t * c1, p1x, p1y);
                map(c2 + t * s2, s2 - t * c2, p2x, p2y);
                map(c2, s2, ex, ey);
                if (k == segs - 1) ex = x2, ey = y2;
                cubicTo(p1x, p1y, p2x, p2y, ex, ey);
            }
        };

        char cmd = 0;
        while (!exhausted()) {
            size_t a = i;
            while (a < n && (isSpace(d[a]) || d[a] == ',')) a++;
            if (a < n && isAlpha(d[a])) {
                cmd = d[a];
                i = a + 1;
            } else {
                double v;
                size_t p;
                if (!pathNumber(d, i, v, p)) break;
            }
            if (!cmd) break;
            bool rel = cmd >= 'a' && cmd <= 'z';
            char C = static_cast<char>(cmd | 32);
            double ox = rel ? cx : 0, oy = rel ? cy : 0;
            double nums[7] = {0};
            int need;
            switch (C) {
                case 'm': case 'l': case 't': need = 2; break;
                case 'h': case 'v': need = 1; break;
                case 'c': need = 6; break;
                case 's': case 'q': need = 4; break;
                case 'a': need = 7; break;
                case 'z': need = 0; break;
                default: return;
            }
            for (int k = 0; k < need; k++) {
                if (C == 'a' && (k == 3 || k == 4)) {
                    size_t f = i;
                    while (f < n && (isSpace(d[f]) || d[f] == ',')) f++;
                    if (f >= n || (d[f] != '0' && d[f] != '1')) return;
                    nums[k] = d[f] - '0';
                    i = f + 1;
                } else {
                    if (!pathNumber(d, i, nums[k], i)) return;
                }
            }
            if (C == 'm') {
                moveTo(nums[0] + ox, nums[1] + oy);
                cmd = rel ? 'l' : 'L';  // extra pairs after a moveto are lineto
            } else if (C == 'l') lineTo(nums[0] + ox, nums[1] + oy);
            else if (C == 'h') lineTo(nums[0] + ox, cy);
            else if (C == 'v') lineTo(cx, nums[0] + oy);
            else if (C == 'c') {
                cubicTo(nums[0] + ox, nums[1] + oy, nums[2] + ox, nums[3] + oy, nums[4] + ox, nums[5] + oy);
                lastC2x = nums[2] + ox, lastC2y = nums[3] + oy;
            } else if (C == 's') {
                double x1 = cx, y1 = cy;
                if (lastC2x) x1 = 2 * cx - *lastC2x, y1 = 2 * cy - lastC2y;
                cubicTo(x1, y1, nums[0] + ox, nums[1] + oy, nums[2] + ox, nums[3] + oy);
                lastC2x = nums[0] + ox, lastC2y = nums[1] + oy;
            } else if (C == 'q') {
                quadTo(nums[0] + ox, nums[1] + oy, nums[2] + ox, nums[3] + oy);
                lastQx = nums[0] + ox, lastQy = nums[1] + oy;
            } else if (C == 't') {
                double qx = cx, qy = cy;
                if (lastQx) qx = 2 * cx - *lastQx, qy = 2 * cy - lastQy;
                quadTo(qx, qy, nums[0] + ox, nums[1] + oy);
                lastQx = qx, lastQy = qy;
            } else if (C == 'a') {
                arcTo(nums[0], nums[1], nums[2], nums[3], nums[4], nums[5] + ox, nums[6] + oy);
            } else if (C == 'z') {
                if (cur >= 0) subs[cur].closed = true;
                cx = sx, cy = sy;
                cur = -1, cmd = 0;  // numbers after z without a command are garbage
            }
            if (C != 'c' && C != 's') lastC2x.reset();
            if (C != 'q' && C != 't') lastQx.reset();
        }
    }

    // ---- rasterizer

    // Fills polygons (flat x,y arrays) in colour c with the given alpha, nonzero or even-odd
    void fillPolys(const std::vector<const std::vector<double>*>& polys, bool evenodd, const Rgb& c, double alpha) {
        double minx = HUGE_VAL, maxx = -HUGE_VAL, miny = HUGE_VAL, maxy = -HUGE_VAL;
        for (const auto* p : polys) {
            for (size_t k = 0; k + 1 < p->size(); k += 2) {
                if ((*p)[k] < minx) minx = (*p)[k];
                if ((*p)[k] > maxx) maxx = (*p)[k];
                if ((*p)[k + 1] < miny) miny = (*p)[k + 1];
                if ((*p)[k + 1] > maxy) maxy = (*p)[k + 1];
            }
        }
        if (minx > maxx || alpha <= 0) return;
        double fy0 = std::max(0.0, std::floor(miny)), fy1 = std::min(H - 1.0, std::floor(maxy));
        double fx0 = std::max(0.0, std::floor(minx)), fx1 = std::min(W - 1.0, std::floor(maxx));
        if (fy1 < fy0 || fx1 < fx0) return;
        int y0 = static_cast<int>(fy0), y1 = static_cast<int>(fy1), x0 = static_cast<int>(fx0), x1 = static_cast<int>(fx1);

        // A white shape over the whole canvas that comes first is a background, not part of the logo
        if (painted == 0 && c.r > 0.96 && c.g > 0.96 && c.b > 0.96 && (maxx - minx) >= W * 0.98 && (maxy - miny) >= H * 0.98) return;
        painted++;

        if (!spend(static_cast<double>(y1 - y0 + 1) * (x1 - x0 + 2))) return;
        int nsub = (y1 - y0 + 1) * SS;
        crossings.clear();
        for (const auto* poly : polys) {
            const std::vector<double>& p = *poly;
            size_t n = p.size() / 2;
            for (size_t k = 0; k < n; k++) {
                size_t k2 = (k + 1) % n;
                double xa = p[2 * k], ya = p[2 * k + 1], xb = p[2 * k2], yb = p[2 * k2 + 1];
                if (ya == yb) continue;
                int dir = 1;
                if (ya > yb) {
                    std::swap(xa, xb);
                    std::swap(ya, yb);
                    dir = -1;
                }
                double first = std::max(0.0, std::ceil((ya - y0) * SS - 0.5));
                double last = std::min(nsub - 1.0, std::ceil((yb - y0) * SS - 0.5) - 1);
                if (!(first <= last)) continue;
                if (!spend(COST_CROSSING * (last - first + 1))) return;
                double slope = (xb - xa) / (yb - ya);
                for (int si = static_cast<int>(first); si <= static_cast<int>(last); si++) {
                    double x = xa + (y0 + (si + 0.5) / SS - ya) * slope;
                    if (std::isfinite(x)) crossings.push_back({si, dir, x});
                }
            }
        }
        // Equal x keep the order they were added in, like the insertion sort of the Lua
        std::stable_sort(crossings.begin(), crossings.end(),
                         [](const Crossing& a, const Crossing& b) { return a.si != b.si ? a.si < b.si : a.x < b.x; });

        double weight = 1.0 / SS;
        size_t at = 0, count = crossings.size();
        for (int y = y0; y <= y1; y++) {
            for (int x = x0; x <= x1 + 1; x++) row[x] = 0;
            for (int s = 0; s < SS; s++) {
                int si = (y - y0) * SS + s;
                size_t end = at;
                while (end < count && crossings[end].si == si) end++;
                int w = 0;
                for (size_t j = at; j + 1 < end; j++) {
                    w += crossings[j].dir;
                    bool inside = evenodd ? w % 2 != 0 : w != 0;
                    if (!inside) continue;
                    double xa = std::max(crossings[j].x, 0.0), xb = std::min(crossings[j + 1].x, static_cast<double>(W));
                    if (xb > xa) {
                        int ia = static_cast<int>(std::floor(xa)), ib = static_cast<int>(std::floor(xb));
                        if (ia == ib) {
                            row[ia] = static_cast<float>(row[ia] + (xb - xa) * weight);
                        } else {
                            row[ia] = static_cast<float>(row[ia] + (ia + 1 - xa) * weight);
                            for (int x = ia + 1; x < ib; x++) row[x] = static_cast<float>(row[x] + weight);
                            row[ib] = static_cast<float>(row[ib] + (xb - ib) * weight);
                        }
                    }
                }
                at = end;
            }
            for (int x = x0; x <= x1; x++) {
                double cov = row[x];
                if (cov > 0.001) {
                    if (cov > 1) cov = 1;
                    double al = cov * alpha;
                    size_t k = (static_cast<size_t>(y) * W + x) * 4;
                    double ia = 1 - al;
                    px[k] = static_cast<float>(c.r * al + px[k] * ia);
                    px[k + 1] = static_cast<float>(c.g * al + px[k + 1] * ia);
                    px[k + 2] = static_cast<float>(c.b * al + px[k + 2] * ia);
                    px[k + 3] = static_cast<float>(al + px[k + 3] * ia);
                }
            }
        }
    }

    // ---- walking the document

    void paint(const Style& st, const Matrix& m, double opacity, const Subs& subs, bool isLine) {
        if (st[VISIBILITY] == "hidden" || st[VISIBILITY] == "collapse") return;
        double scale = std::sqrt(std::fabs(m[0] * m[3] - m[1] * m[2]));
        std::optional<Rgb> fillPaint;
        if (!isLine) fillPaint = colour(st[FILL] ? st[FILL] : string_view("black"), &st, 0);
        std::vector<const std::vector<double>*> polys;
        auto number = [&](Prop p) { return st[p] ? toNumber(*st[p]).value_or(1) : 1.0; };
        if (fillPaint) {
            for (const Sub& s : subs)
                if (s.p.size() >= 6) polys.push_back(&s.p);
            fillPolys(polys, st[FILL_RULE] == "evenodd", *fillPaint, opacity * number(FILL_OPACITY));
        }
        std::optional<Rgb> strokePaint = colour(st[STROKE], &st, 0);
        if (strokePaint && !exhausted()) {
            double w = len(st[STROKE_WIDTH]).value_or(1) * scale;
            Polys stroke = strokePolys(subs, std::max(w, 0.5), st[STROKE_LINECAP] == "round" || st[STROKE_LINECAP] == "square");
            polys.clear();
            for (const auto& p : stroke) polys.push_back(&p);
            fillPolys(polys, false, *strokePaint, opacity * number(STROKE_OPACITY));
        }
    }

    Subs shapePolys(const El& el, const Matrix& m) {
        Subs subs;
        auto get = [&](const char* k) { return len(attr(el, k)).value_or(0); };
        const string& name = el.name;
        if (name == "path") {
            const string* d = el.get("d");
            if (d) buildPath(*d, m, subs);
        } else if (name == "rect") {
            double x = get("x"), y = get("y"), w = get("width"), h = get("height");
            std::optional<double> orx = len(attr(el, "rx")), ory = len(attr(el, "ry"));
            double rx = orx ? *orx : ory ? *ory : 0, ry = ory ? *ory : orx ? *orx : 0;
            rx = std::min(rx, w / 2), ry = std::min(ry, h / 2);
            if (w <= 0 || h <= 0) return subs;
            if (rx > 0 && ry > 0) {
                buildPath(pathText("M% % H% A% % 0 0 1 % % V% A% % 0 0 1 % % H% A% % 0 0 1 % % V% A% % 0 0 1 % % Z",
                                   {x + rx, y, x + w - rx, rx, ry, x + w, y + ry, y + h - ry, rx, ry, x + w - rx, y + h,
                                    x + rx, rx, ry, x, y + h - ry, y + ry, rx, ry, x + rx, y}),
                          m, subs);
            } else {
                buildPath(pathText("M% % H% V% H% Z", {x, y, x + w, y + h, x}), m, subs);
            }
        } else if (name == "circle" || name == "ellipse") {
            double cx = get("cx"), cy = get("cy");
            double rx = name == "circle" ? get("r") : get("rx");
            double ry = name == "circle" ? rx : get("ry");
            if (rx <= 0 || ry <= 0) return subs;
            buildPath(pathText("M% % A% % 0 1 1 % % A% % 0 1 1 % % Z", {cx - rx, cy, rx, ry, cx + rx, cy, rx, ry, cx - rx, cy}),
                      m, subs);
        } else if (name == "line") {
            buildPath(pathText("M% % L% %", {get("x1"), get("y1"), get("x2"), get("y2")}), m, subs);
        } else {  // polygon / polyline
            const string* points = el.get("points");
            std::vector<double> nums = numbers(points ? string_view(*points) : string_view());
            string d;
            for (size_t k = 0; k + 1 < nums.size(); k += 2) {
                if (!d.empty()) d += ' ';
                d += (k == 0 ? "M" : "L") + fmtNumber(nums[k], "%.14g") + " " + fmtNumber(nums[k + 1], "%.14g");
            }
            if (name == "polygon") d += d.empty() ? "Z" : " Z";
            buildPath(d, m, subs);
        }
        return subs;
    }

    void walk(const El& el, const Style& parentSt, Matrix m, double opacity, int depth) {
        if (depth > 40 || !spend(64 + COST_BYTE * el.cost)) return;
        Style st = styleOf(el, parentSt);
        if (st[DISPLAY] == "none") return;
        if (const string* t = el.get("transform")) m = mul(m, parseTransform(*t));
        if (st[OPACITY]) opacity = opacity * toNumber(*st[OPACITY]).value_or(1);
        const string& name = el.name;
        if (name == "path" || name == "rect" || name == "circle" || name == "ellipse" || name == "line" ||
            name == "polygon" || name == "polyline") {
            Subs subs = shapePolys(el, m);
            if (!subs.empty() && !exhausted()) paint(st, m, opacity, subs, name == "line");
        } else if (name == "g" || name == "a" || name == "switch" || name == "svg") {  // <symbol> only through <use>
            for (const El* child : el.children) {
                if (exhausted()) return;
                walk(*child, st, m, opacity, depth + 1);
            }
        } else if (name == "use") {
            const string* href = el.get("xlink:href");
            if (!href) href = el.get("href");
            if (!href || href->size() < 2 || (*href)[0] != '#') return;
            auto it = ids.find(href->substr(1));
            if (it == ids.end()) return;
            const El& target = *it->second;
            Matrix um = mul(m, {1, 0, 0, 1, len(attr(el, "x")).value_or(0), len(attr(el, "y")).value_or(0)});
            if (target.name == "symbol" || target.name == "svg") {
                for (const El* child : target.children) {
                    if (exhausted()) return;
                    walk(*child, st, um, opacity, depth + 1);
                }
            } else {
                walk(target, st, um, opacity, depth + 1);
            }
        }
    }
};

bool render(const string& text, int maxSide, ImageData& out, string& error) {
    std::deque<El> arena;
    if (!parseXML(text, arena, error)) return false;
    El* root = nullptr;
    for (El* el : arena.front().children)
        if (el->name == "svg") {
            root = el;
            break;
        }
    if (!root) {
        error = "Not an SVG file";
        return false;
    }

    Renderer r;
    string css;
    bool anyCss = false;
    int texts = 0;
    std::vector<El*> pending{root};  // document order, without recursion
    while (!pending.empty()) {
        El* el = pending.back();
        pending.pop_back();
        if (const string* id = el->get("id")) r.ids[*id] = el;
        if (el->name == "style" && el->hasText) {
            if (anyCss) css += '\n';
            css += el->text;
            anyCss = true;
        }
        if (el->name == "text") texts++;
        if (const string* style = el->get("style")) el->style = declarations(*style);
        if (const string* cls = el->get("class")) {
            for (size_t i = 0; i < cls->size();) {
                size_t j = i;
                while (j < cls->size() && !isSpace((*cls)[j])) j++;
                if (j > i) el->classes.insert(cls->substr(i, j - i));
                i = j + 1;
            }
        }
        for (const auto& a : el->attr) el->cost += static_cast<double>(a.first.size() + a.second.size());
        pending.insert(pending.end(), el->children.rbegin(), el->children.rend());
    }
    r.rules = parseCSS(css);

    double vx = 0, vy = 0;
    std::optional<double> vw, vh;
    if (const string* box = root->get("viewBox")) {
        std::vector<double> n = numbers(*box);
        if (n.size() == 4 && n[2] > 0 && n[3] > 0) vx = n[0], vy = n[1], vw = n[2], vh = n[3];
    }
    if (!vw) vw = len(attr(*root, "width")).value_or(300);
    if (!vh) vh = len(attr(*root, "height")).value_or(150);
    if (!(*vw > 0 && *vh > 0)) {
        error = "The SVG has no size";
        return false;
    }

    double s = maxSide / std::max(*vw, *vh);
    double dw = std::ceil(*vw * s), dh = std::ceil(*vh * s);
    if (!std::isfinite(dw) || !std::isfinite(dh) || dw > 8192 || dh > 8192) {  // infinite or absurd sizes
        error = "The SVG has no size";
        return false;
    }
    int W = r.W = static_cast<int>(std::max(1.0, dw));
    int H = r.H = static_cast<int>(std::max(1.0, dh));
    r.px.assign(static_cast<size_t>(W) * H * 4, 0.0f);
    r.row.assign(W + 2, 0.0f);
    r.walk(*root, Style{}, {s, 0, 0, s, -vx * s, -vy * s}, 1, 0);
    if (r.exhausted()) {
        error = TOO_COMPLEX;
        return false;
    }

    // Crop to the drawing
    const float* px = r.px.data();
    int minx = W, maxx = -1, miny = H, maxy = -1;
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            if (px[(static_cast<size_t>(y) * W + x) * 4 + 3] > 0.02) {
                if (x < minx) minx = x;
                if (x > maxx) maxx = x;
                if (y < miny) miny = y;
                if (y > maxy) maxy = y;
            }
        }
    }
    if (maxx < 0) {
        error = texts > 0 ? "This SVG is made of text, which cannot be drawn: pick one with outlined shapes"
                          : "Nothing to draw in this SVG";
        return false;
    }

    int cw = maxx - minx + 1, ch = maxy - miny + 1;
    out.w = cw;
    out.h = ch;
    out.px.assign(static_cast<size_t>(cw) * ch * 4, 0);
    for (int y = 0; y < ch; y++) {
        for (int x = 0; x < cw; x++) {
            size_t k = (static_cast<size_t>(y + miny) * W + x + minx) * 4;
            size_t o = (static_cast<size_t>(y) * cw + x) * 4;
            double a = px[k + 3];
            if (a > 0) {
                out.px[o] = toByte(px[k] / a);
                out.px[o + 1] = toByte(px[k + 1] / a);
                out.px[o + 2] = toByte(px[k + 2] / a);
                out.px[o + 3] = toByte(a);
            }
        }
    }
    return true;
}

}  // namespace

bool svgRender(const std::string& text, int maxSide, ImageData& out, std::string& error) {
    try {
        return render(text, std::max(1, std::min(maxSide, 4096)), out, error);
    } catch (const std::exception&) {  // out of memory
        error = TOO_COMPLEX;
        return false;
    }
}
