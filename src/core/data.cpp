// SPDX-License-Identifier: MIT
#include "data.hpp"

#include <cctype>
#include <cmath>
#include <cstdlib>

#include "util.hpp"

namespace dq {

using d2d::toLower;
using d2d::trim;

const Value* Value::get(const std::string& key) const {
    if (type != Map) return nullptr;
    for (const auto& kv : keys) {
        if (kv.first == key) return &kv.second;
    }
    return nullptr;
}

std::string Value::str() const {
    switch (type) {
        case String: return text;
        case Bool: return boolean ? "true" : "false";
        case Number: {
            if (!text.empty()) return text;
            double r = std::round(number);
            if (std::fabs(number - r) < 1e-9 && std::fabs(r) < 1e15) return std::to_string(static_cast<long long>(r));
            return std::to_string(number);
        }
        default: return {};
    }
}

std::string Value::str(const std::string& key) const {
    const Value* v = get(key);
    return v ? v->str() : std::string();
}

bool Value::toNumber(double& out) const {
    if (type == Number) {
        out = number;
        return true;
    }
    if (type != String) return false;
    std::string s = trim(text);
    if (s.empty()) return false;
    bool percent = false;
    if (s.back() == '%') {
        percent = true;
        s = trim(s.substr(0, s.size() - 1));
    }
    char* end = nullptr;
    double v = std::strtod(s.c_str(), &end);
    if (end == s.c_str() || *end != '\0') return false;
    out = percent ? v / 100.0 : v;
    return true;
}

bool Value::toBool(bool& out) const {
    if (type == Bool) {
        out = boolean;
        return true;
    }
    std::string s = toLower(trim(str()));
    if (s == "true" || s == "yes" || s == "on" || s == "1") {
        out = true;
        return true;
    }
    if (s == "false" || s == "no" || s == "off" || s == "0") {
        out = false;
        return true;
    }
    return false;
}

std::vector<std::string> Value::strings() const {
    std::vector<std::string> r;
    if (type == List) {
        for (const auto& it : items) {
            if (it.isScalar()) r.push_back(it.str());
        }
    } else if (isScalar()) {
        std::string s = str();
        if (!s.empty()) r.push_back(s);
    }
    return r;
}

// ---------------------------------------------------------------------------
// JSON
// ---------------------------------------------------------------------------
namespace {

class JsonParser {
public:
    explicit JsonParser(const std::string& s) : s_(s) {}

    bool parse(Value& out, std::string& error) {
        skipWs();
        if (!value(out, 0)) {
            error = err_.empty() ? "bad JSON" : err_;
            return false;
        }
        skipWs();
        if (i_ != s_.size()) {
            error = at("unexpected text after the JSON value");
            return false;
        }
        return true;
    }

private:
    const std::string& s_;
    size_t i_ = 0;
    std::string err_;

