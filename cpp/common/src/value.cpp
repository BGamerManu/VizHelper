// bb::Value, the bitser format of lib/bitser.lua and the JSON of lib/json.lua.
#include "bb/value.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace bb {

struct Value::TableData {
    Array arr;
    Map map;
};

namespace {
const Value& nilValue() {
    static const Value v;
    return v;
}
void trimNils(Value::Array& a) {
    while (!a.empty() && a.back().isNil()) a.pop_back();
}
std::string numberText(double n) {  // Lua's tostring
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.14g", n);
    return buf;
}
}  // namespace

Value Value::table() {
    Value v;
    v.type_ = Type::Table;
    v.t_ = std::make_shared<TableData>();
    return v;
}

Value Value::list(std::initializer_list<Value> items) {
    Value v = table();
    v.t_->arr.assign(items.begin(), items.end());
    trimNils(v.t_->arr);  // #{a, nil} == 1
    return v;
}

Value::TableData& Value::tableRef() {
    if (type_ == Type::Nil) *this = table();
    if (type_ == Type::Table) return *t_;
    // Indexing a number/string/boolean is an error in Lua: the write goes nowhere
    static thread_local TableData sink;
    sink = TableData();
    return sink;
}

const Value& Value::operator[](const std::string& key) const {
    if (type_ != Type::Table) return nilValue();
    auto it = t_->map.find(key);
    return it == t_->map.end() ? nilValue() : it->second;
}

const Value& Value::at(int i) const {
    if (type_ != Type::Table || i < 1 || static_cast<size_t>(i) > t_->arr.size()) return nilValue();
    return t_->arr[i - 1];
}

size_t Value::size() const { return type_ == Type::Table ? t_->arr.size() : 0; }

Value& Value::set(const std::string& key, Value v) {
    TableData& t = tableRef();
    if (v.isNil())
        t.map.erase(key);
    else
        t.map[key] = std::move(v);
    return *this;
}

Value& Value::push(Value v) {
    TableData& t = tableRef();
    if (!v.isNil()) t.arr.push_back(std::move(v));
    return *this;
}

Value::Array& Value::arr() { return tableRef().arr; }
Value::Map& Value::map() { return tableRef().map; }

const Value::Array& Value::arr() const {
    static const Array empty;
    return type_ == Type::Table ? t_->arr : empty;
}

const Value::Map& Value::map() const {
    static const Map empty;
    return type_ == Type::Table ? t_->map : empty;
}

// ------------------------------------------------------------------------------------------------ bitser

namespace {

constexpr int MAX_DEPTH = 100;                      // nesting of tables
constexpr size_t MAX_EXPANDED = 256u * 1024 * 1024;  // bytes a message may expand to through references
constexpr size_t NODE_COST = 64;

void writeNumber(std::string& out, double v) {
    auto raw = [&](int tag, const void* p, size_t n) {
        out += static_cast<char>(tag);
        out.append(static_cast<const char*>(p), n);
    };
    if (std::floor(v) == v && v >= -2147483648.0 && v <= 2147483647.0) {
        if (v >= -27 && v <= 100) {
            out += static_cast<char>(static_cast<int>(v) + 27);  // small int
        } else if (v >= -32768 && v <= 32767) {
            int16_t s = static_cast<int16_t>(v);
            raw(250, &s, 2);
        } else {
            int32_t l = static_cast<int32_t>(v);
            raw(245, &l, 4);
        }
    } else {
        raw(246, &v, 8);
    }
}

void writeString(std::string& out, const std::string& s) {
    if (s.size() < 32) {
        out += static_cast<char>(192 + s.size());
    } else {
        out += static_cast<char>(244);
        writeNumber(out, static_cast<double>(s.size()));
    }
    out += s;
}

void writeValue(std::string& out, const Value& v, int depth) {
    switch (v.type()) {
        case Value::Type::Nil: out += static_cast<char>(247); break;
        case Value::Type::Bool: out += static_cast<char>(v.isTrue() ? 249 : 248); break;
        case Value::Type::Number: writeNumber(out, v.num()); break;
        case Value::Type::String: writeString(out, v.str()); break;
        case Value::Type::Table: {
            if (depth >= MAX_DEPTH) {  // a table that contains itself
                out += static_cast<char>(247);
                break;
            }
            out += static_cast<char>(240);
            const Value::Array& a = v.arr();
            size_t len = a.size();
            while (len > 0 && a[len - 1].isNil()) len--;
            writeNumber(out, static_cast<double>(len));
            for (size_t i = 0; i < len; i++) writeValue(out, a[i], depth + 1);
            size_t klen = 0;
            for (const auto& kv : v.map())
                if (!kv.second.isNil()) klen++;
            writeNumber(out, static_cast<double>(klen));
            for (const auto& kv : v.map()) {
                if (kv.second.isNil()) continue;
                writeString(out, kv.first);
                writeValue(out, kv.second, depth + 1);
            }
            break;
        }
    }
}

struct Reader {
    struct Seen {
        Value v;
        size_t cost;  // 0 while the table is still being read
        int height;   // table levels below and including this value
    };
    const std::string& data;
    size_t pos = 0;
    size_t expanded = 0;
    std::vector<Seen> seen;

