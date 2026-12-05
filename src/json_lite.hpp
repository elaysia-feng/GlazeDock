#pragma once

#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace gd {

// 轻量零依赖 UTF-8 JSON 值类型
struct JsonValue {
    enum class Type { Null, Bool, Number, String, Array, Object };

    using Array = std::vector<JsonValue>;
    using Object = std::map<std::string, JsonValue>;

    Type type = Type::Null;
    bool boolVal = false;
    double numVal = 0.0;
    std::string strVal;
    Array arrVal;
    Object objVal;

    JsonValue() = default;
    JsonValue(std::nullptr_t) : type(Type::Null) {}
    JsonValue(bool b) : type(Type::Bool), boolVal(b) {}
    JsonValue(int i) : type(Type::Number), numVal(static_cast<double>(i)) {}
    JsonValue(int64_t i) : type(Type::Number), numVal(static_cast<double>(i)) {}
    JsonValue(double d) : type(Type::Number), numVal(d) {}
    JsonValue(const char* s) : type(Type::String), strVal(s ? s : "") {}
    JsonValue(std::string s) : type(Type::String), strVal(std::move(s)) {}
    JsonValue(Array a) : type(Type::Array), arrVal(std::move(a)) {}
    JsonValue(Object o) : type(Type::Object), objVal(std::move(o)) {}

    static JsonValue MakeArray() {
        JsonValue v;
        v.type = Type::Array;
        return v;
    }

    static JsonValue MakeObject() {
        JsonValue v;
        v.type = Type::Object;
        return v;
    }

    bool IsNull() const { return type == Type::Null; }
    bool IsBool() const { return type == Type::Bool; }
    bool IsNumber() const { return type == Type::Number; }
    bool IsString() const { return type == Type::String; }
    bool IsArray() const { return type == Type::Array; }
    bool IsObject() const { return type == Type::Object; }

    std::string AsString(const std::string& def = "") const {
        return IsString() ? strVal : def;
    }
    bool AsBool(bool def = false) const {
        return IsBool() ? boolVal : def;
    }
    int64_t AsInt64(int64_t def = 0) const {
        return IsNumber() ? static_cast<int64_t>(numVal) : def;
    }
    int AsInt(int def = 0) const {
        return IsNumber() ? static_cast<int>(numVal) : def;
    }
    double AsDouble(double def = 0.0) const {
        return IsNumber() ? numVal : def;
    }

    const JsonValue* Get(std::string_view key) const {
        if (!IsObject()) return nullptr;
        auto it = objVal.find(std::string(key));
        return it == objVal.end() ? nullptr : &it->second;
    }

    void Set(const std::string& key, JsonValue val) {
        if (type != Type::Object) {
            type = Type::Object;
            objVal.clear();
        }
        objVal[key] = std::move(val);
    }

    void PushBack(JsonValue val) {
        if (type != Type::Array) {
            type = Type::Array;
            arrVal.clear();
        }
        arrVal.push_back(std::move(val));
    }
};

namespace detail {

class JsonParser {
public:
    explicit JsonParser(std::string_view src) : src_(src), pos_(0) {}

    bool Parse(JsonValue& out) {
        // 跳过 UTF-8 BOM（若存在）
        if (src_.size() >= 3 &&
            static_cast<unsigned char>(src_[0]) == 0xEF &&
            static_cast<unsigned char>(src_[1]) == 0xBB &&
            static_cast<unsigned char>(src_[2]) == 0xBF) {
            pos_ = 3;
        }
        SkipWs();
        if (!ParseValue(out)) return false;
        SkipWs();
        return pos_ == src_.size();
    }

private:
    std::string_view src_;
    size_t pos_;