    std::string at(const std::string& msg) const {
        int line = 1;
        for (size_t k = 0; k < i_ && k < s_.size(); ++k) {
            if (s_[k] == '\n') ++line;
        }
        return "line " + std::to_string(line) + ": " + msg;
    }
    bool fail(const std::string& msg) {
        if (err_.empty()) err_ = at(msg);
        return false;
    }
    void skipWs() {
        while (i_ < s_.size() && (s_[i_] == ' ' || s_[i_] == '\t' || s_[i_] == '\n' || s_[i_] == '\r')) ++i_;
    }
    static void appendUtf8(std::string& out, unsigned cp) {
        if (cp < 0x80) {
            out += static_cast<char>(cp);
        } else if (cp < 0x800) {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }
    bool hex4(unsigned& v) {
        if (i_ + 4 > s_.size()) return false;
        v = 0;
        for (int k = 0; k < 4; ++k) {
            char c = s_[i_++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= static_cast<unsigned>(c - '0');
            else if (c >= 'a' && c <= 'f') v |= static_cast<unsigned>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= static_cast<unsigned>(c - 'A' + 10);
            else return false;
        }
        return true;
    }
    bool string(std::string& out) {
        ++i_;  // opening quote
        while (i_ < s_.size()) {
            char c = s_[i_++];
            if (c == '"') return true;
            if (c != '\\') {
                out += c;
                continue;
            }
            if (i_ >= s_.size()) break;
            char e = s_[i_++];
            switch (e) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    unsigned cp = 0;
                    if (!hex4(cp)) return fail("bad \\u escape");
                    if (cp >= 0xD800 && cp < 0xDC00 && i_ + 1 < s_.size() && s_[i_] == '\\' && s_[i_ + 1] == 'u') {
                        i_ += 2;
                        unsigned lo = 0;
                        if (!hex4(lo)) return fail("bad \\u escape");
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    }
                    appendUtf8(out, cp);
                    break;
                }
                default: return fail("bad escape in a string");
            }
        }
        return fail("string is not closed");
    }
    bool value(Value& v, int depth) {
        if (depth > 200) return fail("too deeply nested");
        skipWs();
        if (i_ >= s_.size()) return fail("unexpected end");
        char c = s_[i_];
        if (c == '{') {
            v.type = Value::Map;
            ++i_;
            skipWs();
            if (i_ < s_.size() && s_[i_] == '}') {
                ++i_;
                return true;
            }
            while (true) {
                skipWs();
                if (i_ >= s_.size() || s_[i_] != '"') return fail("expected a key");
                std::string key;
                if (!string(key)) return false;
                skipWs();
                if (i_ >= s_.size() || s_[i_] != ':') return fail("expected ':'");
                ++i_;
                Value child;
                if (!value(child, depth + 1)) return false;
                v.keys.emplace_back(std::move(key), std::move(child));
                skipWs();
                if (i_ < s_.size() && s_[i_] == ',') {
                    ++i_;
                    continue;
                }
                if (i_ < s_.size() && s_[i_] == '}') {
                    ++i_;
                    return true;
                }
                return fail("expected ',' or '}'");
            }
        }
        if (c == '[') {
            v.type = Value::List;
            ++i_;
            skipWs();
            if (i_ < s_.size() && s_[i_] == ']') {
                ++i_;
                return true;
            }
            while (true) {
                Value child;
                if (!value(child, depth + 1)) return false;
                v.items.push_back(std::move(child));
                skipWs();
                if (i_ < s_.size() && s_[i_] == ',') {
                    ++i_;
                    continue;
                }
                if (i_ < s_.size() && s_[i_] == ']') {
                    ++i_;
                    return true;
                }
                return fail("expected ',' or ']'");
            }
        }
        if (c == '"') {
            v.type = Value::String;
            return string(v.text);
        }
        if (s_.compare(i_, 4, "true") == 0) {
            v.type = Value::Bool;
            v.boolean = true;
            i_ += 4;
            return true;
        }
        if (s_.compare(i_, 5, "false") == 0) {
            v.type = Value::Bool;
            i_ += 5;
            return true;
        }
        if (s_.compare(i_, 4, "null") == 0) {
            i_ += 4;
            return true;
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            size_t start = i_;
            ++i_;
            while (i_ < s_.size() && (std::isdigit(static_cast<unsigned char>(s_[i_])) || s_[i_] == '.' ||
                                      s_[i_] == 'e' || s_[i_] == 'E' || s_[i_] == '+' || s_[i_] == '-'))
                ++i_;
            v.type = Value::Number;
            v.text = s_.substr(start, i_ - start);
            v.number = std::strtod(v.text.c_str(), nullptr);
            return true;
        }
        return fail("unexpected character");
    }
};

// ---------------------------------------------------------------------------
// YAML subset
// ---------------------------------------------------------------------------
struct YLine {
    int indent = 0;
    std::string text;  // without indentation and comment
    std::string raw;   // whole line, for block scalars
    int number = 0;
};

// Removes a comment that starts with '#' outside quotes (at the start or after a space).
std::string stripComment(const std::string& s) {
    char quote = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (quote) {
            if (quote == '"' && c == '\\') {
                ++i;
            } else if (c == quote) {
                if (quote == '\'' && i + 1 < s.size() && s[i + 1] == '\'') ++i;
                else quote = 0;
            }
            continue;
        }
        if (c == '"' || c == '\'') {
            // A quote opens a string only at the start of a scalar.
            size_t k = i;
            while (k > 0 && s[k - 1] == ' ') --k;
            if (k == 0 || s[k - 1] == ':' || s[k - 1] == '-' || s[k - 1] == '[' || s[k - 1] == '{' ||
                s[k - 1] == ',')
                quote = c;
            continue;
        }
        if (c == '#' && (i == 0 || s[i - 1] == ' ' || s[i - 1] == '\t')) return s.substr(0, i);
    }
    return s;
}

int bracketBalance(const std::string& s) {
    int depth = 0;
    char quote = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (quote) {
            if (quote == '"' && c == '\\') ++i;
            else if (c == quote) quote = 0;
            continue;
        }
        if (c == '"' || c == '\'') quote = c;
        else if (c == '[' || c == '{') ++depth;
        else if (c == ']' || c == '}') --depth;
    }
    return depth;
}