    size_t left() const { return data.size() - pos; }

    bool raw(void* p, size_t n) {
        if (n > left()) return false;
        std::memcpy(p, data.data() + pos, n);
        pos += n;
        return true;
    }

    bool charge(size_t n) {
        expanded += n;
        return expanded <= MAX_EXPANDED;
    }

    // a non negative integer (lengths and reference numbers)
    bool count(size_t& n, int depth) {
        Value v;
        int h = 0;
        if (!read(v, depth, h) || !v.isNumber()) return false;
        double d = v.num();
        if (!(d >= 0 && d <= 2147483647.0 && std::floor(d) == d)) return false;
        n = static_cast<size_t>(d);
        return true;
    }

    bool string(size_t len, Value& out) {
        if (len > left() || !charge(NODE_COST + len)) return false;
        out = Value(data.substr(pos, len));
        pos += len;
        seen.push_back({out, NODE_COST + len, 0});
        return true;
    }

    bool reference(size_t i, Value& out, int depth, int& height) {
        if (i >= seen.size()) return false;
        const Seen& s = seen[i];
        // cost 0: a table that contains itself, which the programs never send
        if (s.cost == 0 || depth + s.height > MAX_DEPTH || !charge(s.cost)) return false;
        out = s.v;
        height = s.height;
        return true;
    }

    bool table(Value& out, int depth, int& height) {
        if (depth >= MAX_DEPTH) return false;
        const size_t before = expanded;
        if (!charge(NODE_COST)) return false;
        out = Value::table();
        const size_t slot = seen.size();
        seen.push_back({out, 0, 0});
        Value::Array& a = out.arr();
        Value::Map& m = out.map();
        int below = 0, h = 0;

        size_t len;
        if (!count(len, depth + 1) || len > left()) return false;
        for (size_t i = 0; i < len; i++) {
            Value v;
            if (!read(v, depth + 1, h)) return false;
            if (h > below) below = h;
            a.push_back(std::move(v));
        }

        if (!count(len, depth + 1) || len > left()) return false;
        std::map<double, Value> numbered;  // number keys that did not arrive in sequence
        for (size_t i = 0; i < len; i++) {
            Value k, v;
            if (!read(k, depth + 1, h)) return false;
            if (h > below) below = h;
            if (!read(v, depth + 1, h)) return false;
            if (h > below) below = h;
            if (k.isString()) {
                out.set(k.str(), std::move(v));
            } else if (k.isNumber()) {
                const double n = k.num();
                if (std::isnan(n)) return false;
                if (n >= 1 && n <= static_cast<double>(a.size()) && std::floor(n) == n)
                    a[static_cast<size_t>(n) - 1] = std::move(v);
                else
                    numbered[n] = std::move(v);
            } else if (k.isNil()) {
                return false;
            }  // boolean and table keys cannot be represented and are never used: dropped
        }
        // Lua writes t[3] of {"a", nil, "c"} as a key: put it back in its place, leaving the hole
        const double reach = static_cast<double>(a.size() + len + 8);
        for (auto& kv : numbered) {
            const double n = kv.first;
            if (n >= 1 && n <= reach && std::floor(n) == n) {
                const size_t at = static_cast<size_t>(n);
                if (at > a.size()) {
                    if (!charge((at - a.size()) * NODE_COST)) return false;
                    a.resize(at);
                }
                a[at - 1] = std::move(kv.second);
            } else if (!kv.second.isNil()) {
                // shortcut: any other number key becomes a string key; no program sends such tables
                m[numberText(n)] = std::move(kv.second);
            }
        }
        trimNils(a);

        height = below + 1;
        seen[slot].cost = expanded - before;
        seen[slot].height = height;
        return true;
    }

