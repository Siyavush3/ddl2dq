// SPDX-License-Identifier: MIT
#include "ddl.hpp"

#include <algorithm>
#include <cctype>
#include <map>
#include <set>

#include "util.hpp"

namespace dq {

using d2d::iequals;
using d2d::startsWith;
using d2d::toLower;
using d2d::trim;

const char* dialectName(Dialect d) {
    switch (d) {
        case Dialect::ClickHouse: return "clickhouse";
        case Dialect::Postgres: return "postgres";
        case Dialect::Greenplum: return "greenplum";
        default: return "unknown";
    }
}

bool parseDialect(const std::string& text, Dialect& d) {
    std::string s = toLower(trim(text));
    if (s == "clickhouse" || s == "ch") d = Dialect::ClickHouse;
    else if (s == "postgres" || s == "postgresql" || s == "pg") d = Dialect::Postgres;
    else if (s == "greenplum" || s == "gp") d = Dialect::Greenplum;
    else return false;
    return true;
}

bool isPostgresLike(Dialect d) { return d == Dialect::Postgres || d == Dialect::Greenplum; }

std::string tableKey(const std::string& name) {
    std::string out;
    for (char c : name) {
        if (c == '`' || c == '"' || c == '[' || c == ']') continue;
        out += c;
    }
    return toLower(trim(out));
}

std::string Table::key() const { return tableKey(fullName()); }

const Column* Table::column(const std::string& n) const {
    for (const auto& c : columns) {
        if (iequals(c.name, n)) return &c;
    }
    return nullptr;
}

std::string Table::engineFamily() const {
    std::string e = engine == "Distributed" && !localEngine.empty() ? localEngine : engine;
    if (startsWith(e, "Replicated")) e = e.substr(10);
    else if (startsWith(e, "Shared")) e = e.substr(6);
    return e;
}

bool Table::mergesBySortingKey() const {
    std::string e = engineFamily();
    return e == "ReplacingMergeTree" || e == "CollapsingMergeTree" || e == "VersionedCollapsingMergeTree" ||
           e == "AggregatingMergeTree" || e == "SummingMergeTree" || e == "CoalescingMergeTree";
}

namespace {

// ---------------------------------------------------------------------------
// Tokens
// ---------------------------------------------------------------------------
enum class TK { Word, Quoted, String, Number, Sym };

struct Tok {
    TK t = TK::Sym;
    std::string text;  // Quoted: without quotes; String: without quotes, '' unescaped
    int line = 1;
    int depth = 0;  // bracket depth; an opening bracket and its closing one have the same depth
};

using Stmt = std::vector<Tok>;

std::vector<Stmt> tokenize(const std::string& s) {
    std::vector<Stmt> out;
    Stmt cur;
    int line = 1, depth = 0;
    size_t i = 0;
    const size_t n = s.size();
    bool lineStart = true;
    auto push = [&](TK t, std::string text) {
        Tok k;
        k.t = t;
        k.text = std::move(text);
        k.line = line;
        k.depth = depth;
        cur.push_back(std::move(k));
    };
    while (i < n) {
        char c = s[i];
        if (c == '\n') {
            ++line;
            ++i;
            lineStart = true;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v') {
            ++i;
            continue;
        }
        // psql meta-commands (\connect ...) in dumps
        if (lineStart && c == '\\') {
            while (i < n && s[i] != '\n') ++i;
            continue;
        }
        lineStart = false;
        if (c == '-' && i + 1 < n && s[i + 1] == '-') {
            while (i < n && s[i] != '\n') ++i;
            continue;
        }
        if (c == '#' && (i + 1 < n && (s[i + 1] == ' ' || s[i + 1] == '!'))) {  // ClickHouse comment
            while (i < n && s[i] != '\n') ++i;
            continue;
        }
        if (c == '/' && i + 1 < n && s[i + 1] == '*') {
            size_t e = s.find("*/", i + 2);
            if (e == std::string::npos) e = n;
            for (size_t k = i; k < e; ++k) {
                if (s[k] == '\n') ++line;
            }
            i = std::min(n, e + 2);
            continue;
        }
        if (c == '\'') {
            std::string text;
            int startLine = line;
            ++i;
            while (i < n) {
                if (s[i] == '\\' && i + 1 < n) {
                    text += s[i + 1];
                    i += 2;
                    continue;
                }
                if (s[i] == '\'') {
                    if (i + 1 < n && s[i + 1] == '\'') {
                        text += '\'';
                        i += 2;
                        continue;
                    }
                    ++i;
                    break;
                }
                if (s[i] == '\n') ++line;
                text += s[i++];
            }
            Tok k;
            k.t = TK::String;
            k.text = text;
            k.line = startLine;
            k.depth = depth;
            cur.push_back(k);
            continue;
        }
        if (c == '"' || c == '`') {
            std::string text;
            ++i;
            while (i < n) {
                if (s[i] == c) {
                    if (i + 1 < n && s[i + 1] == c) {
                        text += c;
                        i += 2;
                        continue;
                    }
                    ++i;
                    break;
                }
                if (s[i] == '\n') ++line;
                text += s[i++];
            }
            push(TK::Quoted, text);
            continue;
        }
        if (c == '$') {
            // Dollar quoting: $$ ... $$ or $tag$ ... $tag$ (function bodies in dumps)
            size_t e = i + 1;
            while (e < n && (std::isalnum(static_cast<unsigned char>(s[e])) || s[e] == '_')) ++e;
            if (e < n && s[e] == '$') {
                std::string tag = s.substr(i, e - i + 1);
                size_t close = s.find(tag, e + 1);
                if (close == std::string::npos) close = n;
                for (size_t k = i; k < close; ++k) {
                    if (s[k] == '\n') ++line;
                }
                push(TK::String, s.substr(e + 1, close - e - 1));
                i = std::min(n, close + tag.size());
                continue;
            }
        }
        if (std::isalpha(static_cast<unsigned char>(c)) || c == '_' || static_cast<unsigned char>(c) >= 0x80) {
            size_t b = i;
            while (i < n && (std::isalnum(static_cast<unsigned char>(s[i])) || s[i] == '_' || s[i] == '$' ||
                             static_cast<unsigned char>(s[i]) >= 0x80))
                ++i;
            push(TK::Word, s.substr(b, i - b));
            continue;
        }
        if (std::isdigit(static_cast<unsigned char>(c))) {
            size_t b = i;
            while (i < n && (std::isalnum(static_cast<unsigned char>(s[i])) || s[i] == '.' || s[i] == '_')) ++i;
            push(TK::Number, s.substr(b, i - b));
            continue;
        }
        if (c == ';' && depth == 0) {
            if (!cur.empty()) out.push_back(std::move(cur));
            cur.clear();
            ++i;
            continue;
        }
        if (c == '(' || c == '[') {
            push(TK::Sym, std::string(1, c));
            ++depth;
            ++i;
            continue;
        }
        if (c == ')' || c == ']') {
            if (depth > 0) --depth;
            push(TK::Sym, std::string(1, c));
            ++i;
            continue;
        }
        if (c == ':' && i + 1 < n && s[i + 1] == ':') {
            push(TK::Sym, "::");
            i += 2;
            continue;
        }
        push(TK::Sym, std::string(1, c));
        ++i;
    }
    if (!cur.empty()) out.push_back(std::move(cur));
    return out;
}

bool isWord(const Tok& t, const char* w) { return t.t == TK::Word && iequals(t.text, w); }
bool isSym(const Tok& t, const char* s) { return t.t == TK::Sym && t.text == s; }

// Text of tokens [b, e) as SQL, with quotes put back where needed.
std::string tokText(const Stmt& st, size_t b, size_t e, bool chQuotes = false) {
    std::string out;
    for (size_t k = b; k < e && k < st.size(); ++k) {
        const Tok& t = st[k];
        std::string piece;
        switch (t.t) {
            case TK::String: piece = "'" + d2d::replaceAll(t.text, "'", "''") + "'"; break;
            case TK::Quoted: {
                bool plain = !t.text.empty() && !std::isdigit(static_cast<unsigned char>(t.text[0]));
                for (char c : t.text) {
                    if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) plain = false;
                }
                if (plain && !chQuotes && t.text != toLower(t.text)) plain = false;
                piece = plain ? t.text : (chQuotes ? "`" + t.text + "`" : "\"" + t.text + "\"");
                break;
            }
            default: piece = t.text;
        }
        if (!out.empty()) {
            const Tok& prev = st[k - 1];
            bool noSpace = isSym(t, ")") || isSym(t, ",") || isSym(t, ".") || isSym(prev, "(") || isSym(prev, ".") ||
                           isSym(t, "]") || isSym(prev, "[") || isSym(t, "::") || isSym(prev, "::") ||
                           ((isSym(t, "(") || isSym(t, "[")) && (prev.t == TK::Word || prev.t == TK::Quoted));
            if (!noSpace) out += ' ';
        }
        out += piece;
    }
    return out;
}

// Splits tokens [b, e) at commas on depth `depth`.
std::vector<std::pair<size_t, size_t>> splitItems(const Stmt& st, size_t b, size_t e, int depth) {
    std::vector<std::pair<size_t, size_t>> items;
    size_t start = b;
    for (size_t k = b; k < e; ++k) {
        if (isSym(st[k], ",") && st[k].depth == depth) {
            if (k > start) items.emplace_back(start, k);
            start = k + 1;
        }
    }
    if (e > start) items.emplace_back(start, e);
    return items;
}

// Index of the bracket that closes the one at `open`.
size_t closing(const Stmt& st, size_t open) {
    for (size_t k = open + 1; k < st.size(); ++k) {
        if ((isSym(st[k], ")") || isSym(st[k], "]")) && st[k].depth == st[open].depth) return k;
    }
    return st.size();
}

// Dotted name starting at p. Returns the parts; p moves past the name.
std::vector<std::string> parseName(const Stmt& st, size_t& p) {
    std::vector<std::string> parts;
    while (p < st.size() && (st[p].t == TK::Word || st[p].t == TK::Quoted)) {
        parts.push_back(st[p].text);
        ++p;
        if (p < st.size() && isSym(st[p], ".")) {
            ++p;
            continue;
        }
        break;
    }
    return parts;
}

void setName(Table& t, const std::vector<std::string>& parts) {
    if (parts.empty()) return;
    t.name = parts.back();
    if (parts.size() >= 2) t.schema = parts[parts.size() - 2];
}

std::string joinName(const std::vector<std::string>& parts) {
    std::string r;
    for (size_t i = (parts.size() > 2 ? parts.size() - 2 : 0); i < parts.size(); ++i) {
        if (!r.empty()) r += ".";
        r += parts[i];
    }
    return r;
}

// Elements of a key expression: "(a, b)", "tuple(a, b)", "a" -> {"a", "b"} / {"a"}.
std::vector<std::string> keyElements(const Stmt& st, size_t b, size_t e, bool ch) {
    if (b >= e) return {};
    size_t inner = b;
    if (isWord(st[b], "tuple") && b + 1 < e && isSym(st[b + 1], "(")) inner = b + 1;
    if (isSym(st[inner], "(") && closing(st, inner) == e - 1) {
        std::vector<std::string> r;
        for (auto& it : splitItems(st, inner + 1, e - 1, st[inner].depth + 1)) r.push_back(tokText(st, it.first, it.second, ch));
        return r;
    }
    return {tokText(st, b, e, ch)};
}

// ---------------------------------------------------------------------------
// Types
// ---------------------------------------------------------------------------
std::string stripWrapper(const std::string& type, const char* wrapper, bool& found) {
    std::string low = toLower(type);
    std::string w = std::string(wrapper) + "(";
    if (startsWith(low, w) && !type.empty() && type.back() == ')') {
        found = true;
        return trim(type.substr(w.size(), type.size() - w.size() - 1));
    }
    return type;
}

TypeClass classify(const std::string& base) {
    static const std::map<std::string, TypeClass> m = {
        {"string", TypeClass::String},       {"fixedstring", TypeClass::String}, {"varchar", TypeClass::String},
        {"character varying", TypeClass::String}, {"char", TypeClass::String}, {"character", TypeClass::String},
        {"text", TypeClass::String},         {"bpchar", TypeClass::String},     {"citext", TypeClass::String},
        {"nvarchar", TypeClass::String},     {"int8", TypeClass::Integer},      {"int16", TypeClass::Integer},
        {"int32", TypeClass::Integer},       {"int64", TypeClass::Integer},     {"int128", TypeClass::Integer},
        {"int256", TypeClass::Integer},      {"uint8", TypeClass::Integer},     {"uint16", TypeClass::Integer},
        {"uint32", TypeClass::Integer},      {"uint64", TypeClass::Integer},    {"uint128", TypeClass::Integer},
        {"uint256", TypeClass::Integer},     {"smallint", TypeClass::Integer},  {"integer", TypeClass::Integer},
        {"int", TypeClass::Integer},         {"bigint", TypeClass::Integer},    {"int2", TypeClass::Integer},
        {"int4", TypeClass::Integer},        {"serial", TypeClass::Integer},    {"bigserial", TypeClass::Integer},
        {"smallserial", TypeClass::Integer}, {"serial4", TypeClass::Integer},   {"serial8", TypeClass::Integer},
        {"decimal", TypeClass::Decimal},     {"numeric", TypeClass::Decimal},   {"decimal32", TypeClass::Decimal},
        {"decimal64", TypeClass::Decimal},   {"decimal128", TypeClass::Decimal}, {"decimal256", TypeClass::Decimal},
        {"float32", TypeClass::Float},       {"float64", TypeClass::Float},     {"real", TypeClass::Float},
        {"double precision", TypeClass::Float}, {"float8", TypeClass::Float},   {"float4", TypeClass::Float},
        {"float", TypeClass::Float},         {"double", TypeClass::Float},      {"date", TypeClass::Date},
        {"date32", TypeClass::Date},         {"datetime", TypeClass::DateTime}, {"datetime64", TypeClass::DateTime},
        {"timestamp", TypeClass::DateTime},  {"timestamptz", TypeClass::DateTime},
        {"timestamp without time zone", TypeClass::DateTime}, {"timestamp with time zone", TypeClass::DateTime},
        {"bool", TypeClass::Bool},           {"boolean", TypeClass::Bool},      {"uuid", TypeClass::Uuid},
        {"enum8", TypeClass::Enum},          {"enum16", TypeClass::Enum},       {"enum", TypeClass::Enum},
        {"array", TypeClass::Array},         {"map", TypeClass::Map}};
    auto it = m.find(base);
    return it == m.end() ? TypeClass::Other : it->second;
}

// Values of Enum8('a' = 1, 'b' = 2).
std::vector<std::string> enumValues(const std::string& args) {
    std::vector<std::string> r;
    for (size_t i = 0; i < args.size(); ++i) {
        if (args[i] != '\'') continue;
        std::string v;
        size_t k = i + 1;
        while (k < args.size()) {
            if (args[k] == '\\' && k + 1 < args.size()) {
                v += args[k + 1];
                k += 2;
                continue;
            }
            if (args[k] == '\'') {
                if (k + 1 < args.size() && args[k + 1] == '\'') {
                    v += '\'';
                    k += 2;
                    continue;
                }
                break;
            }
            v += args[k++];
        }
        r.push_back(v);
        i = k;
        // Skip "= 1"
        while (i + 1 < args.size() && args[i + 1] != ',') ++i;
    }
    return r;
}

void setType(Column& c, const std::string& type, Dialect d) {
    c.type = type;
    std::string t = trim(type);
    bool nullableWrap = false, lc = false;
    for (int guard = 0; guard < 4; ++guard) {
        bool f1 = false, f2 = false;
        t = stripWrapper(t, "nullable", f1);
        t = stripWrapper(t, "lowcardinality", f2);
        nullableWrap |= f1;
        lc |= f2;
        if (!f1 && !f2) break;
    }
    std::string low = toLower(t);
    bool array = false;
    if (d2d::endsWith(low, "[]")) {
        array = true;
        low = trim(low.substr(0, low.size() - 2));
    }
    size_t paren = low.find('(');
    std::string args = paren == std::string::npos ? std::string() : t.substr(paren + 1, t.size() > paren + 1 ? t.size() - paren - 2 : 0);
    std::string base = trim(paren == std::string::npos ? low : low.substr(0, paren));
    // "character varying(10)" -> "character varying"
    c.baseType = base;
    c.cls = array ? TypeClass::Array : classify(base);
    if (c.cls == TypeClass::Other && startsWith(base, "timestamp")) c.cls = TypeClass::DateTime;
    if (c.cls == TypeClass::Other && (startsWith(base, "varchar") || startsWith(base, "character"))) c.cls = TypeClass::String;
    if (c.cls == TypeClass::Enum) c.enumValues = enumValues(args);
    c.declaredNullable = nullableWrap;
    (void)lc;
    (void)d;
}

// ---------------------------------------------------------------------------
// Statements
// ---------------------------------------------------------------------------
const std::set<std::string>& columnStops() {
    static const std::set<std::string> s = {"not",     "null",         "default",  "primary", "unique",   "check",
                                            "references", "constraint", "collate", "generated", "materialized",
                                            "alias",   "ephemeral",    "codec",    "ttl",     "comment",  "encoding",
                                            "settings", "statistics",  "identity", "auto_increment"};
    return s;
}

const std::set<std::string>& optionWords() {
    static const std::set<std::string> s = {"engine",  "order",   "primary", "partition", "sample",  "ttl",
                                            "settings", "comment", "distributed", "with", "tablespace", "inherits",
                                            "using",   "without", "on",      "as",        "server",  "options",
                                            "empty"};
    return s;
}

bool isOptionStart(const Stmt& st, size_t k) {
    const Tok& t = st[k];
    if (t.t != TK::Word || t.depth != 0) return false;
    std::string w = toLower(t.text);
    if (!optionWords().count(w)) return false;
    auto next = [&](const char* word) { return k + 1 < st.size() && isWord(st[k + 1], word); };
    if (w == "order" || w == "partition" || w == "sample") return next("by");
    if (w == "primary") return next("key");
    if (w == "with") return k + 1 < st.size() && (isSym(st[k + 1], "(") || isWord(st[k + 1], "oids"));
    if (w == "on") return next("commit") || next("cluster");
    if (w == "without") return next("oids");
    return true;
}

// A CHECK expression of the form "col IN ('a', 'b')" or "col = ANY (ARRAY['a', 'b'])"
// (as pg_dump writes it: "((status)::text = ANY ((ARRAY['a'::character varying])::text[]))").
bool checkInList(const Stmt& st, size_t b, size_t e, std::string& column, std::vector<std::string>& values) {
    static const std::set<std::string> allowed = {"in", "any", "array", "text", "varchar", "character", "varying",
                                                  "bpchar", "string"};
    bool op = false;
    for (size_t j = b; j < e; ++j) {
        const Tok& t = st[j];
        if (t.t == TK::String) {
            values.push_back(t.text);
        } else if (t.t == TK::Word || t.t == TK::Quoted) {
            std::string w = toLower(t.text);
            if (j > b && isSym(st[j - 1], "::")) continue;  // a cast
            if (t.t == TK::Word && allowed.count(w)) {
                if (w == "in" || w == "any") op = true;
                continue;
            }
            if (!column.empty()) return false;  // a second column or a function
            column = t.text;
        } else if (t.t == TK::Number) {
            return false;
        }
    }
    return op && !column.empty() && !values.empty();
}

class StatementParser {
public:
    StatementParser(const Stmt& st, const std::string& file, DdlResult& res) : st_(st), file_(file), res_(res) {}