class YamlParser {
public:
    explicit YamlParser(const std::string& text) {
        std::vector<std::string> raw = d2d::split(text, '\n');
        for (size_t n = 0; n < raw.size(); ++n) {
            std::string line = raw[n];
            if (!line.empty() && line.back() == '\r') line.pop_back();
            rawLines_.push_back(line);
        }
    }

    bool parse(Value& out, std::string& error) {
        for (size_t n = 0; n < rawLines_.size(); ++n) {
            const std::string& line = rawLines_[n];
            size_t ind = 0;
            while (ind < line.size() && line[ind] == ' ') ++ind;
            if (ind < line.size() && line[ind] == '\t') {
                error = "line " + std::to_string(n + 1) + ": tabs are not allowed for indentation";
                return false;
            }
            std::string body = trim(stripComment(line.substr(ind)));
            if (body.empty() || body == "---" || body == "...") continue;
            YLine y;
            y.indent = static_cast<int>(ind);
            y.text = body;
            y.raw = line;
            y.number = static_cast<int>(n + 1);
            // Flow collections that span several lines are joined into one.
            while (bracketBalance(y.text) > 0 && n + 1 < rawLines_.size()) {
                ++n;
                y.text += " " + trim(stripComment(rawLines_[n]));
            }
            lines_.push_back(y);
        }
        if (lines_.empty()) return true;
        size_t i = 0;
        if (!block(i, lines_[0].indent, out)) {
            error = err_;
            return false;
        }
        if (i < lines_.size()) {
            error = "line " + std::to_string(lines_[i].number) + ": bad indentation";
            return false;
        }
        return true;
    }

private:
    std::vector<std::string> rawLines_;
    std::vector<YLine> lines_;
    std::string err_;

    bool fail(int line, const std::string& msg) {
        if (err_.empty()) err_ = "line " + std::to_string(line) + ": " + msg;
        return false;
    }

    static bool isListItem(const std::string& t) { return t == "-" || d2d::startsWith(t, "- "); }

    // Position of the ':' that ends a map key, or npos.
    static size_t keyColon(const std::string& t) {
        char quote = 0;
        int depth = 0;
        for (size_t i = 0; i < t.size(); ++i) {
            char c = t[i];
            if (quote) {
                if (quote == '"' && c == '\\') ++i;
                else if (c == quote) quote = 0;
                continue;
            }
            if ((c == '"' || c == '\'') && i == 0) {
                quote = c;
                continue;
            }
            if (c == '[' || c == '{') ++depth;
            if (c == ']' || c == '}') --depth;
            if (c == ':' && depth == 0 && (i + 1 == t.size() || t[i + 1] == ' ')) return i;
        }
        return std::string::npos;
    }