    bool read(Value& out, int depth, int& height) {
        height = 0;
        uint8_t t;
        if (depth > MAX_DEPTH || !raw(&t, 1)) return false;
        if (t < 128) {  // small int
            out = Value(t - 27);
            return charge(NODE_COST);
        }
        if (t < 192) return reference(t - 128, out, depth, height);
        if (t < 224) return string(t - 192, out);
        switch (t) {
            case 240: return table(out, depth, height);
            case 253: {  // table with a metatable: read and ignore the metatable
                if (!table(out, depth, height)) return false;
                Value meta;
                int h = 0;
                return read(meta, depth + 1, h);
            }
            case 243: {
                size_t i;
                return count(i, depth + 1) && reference(i, out, depth, height);
            }
            case 244: {
                size_t len;
                return count(len, depth + 1) && string(len, out);
            }
            case 245: {
                int32_t l;
                if (!raw(&l, 4)) return false;
                out = Value(static_cast<double>(l));
                return charge(NODE_COST);
            }
            case 246: {
                double d;
                if (!raw(&d, 8)) return false;
                out = Value(d);
                return charge(NODE_COST);
            }
            case 247: out = Value(); return charge(NODE_COST);
            case 248: out = Value(false); return charge(NODE_COST);
            case 249: out = Value(true); return charge(NODE_COST);
            case 250: {
                int16_t s;
                if (!raw(&s, 2)) return false;
                out = Value(static_cast<int>(s));
                return charge(NODE_COST);
            }
            default: return false;  // resources, classes and cdata: nothing registers them
        }
    }
};

}  // namespace

std::string bitserDumps(const Value& v) {
    std::string out;
    writeValue(out, v, 0);
    return out;
}