    void run() {
        if (st_.empty()) return;
        size_t p = 0;
        if (isWord(st_[p], "create")) {
            ++p;
            createStatement(p);
        } else if (isWord(st_[p], "alter")) {
            ++p;
            alterStatement(p);
        }
    }

private:
    const Stmt& st_;
    const std::string& file_;
    DdlResult& res_;

    bool word(size_t p, const char* w) const { return p < st_.size() && isWord(st_[p], w); }
    bool sym(size_t p, const char* s) const { return p < st_.size() && isSym(st_[p], s); }

    void skipOnCluster(size_t& p) {
        if (word(p, "on") && word(p + 1, "cluster")) {
            p += 2;
            if (p < st_.size()) ++p;  // name, 'name' or '{cluster}'
        }
    }

    void createStatement(size_t p) {
        bool temporary = false, unique = false;
        while (p < st_.size()) {
            if (word(p, "or") && word(p + 1, "replace")) {
                p += 2;
            } else if (word(p, "temporary") || word(p, "temp")) {
                temporary = true;
                ++p;
            } else if (word(p, "global") || word(p, "local") || word(p, "unlogged") || word(p, "external") ||
                       word(p, "readable") || word(p, "writable") || word(p, "web") || word(p, "foreign")) {
                ++p;
            } else if (word(p, "unique")) {
                unique = true;
                ++p;
            } else {
                break;
            }
        }
        if (word(p, "table")) {
            createTable(p + 1, temporary);
        } else if (unique && word(p, "index")) {
            uniqueIndex(p + 1);
        }
    }