    static std::string unquote(const std::string& s) {
        if (s.size() >= 2 && s.front() == '\'' && s.back() == '\'') {
            return d2d::replaceAll(s.substr(1, s.size() - 2), "''", "'");
        }
        if (s.size() >= 2 && s.front() == '"' && s.back() == '"') {
            std::string out;
            for (size_t i = 1; i + 1 < s.size(); ++i) {
                char c = s[i];
                if (c == '\\' && i + 2 < s.size()) {
                    char e = s[++i];
                    if (e == 'n') out += '\n';
                    else if (e == 't') out += '\t';
                    else out += e;
                } else {
                    out += c;
                }
            }
            return out;
        }
        return s;
    }

    static Value scalar(const std::string& raw, int line) {
        Value v;
        v.line = line;
        std::string s = trim(raw);
        if (s.empty() || s == "~" || s == "null" || s == "Null" || s == "NULL") return v;
        v.type = Value::String;
        v.text = unquote(s);
        return v;
    }

    // Splits flow content at commas on depth 0.
    static std::vector<std::string> splitFlow(const std::string& s) {
        std::vector<std::string> parts;
        std::string cur;
        int depth = 0;
        char quote = 0;
        for (size_t i = 0; i < s.size(); ++i) {
            char c = s[i];
            if (quote) {
                cur += c;
                if (quote == '"' && c == '\\' && i + 1 < s.size()) cur += s[++i];
                else if (c == quote) quote = 0;
                continue;
            }
            if (c == '"' || c == '\'') quote = c;
            if (c == '[' || c == '{') ++depth;
            if (c == ']' || c == '}') --depth;
            if (c == ',' && depth == 0) {
                parts.push_back(trim(cur));
                cur.clear();
                continue;
            }
            cur += c;
        }
        if (!trim(cur).empty()) parts.push_back(trim(cur));
        return parts;
    }

    bool inlineValue(const std::string& raw, int line, Value& v) {
        std::string s = trim(raw);
        v.line = line;
        if (!s.empty() && s.front() == '[') {
            if (s.back() != ']') return fail(line, "list is not closed with ']'");
            v.type = Value::List;
            for (const auto& part : splitFlow(s.substr(1, s.size() - 2))) {
                Value item;
                if (!inlineValue(part, line, item)) return false;
                v.items.push_back(std::move(item));
            }
            return true;
        }
        if (!s.empty() && s.front() == '{') {
            if (s.back() != '}') return fail(line, "map is not closed with '}'");
            v.type = Value::Map;
            for (const auto& part : splitFlow(s.substr(1, s.size() - 2))) {
                size_t c = keyColon(part);
                if (c == std::string::npos) return fail(line, "expected 'key: value' in '{...}'");
                Value item;
                if (!inlineValue(part.substr(c + 1), line, item)) return false;
                v.keys.emplace_back(unquote(trim(part.substr(0, c))), std::move(item));
            }
            return true;
        }
        v = scalar(s, line);
        return true;
    }

    // Block scalar (| or >) after the line at index i-1 with indent `parentIndent`.
    std::string blockScalar(size_t& i, int parentIndent, const std::string& style, int headerLine) {
        // Raw lines from the header line + 1 while they are blank or more indented.
        std::vector<std::string> body;
        size_t n = static_cast<size_t>(headerLine);  // index of the next raw line
        int blockIndent = -1;
        while (n < rawLines_.size()) {
            const std::string& line = rawLines_[n];
            size_t ind = 0;
            while (ind < line.size() && line[ind] == ' ') ++ind;
            if (ind == line.size()) {
                body.emplace_back();
                ++n;
                continue;
            }
            if (static_cast<int>(ind) <= parentIndent) break;
            if (blockIndent < 0) blockIndent = static_cast<int>(ind);
            body.push_back(line.substr(std::min(ind, static_cast<size_t>(blockIndent))));
            ++n;
        }
        while (!body.empty() && body.back().empty()) body.pop_back();
        // Skip the parsed lines that belong to the block.
        while (i < lines_.size() && lines_[i].number <= static_cast<int>(n)) ++i;
        std::string out;
        bool folded = style[0] == '>';
        for (size_t k = 0; k < body.size(); ++k) {
            if (k) out += (folded && !body[k].empty() && !body[k - 1].empty()) ? " " : "\n";
            out += body[k];
        }
        if (style.find('-') == std::string::npos) out += "\n";
        return out;
    }