bool bitserLoads(const std::string& data, Value& out) {
    try {
        Reader r{data, 0, 0, {}};
        Value v;
        int height = 0;
        if (!r.read(v, 0, height)) return false;  // trailing bytes are ignored, as in bitser.loads
        out = std::move(v);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

// ------------------------------------------------------------------------------------------------ JSON

namespace {

struct Json {
    const std::string& text;
    size_t pos = 0;

    char peek(size_t ahead = 0) const { return pos + ahead < text.size() ? text[pos + ahead] : '\0'; }
    bool more() const { return pos < text.size(); }
    void skip() {
        while (more() && (peek() == ' ' || peek() == '\n' || peek() == '\r' || peek() == '\t')) pos++;
    }
    bool literal(const char* word) {
        const size_t n = std::strlen(word);
        if (text.compare(pos, n, word) != 0) return false;
        pos += n;
        return true;
    }
    static bool isDigit(char c) { return c >= '0' && c <= '9'; }

    bool hex4(size_t at, unsigned& value) const {
        if (at + 4 > text.size()) return false;
        value = 0;
        for (size_t i = at; i < at + 4; i++) {
            const char c = text[i];
            int d;
            if (isDigit(c)) d = c - '0';
            else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
            else return false;
            value = value * 16 + d;
        }
        return true;
    }

    static void utf8(std::string& s, unsigned cp) {
        auto put = [&](unsigned b) { s += static_cast<char>(b); };
        if (cp <= 127) {
            put(cp);
        } else if (cp <= 2047) {
            put(0xC0 + cp / 0x40);
            put(0x80 + cp % 0x40);
        } else if (cp <= 65535) {
            if (cp >= 0xD800 && cp <= 0xDFFF) {  // a lone surrogate
                s += '?';
                return;
            }
            put(0xE0 + cp / 0x1000);
            put(0x80 + cp / 0x40 % 0x40);
            put(0x80 + cp % 0x40);
        } else {
            put(0xF0 + cp / 0x40000);
            put(0x80 + cp / 0x1000 % 0x40);
            put(0x80 + cp / 0x40 % 0x40);
            put(0x80 + cp % 0x40);
        }
    }

    bool string(std::string& s) {
        if (peek() != '"') return false;
        pos++;
        while (more()) {
            const char c = text[pos];
            if (c == '"') {
                pos++;
                return true;
            }
            if (c != '\\') {
                s += c;
                pos++;
                continue;
            }
            if (pos + 1 >= text.size()) return false;
            const char e = text[pos + 1];
            unsigned cp = 0;
            if (e == 'u' && hex4(pos + 2, cp)) {
                pos += 6;
                unsigned lo = 0;
                if (cp >= 0xD800 && cp <= 0xDBFF && peek() == '\\' && peek(1) == 'u' && hex4(pos + 2, lo) &&
                    lo >= 0xDC00 && lo <= 0xDFFF) {
                    pos += 6;
                    cp = 0x2400 + (cp - 0xD800) * 0x400 + lo;
                }
                utf8(s, cp);
                continue;
            }
            switch (e) {
                case 'b': s += '\b'; break;
                case 'f': s += '\f'; break;
                case 'n': s += '\n'; break;
                case 'r': s += '\r'; break;
                case 't': s += '\t'; break;
                default: s += e; break;
            }
            pos += 2;
        }
        return false;  // unclosed string
    }

    bool number(Value& out) {
        const size_t start = pos;
        if (peek() == '-') pos++;
        if (!isDigit(peek())) return false;
        if (peek() == '0') pos++;
        else
            while (isDigit(peek())) pos++;
        if (peek() == '.' && isDigit(peek(1))) {
            pos++;
            while (isDigit(peek())) pos++;
        }
        if (peek() == 'e' || peek() == 'E') {
            const size_t sign = (peek(1) == '+' || peek(1) == '-') ? 1 : 0;
            if (isDigit(peek(1 + sign))) {
                pos += 1 + sign;
                while (isDigit(peek())) pos++;
            }
        }
        out = Value(std::strtod(text.substr(start, pos - start).c_str(), nullptr));
        return true;
    }

    bool value(Value& out, int depth) {
        skip();
        if (!more() || depth > MAX_DEPTH) return false;
        const char c = peek();
        if (c == '"') {
            std::string s;
            if (!string(s)) return false;
            out = Value(std::move(s));
            return true;
        }
        if (c == '-' || isDigit(c)) return number(out);
        if (c == '{') {
            pos++;
            skip();
            out = Value::table();
            if (peek() == '}') {
                pos++;
                return true;
            }
            while (more()) {
                std::string key;
                if (!string(key)) return false;
                skip();
                if (peek() != ':') return false;
                pos++;
                skip();
                Value v;
                if (!value(v, depth + 1)) return false;
                out.set(key, std::move(v));
                skip();
                if (peek() == '}') {
                    pos++;
                    return true;
                }
                if (peek() != ',') return false;
                pos++;
                skip();
            }
            return false;
        }
        if (c == '[') {
            pos++;
            skip();
            out = Value::table();
            if (peek() == ']') {
                pos++;
                return true;
            }
            while (more()) {
                Value v;
                if (!value(v, depth + 1)) return false;
                out.arr().push_back(std::move(v));  // null leaves a hole
                skip();
                if (peek() == ']') {
                    pos++;
                    trimNils(out.arr());
                    return true;
                }
                if (peek() != ',') return false;
                pos++;
                skip();
            }
            return false;
        }
        if (literal("true")) {
            out = Value(true);
            return true;
        }
        if (literal("false")) {
            out = Value(false);
            return true;
        }
        if (literal("null")) {
            out = Value();
            return true;
        }
        return false;
    }
};

std::string jsonString(const std::string& s) {
    std::string out = "\"";
    for (const char c : s) {
        switch (c) {
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            default:
                if (static_cast<unsigned char>(c) < 32) {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\u%04x", static_cast<unsigned char>(c));
                    out += buf;
                } else {
                    out += c;
                }
        }
    }
    return out + "\"";
}

std::string pretty(const Value& v, const std::string& indent, int depth) {
    switch (v.type()) {
        case Value::Type::Nil: return "null";
        case Value::Type::Bool: return v.isTrue() ? "true" : "false";
        case Value::Type::String: return jsonString(v.str());
        case Value::Type::Number: {
            const double n = v.num();
            if (std::isnan(n)) return "null";
            if (std::isinf(n)) return n > 0 ? "1e+9999" : "-1e+9999";
            return numberText(n);
        }
        case Value::Type::Table: break;
    }
    if (depth > MAX_DEPTH) return "null";
    std::string out;
    if (v.map().empty()) {
        if (v.arr().empty()) return "[]";
        for (const Value& item : v.arr()) out += (out.empty() ? "" : ", ") + pretty(item, indent, depth + 1);
        return "[ " + out + " ]";
    }
    Value::Map keys = v.map();
    for (size_t i = 0; i < v.arr().size(); i++)
        if (!v.arr()[i].isNil()) keys[std::to_string(i + 1)] = v.arr()[i];
    const std::string inner = indent + "  ";
    for (const auto& kv : keys)
        out += (out.empty() ? "" : ",\n") + inner + jsonString(kv.first) + ": " + pretty(kv.second, inner, depth + 1);
    return "{\n" + out + "\n" + indent + "}";
}

}  // namespace

bool jsonDecode(const std::string& text, Value& out) {
    try {
        const size_t first = text.find_first_not_of(" \t\n\v\f\r");
        if (first == std::string::npos) {  // json:decode returns nil, without an error
            out = Value();
            return true;
        }
        if (text[first] == '<') return false;  // HTML
        Json j{text};
        Value v;
        if (!j.value(v, 0)) return false;
        j.skip();
        if (j.more()) return false;  // trailing garbage
        out = std::move(v);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

std::string jsonEncodePretty(const Value& v) { return pretty(v, "", 0); }

}  // namespace bb