    void createTable(size_t p, bool temporary) {
        if (word(p, "if") && word(p + 1, "not") && word(p + 2, "exists")) p += 3;
        Table t;
        t.file = file_;
        t.line = p < st_.size() ? st_[p].line : 0;
        t.temporary = temporary;
        setName(t, parseName(st_, p));
        if (t.name.empty()) return;
        skipOnCluster(p);
        if (word(p, "partition") && word(p + 1, "of")) return;  // a partition of another table
        bool chMarker = false;
        if (word(p, "as")) {
            // CREATE TABLE x AS y [ENGINE ...] (ClickHouse) or CREATE TABLE x AS SELECT ...
            ++p;
            if (word(p, "select") || word(p, "with") || sym(p, "(")) {
                res_.warnings.push_back(file_ + ":" + std::to_string(t.line) + ": " + t.fullName() +
                                        ": CREATE TABLE ... AS SELECT has no column list, skipped");
                return;
            }
            size_t q = p;
            auto parts = parseName(st_, q);
            if (!parts.empty() && sym(q, "(")) {
                // AS table_function(...) such as remote(...): skip
                return;
            }
            t.asTable = joinName(parts);
            p = q;
            chMarker = true;
        } else if (sym(p, "(")) {
            size_t close = closing(st_, p);
            columnList(t, p + 1, close, st_[p].depth + 1);
            p = close + 1;
        } else {
            return;
        }
        options(t, p);
        detectDialect(t, chMarker);
        res_.tables.push_back(std::move(t));
    }

