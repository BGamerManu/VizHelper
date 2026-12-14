// A Lua-like value (nil, boolean, number, string, table) with the three formats the Lua programs use:
// bitser (network messages, badges.dat, branding.dat) and JSON (settings.json, Wikimedia answers).
#pragma once
#include <initializer_list>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace bb {

class Value {
public:
    enum class Type { Nil, Bool, Number, String, Table };
    using Array = std::vector<Value>;
    using Map = std::map<std::string, Value>;

    Value() = default;
    Value(bool b) : type_(Type::Bool), b_(b) {}
    Value(int n) : type_(Type::Number), n_(n) {}
    Value(double n) : type_(Type::Number), n_(n) {}
    Value(const char* s) : type_(Type::String), s_(s) {}
    Value(std::string s) : type_(Type::String), s_(std::move(s)) {}

    static Value table();                                   // {}
    static Value list(std::initializer_list<Value> items);  // {a, b, c}

    Type type() const { return type_; }
    bool isNil() const { return type_ == Type::Nil; }
    bool isBool() const { return type_ == Type::Bool; }
    bool isNumber() const { return type_ == Type::Number; }
    bool isString() const { return type_ == Type::String; }
    bool isTable() const { return type_ == Type::Table; }
    bool truthy() const { return !(type_ == Type::Nil || (type_ == Type::Bool && !b_)); }  // Lua truth
    bool isTrue() const { return type_ == Type::Bool && b_; }                              // == true
    double num(double def = 0) const { return type_ == Type::Number ? n_ : def; }
    const std::string& str() const { return s_; }  // "" when not a string
    std::string str(const std::string& def) const { return type_ == Type::String ? s_ : def; }

    // Tables (reference semantics, like Lua: copying a Value shares the table)
    const Value& operator[](const std::string& key) const;  // nil when absent or not a table
    const Value& at(int i) const;                           // t[i], 1-based; nil when absent
    size_t size() const;                                    // #t
    Value& set(const std::string& key, Value v);            // t.key = v; nil removes. A nil Value becomes a table
    Value& push(Value v);                                   // table.insert(t, v)
    Array& arr();                                           // the array part (1..#t stored 0-based)
    const Array& arr() const;
    Map& map();                                             // the string keys
    const Map& map() const;

private:
    struct TableData;
    TableData& tableRef();
    Type type_ = Type::Nil;
    bool b_ = false;
    double n_ = 0;
    std::string s_;
    std::shared_ptr<TableData> t_;
};

// Wire compatible with lib/bitser.lua in both directions (the reader handles references, the writer need not emit them).
std::string bitserDumps(const Value& v);
// false on malformed or hostile data (never crashes, never reads out of bounds, bounded depth).
bool bitserLoads(const std::string& data, Value& out);

bool jsonDecode(const std::string& text, Value& out);
std::string jsonEncodePretty(const Value& v);

}  // namespace bb