    void SkipWs() {
        while (pos_ < src_.size()) {
            char c = src_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    bool Match(std::string_view lit) {
        if (pos_ + lit.size() > src_.size()) return false;
        if (src_.substr(pos_, lit.size()) == lit) {
            pos_ += lit.size();
            return true;
        }
        return false;
    }

    bool ParseValue(JsonValue& out) {
        SkipWs();
        if (pos_ >= src_.size()) return false;
        char c = src_[pos_];
        if (c == 'n') {
            if (!Match("null")) return false;
            out = JsonValue(nullptr);
            return true;
        }
        if (c == 't') {
            if (!Match("true")) return false;
            out = JsonValue(true);
            return true;
        }
        if (c == 'f') {
            if (!Match("false")) return false;
            out = JsonValue(false);
            return true;
        }
        if (c == '"') {
            std::string s;
            if (!ParseString(s)) return false;
            out = JsonValue(std::move(s));
            return true;
        }
        if (c == '[') return ParseArray(out);
        if (c == '{') return ParseObject(out);
        if (c == '-' || (c >= '0' && c <= '9')) return ParseNumber(out);
        return false;
    }

    bool ParseHex4(uint32_t& code) {
        if (pos_ + 4 > src_.size()) return false;
        code = 0;
        for (int i = 0; i < 4; ++i) {
            char ch = src_[pos_++];
            code <<= 4;
            if (ch >= '0' && ch <= '9') code |= static_cast<uint32_t>(ch - '0');
            else if (ch >= 'a' && ch <= 'f') code |= static_cast<uint32_t>(ch - 'a' + 10);
            else if (ch >= 'A' && ch <= 'F') code |= static_cast<uint32_t>(ch - 'A' + 10);
            else return false;
        }
        return true;
    }

    static void AppendUtf8(std::string& dst, uint32_t cp) {
        if (cp <= 0x7F) {
            dst.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FF) {
            dst.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
            dst.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            dst.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
            dst.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            dst.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            dst.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
            dst.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            dst.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            dst.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    bool ParseString(std::string& out) {
        if (pos_ >= src_.size() || src_[pos_] != '"') return false;
        ++pos_;
        out.clear();
        while (pos_ < src_.size()) {
            char c = src_[pos_++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos_ >= src_.size()) return false;
                char esc = src_[pos_++];
                switch (esc) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        uint32_t cp = 0;
                        if (!ParseHex4(cp)) return false;
                        // 处理 UTF-16 代理对
                        if (cp >= 0xD800 && cp <= 0xDBFF && pos_ + 2 <= src_.size() &&
                            src_[pos_] == '\\' && src_[pos_ + 1] == 'u') {
                            size_t saved = pos_;
                            pos_ += 2;
                            uint32_t low = 0;
                            if (ParseHex4(low) && low >= 0xDC00 && low <= 0xDFFF) {
                                cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                            } else {
                                pos_ = saved;
                            }
                        }
                        AppendUtf8(out, cp);
                        break;
                    }
                    default:
                        return false;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool ParseNumber(JsonValue& out) {
        size_t start = pos_;
        if (src_[pos_] == '-') ++pos_;
        if (pos_ >= src_.size() || !std::isdigit(static_cast<unsigned char>(src_[pos_]))) return false;
        while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) ++pos_;
        if (pos_ < src_.size() && src_[pos_] == '.') {
            ++pos_;
            if (pos_ >= src_.size() || !std::isdigit(static_cast<unsigned char>(src_[pos_]))) return false;
            while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) ++pos_;
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
            if (pos_ >= src_.size() || !std::isdigit(static_cast<unsigned char>(src_[pos_]))) return false;
            while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_]))) ++pos_;
        }
        std::string numStr(src_.substr(start, pos_ - start));
        char* endPtr = nullptr;
        double d = std::strtod(numStr.c_str(), &endPtr);
        if (endPtr != numStr.c_str() + numStr.size()) return false;
        out = JsonValue(d);
        return true;
    }