    void columnList(Table& t, size_t b, size_t e, int depth) {
        for (auto& it : splitItems(st_, b, e, depth)) {
            size_t ib = it.first, ie = it.second;
            if (ib >= ie) continue;
            const Tok& first = st_[ib];
            if (first.t == TK::Word) {
                std::string w = toLower(first.text);
                if (w == "constraint") {
                    size_t k = ib + 2;  // CONSTRAINT name ...
                    tableConstraint(t, k, ie, depth);
                    continue;
                }
                if (w == "primary" && word(ib + 1, "key")) {
                    tableConstraint(t, ib, ie, depth);
                    continue;
                }
                if (w == "unique" && (sym(ib + 1, "(") || word(ib + 1, "nulls") || word(ib + 1, "key"))) {
                    tableConstraint(t, ib, ie, depth);
                    continue;
                }
                if (w == "check" || w == "foreign" || w == "exclude" || w == "projection") {
                    tableConstraint(t, ib, ie, depth);
                    continue;
                }
                if (w == "index" && ie - ib >= 3) {
                    bool hasType = false;
                    for (size_t k = ib; k < ie; ++k) hasType |= isWord(st_[k], "type");
                    if (hasType) continue;  // ClickHouse data skipping index
                }
                if (w == "like" && ie - ib >= 2) {
                    size_t k = ib + 1;
                    t.asTable = joinName(parseName(st_, k));
                    continue;
                }
                if (w == "period" || w == "key") continue;
            }
            column(t, ib, ie, depth);
        }
    }