    // Value of a key or list item whose inline text is `rest`, at line index i (already advanced).
    bool childValue(size_t& i, int ownIndent, const std::string& rest, int line, Value& v, bool keyOfMap) {
        std::string r = trim(rest);
        if (r == "|" || r == "|-" || r == "|+" || r == ">" || r == ">-" || r == ">+") {
            v.type = Value::String;
            v.line = line;
            v.text = blockScalar(i, ownIndent, r, line);
            return true;
        }
        if (!r.empty()) return inlineValue(r, line, v);
        if (i < lines_.size() && lines_[i].indent > ownIndent) return block(i, lines_[i].indent, v);
        // "key:" followed by a list on the same indent.
        if (keyOfMap && i < lines_.size() && lines_[i].indent == ownIndent && isListItem(lines_[i].text))
            return block(i, ownIndent, v);
        v = Value();
        v.line = line;
        return true;
    }

    bool block(size_t& i, int indent, Value& out) {
        if (i >= lines_.size()) return true;
        if (isListItem(lines_[i].text)) {
            out.type = Value::List;
            out.line = lines_[i].number;
            while (i < lines_.size() && lines_[i].indent == indent && isListItem(lines_[i].text)) {
                YLine& y = lines_[i];
                std::string rest = y.text == "-" ? std::string() : trim(y.text.substr(2));
                Value item;
                if (!rest.empty() && rest.front() != '[' && rest.front() != '{' && keyColon(rest) != std::string::npos) {
                    // "- key: value" starts a map indented at the item content.
                    size_t offset = y.text.find(rest);
                    y.indent += static_cast<int>(offset);
                    y.text = rest;
                    if (!block(i, y.indent, item)) return false;
                } else {
                    ++i;
                    if (!childValue(i, indent, rest, y.number, item, false)) return false;
                }
                out.items.push_back(std::move(item));
            }
            return true;
        }
        out.type = Value::Map;
        out.line = lines_[i].number;
        while (i < lines_.size() && lines_[i].indent == indent && !isListItem(lines_[i].text)) {
            const YLine& y = lines_[i];
            size_t c = keyColon(y.text);
            if (c == std::string::npos) {
                if (out.keys.empty() && lines_.size() == 1) {
                    out = scalar(y.text, y.number);
                    ++i;
                    return true;
                }
                return fail(y.number, "expected 'key: value'");
            }
            std::string key = unquote(trim(y.text.substr(0, c)));
            std::string rest = y.text.substr(c + 1);
            int number = y.number;
            ++i;
            Value child;
            if (!childValue(i, indent, rest, number, child, true)) return false;
            out.keys.emplace_back(std::move(key), std::move(child));
        }
        if (i < lines_.size() && lines_[i].indent > indent) return fail(lines_[i].number, "bad indentation");
        return true;
    }
};

}  // namespace

bool parseJson(const std::string& text, Value& out, std::string& error) {
    size_t start = 0;
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF && static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF)
        start = 3;
    std::string body = text.substr(start);
    out = Value();
    JsonParser p(body);
    return p.parse(out, error);
}

bool parseYaml(const std::string& text, Value& out, std::string& error) {
    out = Value();
    std::string body = text;
    if (body.size() >= 3 && static_cast<unsigned char>(body[0]) == 0xEF) body = body.substr(3);
    YamlParser p(body);
    return p.parse(out, error);
}

}  // namespace dq