    bool ParseArray(JsonValue& out) {
        ++pos_; // skip '['
        out = JsonValue::MakeArray();
        SkipWs();
        if (pos_ < src_.size() && src_[pos_] == ']') {
            ++pos_;
            return true;
        }
        while (true) {
            JsonValue elem;
            if (!ParseValue(elem)) return false;
            out.arrVal.push_back(std::move(elem));
            SkipWs();
            if (pos_ >= src_.size()) return false;
            if (src_[pos_] == ']') {
                ++pos_;
                return true;
            }
            if (src_[pos_] != ',') return false;
            ++pos_;
        }
    }

    bool ParseObject(JsonValue& out) {
        ++pos_; // skip '{'
        out = JsonValue::MakeObject();
        SkipWs();
        if (pos_ < src_.size() && src_[pos_] == '}') {
            ++pos_;
            return true;
        }
        while (true) {
            SkipWs();
            std::string key;
            if (!ParseString(key)) return false;
            SkipWs();
            if (pos_ >= src_.size() || src_[pos_] != ':') return false;
            ++pos_;
            JsonValue val;
            if (!ParseValue(val)) return false;
            out.objVal[std::move(key)] = std::move(val);
            SkipWs();
            if (pos_ >= src_.size()) return false;
            if (src_[pos_] == '}') {
                ++pos_;
                return true;
            }
            if (src_[pos_] != ',') return false;
            ++pos_;
        }
    }
};

inline void EscapeJsonString(std::ostringstream& oss, std::string_view s) {
    oss << '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"': oss << "\\\""; break;
            case '\\': oss << "\\\\"; break;
            case '\b': oss << "\\b"; break;
            case '\f': oss << "\\f"; break;
            case '\n': oss << "\\n"; break;
            case '\r': oss << "\\r"; break;
            case '\t': oss << "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(c));
                    oss << buf;
                } else {
                    oss << static_cast<char>(c);
                }
                break;
        }
    }
    oss << '"';
}

inline void SerializeValue(std::ostringstream& oss, const JsonValue& v, int indent) {
    auto writeIndent = [&](int depth) {
        for (int i = 0; i < depth; ++i) oss << "  ";
    };
    switch (v.type) {
        case JsonValue::Type::Null:
            oss << "null";
            break;
        case JsonValue::Type::Bool:
            oss << (v.boolVal ? "true" : "false");
            break;
        case JsonValue::Type::Number: {
            double intPart = 0.0;
            if (std::isfinite(v.numVal) && std::modf(v.numVal, &intPart) == 0.0 &&
                v.numVal >= -9e15 && v.numVal <= 9e15) {
                oss << static_cast<int64_t>(intPart);
            } else {
                oss << v.numVal;
            }
            break;
        }
        case JsonValue::Type::String:
            EscapeJsonString(oss, v.strVal);
            break;
        case JsonValue::Type::Array:
            if (v.arrVal.empty()) {
                oss << "[]";
                break;
            }
            oss << "[\n";
            for (size_t i = 0; i < v.arrVal.size(); ++i) {
                writeIndent(indent + 1);
                SerializeValue(oss, v.arrVal[i], indent + 1);
                if (i + 1 < v.arrVal.size()) oss << ',';
                oss << '\n';
            }
            writeIndent(indent);
            oss << ']';
            break;
        case JsonValue::Type::Object:
            if (v.objVal.empty()) {
                oss << "{}";
                break;
            }
            oss << "{\n";
            size_t idx = 0;
            for (const auto& [k, val] : v.objVal) {
                writeIndent(indent + 1);
                EscapeJsonString(oss, k);
                oss << ": ";
                SerializeValue(oss, val, indent + 1);
                if (++idx < v.objVal.size()) oss << ',';
                oss << '\n';
            }
            writeIndent(indent);
            oss << '}';
            break;
    }
}

} // namespace detail

inline bool ParseJson(std::string_view src, JsonValue& out) {
    detail::JsonParser parser(src);
    return parser.Parse(out);
}

inline std::string SerializeJson(const JsonValue& v) {
    std::ostringstream oss;
    detail::SerializeValue(oss, v, 0);
    oss << '\n';
    return oss.str();
}

} // namespace gd