    void tableConstraint(Table& t, size_t k, size_t e, int depth) {
        (void)depth;
        if (k >= e) return;
        auto keyList = [&](size_t from) {
            std::vector<std::string> cols;
            size_t q = from;
            while (q < e && !sym(q, "(")) ++q;
            if (q < e) {
                size_t c = closing(st_, q);
                for (auto& it : splitItems(st_, q + 1, c, st_[q].depth + 1)) cols.push_back(tokText(st_, it.first, it.second));
            } else if (from < e) {
                // ClickHouse: PRIMARY KEY a
                cols.push_back(tokText(st_, from, e, true));
            }
            return cols;
        };
        if (word(k, "primary") && word(k + 1, "key")) {
            t.primaryKey = keyList(k + 2);
        } else if (word(k, "unique")) {
            auto cols = keyList(k + 1);
            if (!cols.empty()) t.uniqueKeys.push_back(cols);
        } else if (word(k, "check")) {
            size_t b = k + 1;
            t.checks.push_back(tokText(st_, b, e));
            std::string col;
            std::vector<std::string> values;
            if (checkInList(st_, b, e, col, values)) applyValues(t, col, values);
        }
    }

    void applyValues(Table& t, const std::string& col, const std::vector<std::string>& values) {
        for (auto& c : t.columns) {
            if (iequals(c.name, col) && c.enumValues.empty()) c.enumValues = values;
        }
    }

    void column(Table& t, size_t b, size_t e, int depth) {
        Column c;
        if (st_[b].t != TK::Word && st_[b].t != TK::Quoted) return;
        c.name = st_[b].text;
        c.line = st_[b].line;
        size_t k = b + 1;
        size_t typeEnd = k;
        while (typeEnd < e) {
            const Tok& tk = st_[typeEnd];
            if (tk.depth == depth && tk.t == TK::Word && columnStops().count(toLower(tk.text))) break;
            ++typeEnd;
        }
        bool pgNotNull = false, explicitNull = false;
        std::string type = tokText(st_, k, typeEnd);
        Dialect guess = looksClickHouseType(type) ? Dialect::ClickHouse : Dialect::Postgres;
        setType(c, type, guess);
        k = typeEnd;
        while (k < e) {
            const Tok& tk = st_[k];
            if (tk.depth != depth) {
                ++k;
                continue;
            }
            if (isWord(tk, "not") && word(k + 1, "null")) {
                pgNotNull = true;
                k += 2;
            } else if (isWord(tk, "null")) {
                explicitNull = true;
                ++k;
            } else if (isWord(tk, "primary") && word(k + 1, "key")) {
                t.primaryKey = {c.name};
                pgNotNull = true;
                k += 2;
            } else if (isWord(tk, "unique")) {
                t.uniqueKeys.push_back({c.name});
                ++k;
            } else if (isWord(tk, "check") && sym(k + 1, "(")) {
                size_t close = closing(st_, k + 1);
                std::string col;
                std::vector<std::string> values;
                t.checks.push_back(tokText(st_, k + 1, close + 1));
                if (checkInList(st_, k + 1, close + 1, col, values) && iequals(col, c.name)) c.enumValues = values;
                k = close + 1;
            } else if (isWord(tk, "alias") || isWord(tk, "ephemeral")) {
                c.computed = true;
                ++k;
            } else if (isWord(tk, "comment") && k + 1 < e && st_[k + 1].t == TK::String) {
                c.comment = st_[k + 1].text;
                k += 2;
            } else {
                ++k;
            }
        }
        c.declaredNotNull = pgNotNull;
        if (explicitNull) c.declaredNullable = true;
        t.columns.push_back(std::move(c));
    }

    static bool looksClickHouseType(const std::string& type) {
        static const char* const marks[] = {"Nullable(", "LowCardinality(", "DateTime64", "DateTime", "UInt8",
                                            "UInt16", "UInt32", "UInt64", "UInt128", "UInt256", "Int8", "Int16",
                                            "Int32", "Int64", "Int128", "Int256", "Float32", "Float64", "String",
                                            "FixedString", "Enum8", "Enum16", "Array(", "Map(", "Tuple(", "Decimal32",
                                            "Decimal64", "Decimal128", "Date32", "UUID", "Bool", "IPv4", "IPv6"};
        for (const char* m : marks) {
            if (startsWith(type, m)) return true;
        }
        return type == "Date";
    }

    // Expression tokens of an option: from b up to the next option keyword on depth 0.
    size_t optionEnd(size_t b) const {
        size_t k = b;
        while (k < st_.size() && !isOptionStart(st_, k)) ++k;
        return k;
    }

    void options(Table& t, size_t p) {
        while (p < st_.size()) {
            if (word(p, "engine")) {
                ++p;
                if (sym(p, "=")) ++p;
                if (p < st_.size() && st_[p].t == TK::Word) {
                    t.engine = st_[p].text;
                    ++p;
                    if (sym(p, "(")) {
                        size_t c = closing(st_, p);
                        t.engineArgs = tokText(st_, p + 1, c, true);
                        distributedArgs(t, p + 1, c);
                        p = c + 1;
                    }
                }
            } else if (word(p, "order") && word(p + 1, "by")) {
                size_t e = optionEnd(p + 2);
                t.orderBy = keyElements(st_, p + 2, e, true);
                p = e;
            } else if (word(p, "primary") && word(p + 1, "key")) {
                size_t e = optionEnd(p + 2);
                t.primaryKey = keyElements(st_, p + 2, e, true);
                p = e;
            } else if (word(p, "partition") && word(p + 1, "by")) {
                size_t b = p + 2, e = optionEnd(b);
                if (word(b, "range") || word(b, "list") || word(b, "hash")) {
                    size_t q = b + 1;
                    if (sym(q, "(")) {
                        size_t c = closing(st_, q);
                        for (auto& it : splitItems(st_, q + 1, c, st_[q].depth + 1))
                            t.partitionBy.push_back(tokText(st_, it.first, it.second));
                    }
                } else {
                    t.partitionBy = keyElements(st_, b, e, true);
                }
                p = e;
            } else if (word(p, "distributed")) {
                if (t.dialect == Dialect::Unknown) t.dialect = Dialect::Greenplum;
                if (word(p + 1, "by") && sym(p + 2, "(")) {
                    size_t c = closing(st_, p + 2);
                    for (auto& it : splitItems(st_, p + 3, c, st_[p + 2].depth + 1))
                        t.distributedBy.push_back(tokText(st_, it.first, it.second));
                    p = c + 1;
                } else {
                    p += 2;
                }
            } else if (word(p, "with") && sym(p + 1, "(")) {
                size_t c = closing(st_, p + 1);
                std::string w = toLower(tokText(st_, p + 2, c));
                if (w.find("appendonly") != std::string::npos || w.find("appendoptimized") != std::string::npos ||
                    w.find("orientation") != std::string::npos)
                    t.dialect = Dialect::Greenplum;
                p = c + 1;
            } else if (word(p, "comment") && p + 1 < st_.size() && st_[p + 1].t == TK::String) {
                t.comment = st_[p + 1].text;
                p += 2;
            } else if (word(p, "as") && (word(p + 1, "select") || word(p + 1, "with") || sym(p + 1, "("))) {
                break;  // CREATE TABLE ... ENGINE = ... AS SELECT
            } else {
                ++p;
            }
        }
    }

    void distributedArgs(Table& t, size_t b, size_t e) {
        if (t.engine != "Distributed") return;
        auto items = splitItems(st_, b, e, st_[b > 0 ? b - 1 : 0].depth + 1);
        if (items.size() < 3) return;
        auto arg = [&](size_t i) {
            auto [ib, ie] = items[i];
            if (ie - ib == 1 && (st_[ib].t == TK::String || st_[ib].t == TK::Word || st_[ib].t == TK::Quoted))
                return st_[ib].text;
            if (isWord(st_[ib], "currentDatabase")) return std::string();
            return tokText(st_, ib, ie, true);
        };
        std::string db = arg(1), table = arg(2);
        if (db.empty()) db = t.schema;
        t.distributedOver = db.empty() ? table : db + "." + table;
    }

    void detectDialect(Table& t, bool chMarker) {
        if (t.dialect == Dialect::Greenplum) return;
        if (!t.engine.empty() || chMarker || !t.orderBy.empty()) {
            t.dialect = Dialect::ClickHouse;
            return;
        }
        for (size_t k = 0; k < st_.size(); ++k) {
            if (isWord(st_[k], "on") && word(k + 1, "cluster")) {
                t.dialect = Dialect::ClickHouse;
                return;
            }
        }
        int ch = 0, pg = 0;
        for (const auto& c : t.columns) {
            if (looksClickHouseType(c.type)) ++ch;
            else ++pg;
        }
        if (ch > pg) {
            t.dialect = Dialect::ClickHouse;
        } else if (pg > 0) {
            t.dialect = Dialect::Unknown;  // PostgreSQL or Greenplum: decided by the file
        }
    }

    void alterStatement(size_t p) {
        if (!word(p, "table")) return;
        ++p;
        if (word(p, "if") && word(p + 1, "exists")) p += 2;
        if (word(p, "only")) ++p;
        Table t;
        t.alterOnly = true;
        t.file = file_;
        t.line = p < st_.size() ? st_[p].line : 0;
        setName(t, parseName(st_, p));
        if (t.name.empty()) return;
        skipOnCluster(p);
        for (auto& it : splitItems(st_, p, st_.size(), 0)) {
            size_t k = it.first, e = it.second;
            if (word(k, "add")) {
                ++k;
                if (word(k, "constraint")) k += 2;
                if (word(k, "primary") || word(k, "unique") || word(k, "check")) tableConstraint(t, k, e, 1);
            } else if (word(k, "alter")) {
                ++k;
                if (word(k, "column")) ++k;
                if (k < e && word(k + 1, "set") && word(k + 2, "not") && word(k + 3, "null"))
                    t.setNotNull.push_back(st_[k].text);
            }
        }
        if (!t.primaryKey.empty() || !t.uniqueKeys.empty() || !t.checks.empty() || !t.setNotNull.empty())
            res_.tables.push_back(std::move(t));
    }

    void uniqueIndex(size_t p) {
        if (word(p, "concurrently")) ++p;
        if (word(p, "if") && word(p + 1, "not") && word(p + 2, "exists")) p += 3;
        if (!word(p, "on")) {
            parseName(st_, p);  // index name
        }
        if (!word(p, "on")) return;
        ++p;
        if (word(p, "only")) ++p;
        Table t;
        t.alterOnly = true;
        t.file = file_;
        t.line = p < st_.size() ? st_[p].line : 0;
        setName(t, parseName(st_, p));
        if (word(p, "using")) p += 2;
        if (!sym(p, "(")) return;
        size_t c = closing(st_, p);
        for (size_t k = c + 1; k < st_.size(); ++k) {
            if (isWord(st_[k], "where")) return;  // partial index: not a table-wide key
        }
        std::vector<std::string> cols;
        for (auto& it : splitItems(st_, p + 1, c, st_[p].depth + 1)) {
            if (it.second - it.first != 1) return;  // expression index
            cols.push_back(st_[it.first].text);
        }
        if (!cols.empty()) {
            t.uniqueKeys.push_back(cols);
            res_.tables.push_back(std::move(t));
        }
    }
};

}  // namespace

void finalizeColumns(Table& t) {
    for (auto& c : t.columns) {
        if (isPostgresLike(t.dialect)) {
            bool inPk = false;
            for (auto& k : t.primaryKey) inPk |= iequals(k, c.name);
            c.nullable = !(c.declaredNotNull || inPk);
        } else {
            c.nullable = c.declaredNullable;
        }
    }
}

std::vector<std::string> columnsIn(const std::string& expr, const Table& t) {
    std::vector<std::string> out;
    std::string word;
    auto flush = [&]() {
        if (!word.empty()) {
            const Column* c = t.column(word);
            if (c && std::find(out.begin(), out.end(), c->name) == out.end()) out.push_back(c->name);
        }
        word.clear();
    };
    bool quote = false;
    for (char ch : expr) {
        if (ch == '\'') {
            flush();
            quote = !quote;
            continue;
        }
        if (quote) continue;
        if (std::isalnum(static_cast<unsigned char>(ch)) || ch == '_' || static_cast<unsigned char>(ch) >= 0x80) {
            word += ch;
        } else if (ch == '`' || ch == '"') {
            continue;
        } else {
            flush();
        }
    }
    flush();
    return out;
}

DdlResult parseDdl(const std::string& text, const std::string& file, Dialect hint) {
    DdlResult res;
    for (const auto& st : tokenize(text)) {
        StatementParser p(st, file, res);
        p.run();
    }
    // Tables without clear markers take the dialect of the file.
    int ch = 0, gp = 0;
    for (const auto& t : res.tables) {
        if (t.dialect == Dialect::ClickHouse) ++ch;
        if (t.dialect == Dialect::Greenplum) ++gp;
    }
    Dialect fileDialect = hint != Dialect::Unknown ? hint
                          : gp > 0                 ? Dialect::Greenplum
                          : ch > 0                 ? Dialect::ClickHouse
                                                   : Dialect::Postgres;
    for (auto& t : res.tables) {
        if (t.dialect == Dialect::Unknown) t.dialect = fileDialect;
        if (hint == Dialect::Greenplum && t.dialect == Dialect::Postgres) t.dialect = Dialect::Greenplum;
        if (hint == Dialect::Postgres && t.dialect == Dialect::Greenplum) t.dialect = Dialect::Greenplum;
        finalizeColumns(t);
    }
    return res;
}

void resolveTables(std::vector<Table>& tables, std::vector<std::string>& warnings) {
    // 1. Merge ALTER / unique index entries and duplicates into the first CREATE TABLE.
    std::vector<Table> merged;
    std::map<std::string, size_t> index;
    std::vector<Table> alters;
    for (auto& t : tables) {
        if (t.alterOnly) {
            alters.push_back(std::move(t));
            continue;
        }
        auto it = index.find(t.key());
        if (it == index.end()) {
            index[t.key()] = merged.size();
            merged.push_back(std::move(t));
        } else if (merged[it->second].columns.empty() && !t.columns.empty()) {
            merged[it->second] = std::move(t);  // a later full definition wins over an empty one
        }
    }
    auto findTable = [&](const std::string& key, const std::string& schemaHint) -> Table* {
        auto it = index.find(key);
        if (it != index.end()) return &merged[it->second];
        if (key.find('.') == std::string::npos && !schemaHint.empty()) {
            it = index.find(toLower(schemaHint) + "." + key);
            if (it != index.end()) return &merged[it->second];
        }
        if (key.find('.') == std::string::npos) {
            // Unqualified: a single table with this name in any schema.
            Table* found = nullptr;
            for (auto& t : merged) {
                if (toLower(t.name) == key) {
                    if (found) return nullptr;
                    found = &t;
                }
            }
            return found;
        }
        return nullptr;
    };
    for (auto& a : alters) {
        Table* t = findTable(a.key(), {});
        if (!t) {
            warnings.push_back(a.file + ":" + std::to_string(a.line) + ": ALTER / INDEX for unknown table " + a.fullName());
            continue;
        }
        if (!a.primaryKey.empty()) t->primaryKey = a.primaryKey;
        for (auto& u : a.uniqueKeys) t->uniqueKeys.push_back(u);
        for (auto& c : a.checks) t->checks.push_back(c);
        for (auto& n : a.setNotNull) {
            for (auto& c : t->columns) {
                if (iequals(c.name, n)) c.declaredNotNull = true;
            }
        }
        for (auto& k : a.primaryKey) {
            for (auto& c : t->columns) {
                if (iequals(c.name, k)) c.declaredNotNull = true;
            }
        }
    }
    // 2. CREATE TABLE x AS y: take what x does not define itself.
    for (int pass = 0; pass < 3; ++pass) {
        for (auto& t : merged) {
            if (t.asTable.empty() || !t.columns.empty()) continue;
            Table* src = findTable(tableKey(t.asTable), t.schema);
            if (!src || src == &t || src->columns.empty()) continue;
            t.columns = src->columns;
            // ClickHouse: "AS y ENGINE = ..." takes the columns only, the storage comes from its own clause.
            bool ownStorage = !t.engine.empty() && t.engine != "Distributed";
            if (t.engine.empty()) {
                t.engine = src->engine;
                t.engineArgs = src->engineArgs;
            }
            if (!ownStorage) {
                if (t.orderBy.empty()) t.orderBy = src->orderBy;
                if (t.primaryKey.empty()) t.primaryKey = src->primaryKey;
                if (t.partitionBy.empty()) t.partitionBy = src->partitionBy;
            }
            if (t.uniqueKeys.empty()) t.uniqueKeys = src->uniqueKeys;
            if (t.dialect == Dialect::Unknown) t.dialect = src->dialect;
        }
    }
    // 3. Distributed tables read the local ones: keys and engine come from the local table.
    for (auto& t : merged) {
        if (t.distributedOver.empty()) continue;
        Table* local = findTable(tableKey(t.distributedOver), t.schema);
        if (!local || local == &t) continue;
        if (t.columns.empty()) t.columns = local->columns;
        if (t.orderBy.empty()) t.orderBy = local->orderBy;
        if (t.primaryKey.empty()) t.primaryKey = local->primaryKey;
        if (t.partitionBy.empty()) t.partitionBy = local->partitionBy;
        t.localEngine = local->engine;
        local->storedIn = t.fullName();
    }
    for (auto& t : merged) finalizeColumns(t);
    for (auto& t : merged) {
        if (t.columns.empty()) {
            std::string why = t.asTable.empty() ? "no columns" : "columns come from " + t.asTable + ", which was not found";
            warnings.push_back(t.file + ":" + std::to_string(t.line) + ": " + t.fullName() + ": " + why);
        }
    }
    tables = std::move(merged);
}

}  // namespace dq
