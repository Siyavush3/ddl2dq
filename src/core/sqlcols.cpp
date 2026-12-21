// SPDX-License-Identifier: MIT
#include "sqlcols.hpp"

#include <algorithm>
#include <cctype>
#include <memory>
#include <set>

#include "util.hpp"

namespace dq {

namespace {

bool identStart(char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_' || (c & 0x80); }
bool identChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$' || (c & 0x80); }

struct SqlPiece {
    std::string text;   // the statement without comments, spaces collapsed, lower case (strings kept)
    std::string clean;  // the same with the original case
    std::string first;  // first two keywords in upper case: "CREATE TABLE", "INSERT INTO"
    int line = 1;       // line where the statement starts
    size_t offset = 0;  // byte offset in the file
    std::string raw;    // as written (with comments)
};

char lowerChar(char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); }

std::string firstWords(const std::string& norm) {
    std::vector<std::string> words;
    std::string w;
    for (char c : norm) {
        if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
            w += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        } else {
            if (!w.empty()) words.push_back(w);
            w.clear();
            if (words.size() >= 4 || (!words.empty() && c != ' ')) break;
        }
    }
    if (!w.empty() && words.size() < 4) words.push_back(w);
    // CREATE OR REPLACE TABLE / CREATE TEMPORARY TABLE ... -> CREATE TABLE
    std::vector<std::string> keep;
    for (const auto& x : words) {
        if (x == "OR" || x == "REPLACE" || x == "TEMPORARY" || x == "TEMP" || x == "UNLOGGED" || x == "EXTERNAL" ||
            x == "GLOBAL" || x == "LOCAL" || x == "MATERIALIZED" || x == "IF" || x == "NOT" || x == "EXISTS" ||
            x == "UNIQUE" || x == "WRITABLE" || x == "READABLE")
            continue;
        keep.push_back(x);
        if (keep.size() == 2) break;
    }
    return d2d::join(keep, " ");
}

std::vector<SqlPiece> splitSql(const std::string& s) {
    std::vector<SqlPiece> out;
    SqlPiece cur;
    int line = 1;
    bool started = false;
    bool space = false;
    size_t startOffset = 0;
    auto put = [&](char c) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            space = true;
            return;
        }
        if (space && started && !cur.text.empty()) {
            cur.text += ' ';
            cur.clean += ' ';
        }
        space = false;
        if (!started) {
            started = true;
            cur.line = line;
            cur.offset = startOffset;
        }
        cur.text += lowerChar(c);
        cur.clean += c;
    };
    auto raw = [&](char c, bool keepCase) {
        cur.text += keepCase ? c : lowerChar(c);
        cur.clean += c;
    };
    auto finish = [&](size_t end) {
        if (started) {
            cur.first = firstWords(cur.text);
            cur.raw = s.substr(cur.offset, end - cur.offset);
            out.push_back(cur);
        }
        cur = SqlPiece();
        started = false;
        space = false;
    };
    size_t i = 0;
    const size_t n = s.size();
    while (i < n) {
        char c = s[i];
        if (!started && !std::isspace(static_cast<unsigned char>(c))) startOffset = i;
        if (c == '\n') ++line;
        if (c == '-' && i + 1 < n && s[i + 1] == '-') {
            while (i < n && s[i] != '\n') ++i;
            space = true;
            continue;
        }
        if (c == '/' && i + 1 < n && s[i + 1] == '*') {
            i += 2;
            while (i + 1 < n && !(s[i] == '*' && s[i + 1] == '/')) {
                if (s[i] == '\n') ++line;
                ++i;
            }
            i += 2;
            space = true;
            continue;
        }
        if (c == '\'' || c == '"' || c == '`') {
            put(c);
            ++i;
            while (i < n) {
                if (s[i] == '\n') ++line;
                if (s[i] == '\\' && c == '\'' && i + 1 < n) {
                    raw(s[i], true);
                    raw(s[i + 1], true);
                    i += 2;
                    continue;
                }
                raw(s[i], c == '\'');
                if (s[i] == c) {
                    if (i + 1 < n && s[i + 1] == c) {
                        raw(s[i + 1], true);
                        i += 2;
                        continue;
                    }
                    ++i;
                    break;
                }
                ++i;
            }
            continue;
        }
        if (c == '$') {
            size_t j = i + 1;
            while (j < n && (std::isalnum(static_cast<unsigned char>(s[j])) || s[j] == '_')) ++j;
            if (j < n && s[j] == '$') {
                std::string tag = s.substr(i, j - i + 1);
                size_t end = s.find(tag, j + 1);
                if (end != std::string::npos) {
                    for (size_t k = i; k < end + tag.size(); ++k) {
                        if (s[k] == '\n') ++line;
                    }
                    put('$');
                    for (size_t k = i + 1; k < end + tag.size(); ++k) raw(s[k], true);
                    i = end + tag.size();
                    continue;
                }
            }
        }
        if (c == ';') {
            finish(i);
            ++i;
            continue;
        }
        put(c);
        ++i;
    }
    finish(n);
    return out;
}

bool isSchemaStatement(const SqlPiece& p) {
    const std::string& f = p.first;
    if (f == "CREATE TABLE") {
        // CREATE TABLE ... AS SELECT writes data.
        return p.text.find(" as select") == std::string::npos && p.text.find(" as with") == std::string::npos &&
               p.text.find(" as (select") == std::string::npos && p.text.find(") as select") == std::string::npos;
    }
    return f == "ALTER TABLE" || f == "DROP TABLE" || f == "CREATE INDEX" || f == "DROP INDEX" || f == "COMMENT ON" ||
           f == "RENAME TABLE" || f == "CREATE SCHEMA" || f == "CREATE DATABASE" || f == "DROP SCHEMA" ||
           f == "DROP DATABASE" || f == "SET" || f == "USE" || f == "GRANT" || f == "REVOKE";
}


// Index after a quoted token that starts at i ('...', "...", `...`).
size_t skipQuoted(const std::string& s, size_t i) {
    char q = s[i];
    ++i;
    while (i < s.size()) {
        if (s[i] == q) {
            if (q == '\'' && i + 1 < s.size() && s[i + 1] == '\'') {
                i += 2;
                continue;
            }
            return i + 1;
        }
        if (s[i] == '\\' && q == '\'') ++i;
        ++i;
    }
    return s.size();
}

// Lower case outside string literals; quoted identifiers ("x", `x`) are lowered too.
std::string lowerOutsideStrings(const std::string& s) {
    std::string r = s;
    for (size_t i = 0; i < r.size(); ++i) {
        if (r[i] == '\'') {
            i = skipQuoted(r, i) - 1;
            continue;
        }
        r[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(r[i])));
    }
    return r;
}

// Index of the bracket that closes the one at i ( '(' or '{' ), or s.size().
size_t matchBracket(const std::string& s, size_t i) {
    int depth = 0;
    for (size_t k = i; k < s.size(); ++k) {
        char c = s[k];
        if (c == '\'' || c == '"' || c == '`') {
            k = skipQuoted(s, k) - 1;
            continue;
        }
        if (c == '(' || c == '{' || c == '[') ++depth;
        else if (c == ')' || c == '}' || c == ']') {
            if (--depth == 0) return k;
        }
    }
    return s.size();
}

// Calls fn(pos) for every position at bracket depth 0 outside strings in [from, to).
template <typename Fn>
void scanTop(const std::string& s, size_t from, size_t to, Fn fn) {
    int depth = 0;
    for (size_t k = from; k < to && k < s.size(); ++k) {
        char c = s[k];
        if (c == '\'' || c == '"' || c == '`') {
            k = skipQuoted(s, k) - 1;
            continue;
        }
        if (c == '(' || c == '{' || c == '[') {
            ++depth;
            continue;
        }
        if (c == ')' || c == '}' || c == ']') {
            --depth;
            continue;
        }
        if (depth == 0 && !fn(k)) return;
    }
}

// The keyword (may hold single spaces: "group by") at depth 0 in [from, to), as a whole word.
size_t findTop(const std::string& low, const std::string& kw, size_t from, size_t to) {
    size_t found = std::string::npos;
    scanTop(low, from, to, [&](size_t k) {
        if (low.compare(k, kw.size(), kw) != 0) return true;
        if (k > 0 && identChar(low[k - 1])) return true;
        size_t e = k + kw.size();
        if (e < low.size() && identChar(low[e])) return true;
        found = k;
        return false;
    });
    return found;
}

std::vector<std::pair<size_t, size_t>> splitTop(const std::string& low, size_t from, size_t to, char sep = ',') {
    std::vector<std::pair<size_t, size_t>> parts;
    size_t start = from;
    scanTop(low, from, to, [&](size_t k) {
        if (low[k] == sep) {
            parts.emplace_back(start, k);
            start = k + 1;
        }
        return true;
    });
    parts.emplace_back(start, to);
    return parts;
}

void trimRange(const std::string& s, size_t& a, size_t& b) {
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
}

bool startsWord(const std::string& low, size_t pos, const std::string& w) {
    if (low.compare(pos, w.size(), w) != 0) return false;
    size_t e = pos + w.size();
    return e >= low.size() || !identChar(low[e]);
}

void skipSpaces(const std::string& s, size_t& i) {
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
}

// A dotted name (schema.table, "x"."y", `db`.`t`) at i; returns it unquoted, i moves past it.
std::string readName(const std::string& s, size_t& i) {
    std::string r;
    skipSpaces(s, i);
    while (i < s.size()) {
        if (s[i] == '"' || s[i] == '`' || s[i] == '[') {
            char close = s[i] == '[' ? ']' : s[i];
            size_t e = s.find(close, i + 1);
            if (e == std::string::npos) break;
            r += s.substr(i + 1, e - i - 1);
            i = e + 1;
        } else if (identChar(s[i]) || (s[i] == '{' && i + 1 < s.size() && s[i + 1] == '{')) {
            if (s[i] == '{') {
                size_t e = matchBracket(s, i);
                r += s.substr(i, e + 1 - i);
                i = e + 1;
            } else {
                while (i < s.size() && identChar(s[i])) r += s[i++];
            }
        } else {
            break;
        }
        if (i < s.size() && s[i] == '.') {
            r += '.';
            ++i;
        } else {
            break;
        }
    }
    return r;
}

const std::set<std::string>& keywords() {
    static const std::set<std::string> k = {
        "and", "or", "not", "in", "is", "null", "case", "when", "then", "else", "end", "as", "between", "like",
        "ilike", "interval", "distinct", "over", "partition", "by", "order", "asc", "desc", "true", "false", "exists",
        "any", "all", "filter", "within", "group", "cast", "date", "timestamp", "time", "day", "days", "hour", "month",
        "year", "week", "minute", "second", "rows", "range", "unbounded", "preceding", "following", "current", "row",
        "nulls", "first", "last", "from", "select", "where", "on", "using", "join", "left", "right", "inner", "outer",
        "full", "cross", "lateral", "with", "array", "global", "final", "sample", "limit", "offset", "having", "union",
        "except", "intersect", "regexp", "similar", "to", "at", "zone", "escape", "collate", "default", "varchar",
        "integer", "int", "bigint", "numeric", "decimal", "text", "boolean", "double", "precision", "real", "char",
        "character", "varying", "settings", "format", "prewhere", "qualify", "window", "if", "values", "semi", "anti",
        "asof", "paste", "natural", "only", "recursive"};
    return k;
}

// A column reference in an expression: [a, b) in the statement text.
struct Span {
    size_t a = 0, b = 0;
    ColumnRef ref;
    bool direct = false;  // the source column itself (not an expression of a subquery)
};

struct Expr {
    std::string display;   // as written
    std::string resolved;  // with CTE and subquery columns put in
    std::vector<ColumnRef> refs;
    std::vector<std::string> params;
    size_t a = 0, b = 0;  // the trimmed range
    std::vector<Span> spans;
    std::vector<ValueUse> values;
    std::vector<JoinLink> links;
};

struct Sel;
using SelPtr = std::shared_ptr<Sel>;

struct Source {
    std::string table;  // a real table (empty for a CTE or subquery)
    SelPtr sub;
};

struct Sel {
    std::vector<OutputColumn> cols;
    std::vector<std::string> sources;
    std::vector<std::string> star;
    std::map<std::string, std::string> clauses;
    std::string rowKey;
    std::vector<ColumnRef> rowRefs;
    std::vector<std::string> rowParams;
    std::vector<ValueUse> values;
    std::vector<JoinLink> joins;
    bool ok = false;
};

using Scope = std::map<std::string, SelPtr>;

void addUnique(std::vector<std::string>& v, const std::string& x) {
    if (!x.empty() && std::find(v.begin(), v.end(), x) == v.end()) v.push_back(x);
}

std::string shortTable(const std::string& t) {
    size_t d = t.rfind('.');
    return d == std::string::npos ? t : t.substr(d + 1);
}

class Parser {
public:
    Parser(const std::string& clean) : s_(clean), low_(lowerOutsideStrings(clean)) {}

    SelPtr query(size_t a, size_t b, const Scope& outer) {
        trimRange(s_, a, b);
        while (a < b && s_[a] == '(' && matchBracket(low_, a) == b - 1) {
            ++a;
            --b;
            trimRange(s_, a, b);
        }
        Scope scope = outer;
        if (startsWord(low_, a, "with")) {
            size_t i = a + 4;
            skipSpaces(low_, i);
            if (startsWord(low_, i, "recursive")) i += 9;
            while (i < b) {
                std::string name = d2d::toLower(readName(s_, i));
                skipSpaces(low_, i);
                if (name.empty()) break;
                if (i < b && s_[i] == '(') i = matchBracket(low_, i) + 1;  // column list
                skipSpaces(low_, i);
                if (!startsWord(low_, i, "as")) {
                    // ClickHouse: WITH <expr> AS name
                    size_t comma = std::string::npos;
                    scanTop(low_, i, b, [&](size_t k) {
                        if (low_[k] == ',' || startsWord(low_, k, "select")) {
                            comma = k;
                            return false;
                        }
                        return true;
                    });
                    if (comma == std::string::npos) break;
                    i = low_[comma] == ',' ? comma + 1 : comma;
                    skipSpaces(low_, i);
                    if (startsWord(low_, i, "select")) break;
                    continue;
                }
                i += 2;
                skipSpaces(low_, i);
                if (startsWord(low_, i, "not")) i += 3, skipSpaces(low_, i);
                if (startsWord(low_, i, "materialized")) i += 12, skipSpaces(low_, i);
                if (i >= b || s_[i] != '(') break;
                size_t e = matchBracket(low_, i);
                if (e >= b) break;
                scope[name] = query(i + 1, e, scope);
                i = e + 1;
                skipSpaces(low_, i);
                if (i < b && s_[i] == ',') {
                    ++i;
                    skipSpaces(low_, i);
                    continue;
                }
                break;
            }
            a = i;
        }
        // UNION / EXCEPT / INTERSECT branches.
        std::vector<std::pair<size_t, size_t>> branches;
        size_t start = a;
        scanTop(low_, a, b, [&](size_t k) {
            for (const char* w : {"union", "except", "intersect"}) {
                if (startsWord(low_, k, w) && (k == 0 || !identChar(low_[k - 1]))) {
                    branches.emplace_back(start, k);
                    size_t j = k + std::string(w).size();
                    skipSpaces(low_, j);
                    if (startsWord(low_, j, "all")) j += 3;
                    else if (startsWord(low_, j, "distinct")) j += 8;
                    start = j;
                    return true;
                }
            }
            return true;
        });
        branches.emplace_back(start, b);
        if (branches.size() == 1) return select(a, b, scope);
        auto first = query(branches[0].first, branches[0].second, scope);
        for (size_t n = 1; n < branches.size(); ++n) {
            auto other = query(branches[n].first, branches[n].second, scope);
            for (size_t c = 0; c < first->cols.size() && c < other->cols.size(); ++c) {
                auto& x = first->cols[c];
                const auto& y = other->cols[c];
                x.expr += " UNION " + y.expr;
                x.resolved += " UNION " + y.resolved;
                x.key += "|" + y.key;
                x.refs.insert(x.refs.end(), y.refs.begin(), y.refs.end());
                for (const auto& p : y.params) addUnique(x.params, p);
            }
            for (const auto& t : other->sources) addUnique(first->sources, t);
            for (const auto& t : other->star) addUnique(first->star, t);
            for (const auto& kv : other->clauses) {
                std::string& c = first->clauses[kv.first];
                c += (c.empty() ? "" : " UNION ") + kv.second;
            }
            first->values.insert(first->values.end(), other->values.begin(), other->values.end());
            first->joins.insert(first->joins.end(), other->joins.begin(), other->joins.end());
            first->rowKey += "|" + other->rowKey;
            first->rowRefs.insert(first->rowRefs.end(), other->rowRefs.begin(), other->rowRefs.end());
            for (const auto& p : other->rowParams) addUnique(first->rowParams, p);
        }
        return first;
    }

private:
    std::string s_;
    std::string low_;
    // ---------------------------------------------------------------------------------
    // Values: comparisons of single columns with literals, and the constructs around them.
    // ---------------------------------------------------------------------------------
    struct Cmp {
        size_t span;  // index in the spans
        size_t pos;
        std::string op;  // eq, in, neq, notin
        std::vector<std::string> values;
        bool used = false;
    };

    static std::string refKey(const ColumnRef& r) { return d2d::join(r.tables, ",") + "|" + r.column; }

    // A literal at i ('text', 12, -3.5), with PostgreSQL casts (::text) after it. i moves past it.
    bool literalAt(size_t& i, size_t end, std::string& out) const {
        skipSpaces(s_, i);
        if (i >= end) return false;
        if (s_[i] == '\'') {
            size_t e = std::min(skipQuoted(s_, i), end);
            std::string v;
            for (size_t k = i + 1; k + 1 < e; ++k) {
                if (s_[k] == '\'' && k + 1 < e - 1 && s_[k + 1] == '\'') {
                    v += '\'';
                    ++k;
                } else if (s_[k] == '\\' && k + 1 < e - 1) {
                    v += s_[++k];
                } else {
                    v += s_[k];
                }
            }
            out = v;
            i = e;
        } else if (std::isdigit(static_cast<unsigned char>(s_[i])) ||
                   (s_[i] == '-' && i + 1 < end && std::isdigit(static_cast<unsigned char>(s_[i + 1])))) {
            size_t k = i + 1;
            while (k < end && (std::isalnum(static_cast<unsigned char>(s_[k])) || s_[k] == '.')) ++k;
            out = s_.substr(i, k - i);
            i = k;
        } else {
            return false;
        }
        skipCasts(i, end);
        return true;
    }

    void skipCasts(size_t& i, size_t end) const {
        size_t k = i;
        skipSpaces(s_, k);
        while (k + 1 < end && s_[k] == ':' && s_[k + 1] == ':') {
            k += 2;
            readName(s_, k);
            skipSpaces(s_, k);
            if (k < end && s_[k] == '(') k = std::min(matchBracket(low_, k) + 1, end);
            i = k;
            skipSpaces(s_, k);
        }
    }

    // Literals separated by commas in [a, b); false if anything else is there.
    bool literalList(size_t a, size_t b, std::vector<std::string>& out) const {
        for (auto part : splitTop(low_, a, b)) {
            size_t k = part.first;
            std::string v;
            if (!literalAt(k, part.second, v)) return false;
            skipSpaces(s_, k);
            if (k < part.second) return false;
            out.push_back(v);
        }
        return !out.empty();
    }

    // What the construct gives an unknown value: the ELSE / default text.
    std::string fallbackOf(size_t a, size_t b) const {
        trimRange(s_, a, b);
        if (a >= b) return "none";
        std::string t = low_.substr(a, b - a);
        while (t.size() > 2 && t.front() == '(' && matchBracket(t, 0) == t.size() - 1) t = d2d::trim(t.substr(1, t.size() - 2));
        if (t == "null") return "null";
        if (t.find("throwif") != std::string::npos || t.find("throw(") != std::string::npos ||
            t.find("raise") != std::string::npos || t.find("error(") != std::string::npos)
            return "error";
        size_t k = a;
        std::string v;
        if (literalAt(k, b, v)) {
            skipSpaces(s_, k);
            if (k >= b) return "value";
        }
        return "expr";
    }

    std::string shortText(size_t a, size_t b) const {
        std::string t;
        bool space = false;
        for (size_t k = a; k < b && k < s_.size(); ++k) {
            if (std::isspace(static_cast<unsigned char>(s_[k]))) {
                space = !t.empty();
                continue;
            }
            if (space) t += ' ';
            space = false;
            t += s_[k];
        }
        if (t.size() > 160) t = t.substr(0, 157) + "...";
        return t;
    }

    // Index of the span that covers exactly [a, b) (after trimming), or npos.
    size_t spanCovering(const std::vector<Span>& spans, size_t a, size_t b) const {
        trimRange(s_, a, b);
        while (a < b && s_[a] == '(' && matchBracket(low_, a) == b - 1) {
            ++a;
            --b;
            trimRange(s_, a, b);
        }
        for (size_t n = 0; n < spans.size(); ++n) {
            if (spans[n].direct && spans[n].a == a && spans[n].b == b) return n;
        }
        return std::string::npos;
    }

    // Positions of a word at any depth in [a, b), outside strings.
    std::vector<size_t> wordsAt(size_t a, size_t b, const std::string& w) const {
        std::vector<size_t> r;
        for (size_t k = a; k < b; ++k) {
            char c = low_[k];
            if (c == '\'' || c == '"' || c == '`') {
                k = skipQuoted(low_, k) - 1;
                continue;
            }
            if (c == w[0] && startsWord(low_, k, w) && (k == 0 || !identChar(low_[k - 1])) && k + w.size() <= b) r.push_back(k);
        }
        return r;
    }

    // Calls of a function `name(` in [a, b): position of the open bracket.
    std::vector<size_t> callsAt(size_t a, size_t b, const std::string& name) const {
        std::vector<size_t> r;
        for (size_t k : wordsAt(a, b, name)) {
            size_t j = k + name.size();
            skipSpaces(low_, j);
            if (j < b && low_[j] == '(') r.push_back(j);
        }
        return r;
    }

    void analyzeValues(size_t a, size_t b, Expr& r) {
        const auto& spans = r.spans;
        std::vector<Cmp> cmps;
        for (size_t n = 0; n < spans.size(); ++n) {
            if (!spans[n].direct) continue;
            size_t k = spans[n].b;
            skipCasts(k, b);
            skipSpaces(low_, k);
            Cmp c;
            c.span = n;
            c.pos = spans[n].a;
            bool neg = false;
            if (startsWord(low_, k, "not")) {
                size_t k2 = k + 3;
                skipSpaces(low_, k2);
                if (startsWord(low_, k2, "in")) {
                    neg = true;
                    k = k2;
                }
            }
            if (startsWord(low_, k, "in")) {
                k += 2;
                skipSpaces(low_, k);
                if (k < b && low_[k] == '(') {
                    size_t e = matchBracket(low_, k);
                    if (e < b && literalList(k + 1, e, c.values)) {
                        c.op = neg ? "notin" : "in";
                        cmps.push_back(c);
                    }
                }
                continue;
            }
            std::string op;
            if (low_.compare(k, 2, "!=") == 0 || low_.compare(k, 2, "<>") == 0) op = "neq", k += 2;
            else if (low_.compare(k, 2, "==") == 0) op = "eq", k += 2;
            else if (k < b && low_[k] == '=') op = "eq", k += 1;
            if (op.empty()) continue;
            std::string v;
            size_t k2 = k;
            if (literalAt(k2, b, v)) {
                c.op = op;
                c.values = {v};
                cmps.push_back(c);
            }
        }
        // Groups of comparisons: column -> values and branches.
        struct Group {
            ColumnRef ref;
            std::vector<std::string> values;
            int branches = 0;
            bool negative = false;
        };
        auto collect = [&](const std::vector<std::pair<size_t, size_t>>& conds, std::map<std::string, Group>& groups) {
            for (const auto& cr : conds) {
                std::set<std::string> seen;
                for (auto& c : cmps) {
                    if (c.pos < cr.first || c.pos >= cr.second) continue;
                    c.used = true;
                    Group& g = groups[refKey(spans[c.span].ref)];
                    g.ref = spans[c.span].ref;
                    if (c.op == "neq" || c.op == "notin") g.negative = true;
                    for (const auto& v : c.values) addUnique(g.values, v);
                    if (seen.insert(refKey(g.ref)).second) ++g.branches;
                }
            }
        };
        auto emit = [&](std::map<std::string, Group>& groups, const char* ctx, const std::string& fb, size_t t0, size_t t1) {
            for (auto& kv : groups) {
                Group& g = kv.second;
                if (g.negative || g.branches < 2 || g.values.size() < 2) continue;
                ValueUse u;
                u.ref = g.ref;
                u.values = g.values;
                u.context = ctx;
                u.fallback = fb;
                u.text = shortText(t0, t1);
                r.values.push_back(std::move(u));
            }
        };

        // CASE ... END blocks (nested blocks are separate).
        struct Block {
            size_t at = 0, end = 0, elseAt = std::string::npos;
            std::vector<size_t> whens, thens;
        };
        std::vector<Block> blocks, stack;
        for (size_t k = a; k < b; ++k) {
            char c = low_[k];
            if (c == '\'' || c == '"' || c == '`') {
                k = skipQuoted(low_, k) - 1;
                continue;
            }
            if (!identStart(c) || (k > 0 && identChar(low_[k - 1]))) continue;
            if (startsWord(low_, k, "case")) {
                Block bl;
                bl.at = k;
                stack.push_back(bl);
            } else if (!stack.empty() && startsWord(low_, k, "when")) {
                stack.back().whens.push_back(k);
            } else if (!stack.empty() && startsWord(low_, k, "then")) {
                stack.back().thens.push_back(k);
            } else if (!stack.empty() && startsWord(low_, k, "else")) {
                stack.back().elseAt = k;
            } else if (!stack.empty() && startsWord(low_, k, "end")) {
                stack.back().end = k;
                blocks.push_back(stack.back());
                stack.pop_back();
            }
        }
        for (const auto& bl : blocks) {
            if (bl.whens.empty() || bl.whens.size() != bl.thens.size()) continue;
            std::string fb = bl.elseAt == std::string::npos ? "none" : fallbackOf(bl.elseAt + 4, bl.end);
            // Simple CASE: CASE col WHEN 'a' THEN ... WHEN 'b' THEN ...
            size_t sc = spanCovering(spans, bl.at + 4, bl.whens[0]);
            if (sc != std::string::npos) {
                ValueUse u;
                u.ref = spans[sc].ref;
                bool ok = true;
                for (size_t w = 0; w < bl.whens.size() && ok; ++w) ok = literalList(bl.whens[w] + 4, bl.thens[w], u.values);
                if (ok && u.values.size() >= 2) {
                    u.context = "case";
                    u.fallback = fb;
                    u.text = shortText(bl.at, bl.end + 3);
                    r.values.push_back(std::move(u));
                }
                continue;
            }
            std::vector<std::pair<size_t, size_t>> conds;
            for (size_t w = 0; w < bl.whens.size(); ++w) conds.emplace_back(bl.whens[w] + 4, bl.thens[w]);
            std::map<std::string, Group> groups;
            collect(conds, groups);
            emit(groups, "case", fb, bl.at, bl.end + 3);
        }
        // multiIf(cond, x, cond, y, ..., else)
        for (size_t open : callsAt(a, b, "multiif")) {
            size_t close = matchBracket(low_, open);
            if (close >= b) continue;
            auto args = splitTop(low_, open + 1, close);
            if (args.size() < 3) continue;
            std::vector<std::pair<size_t, size_t>> conds;
            for (size_t n = 0; n + 1 < args.size(); n += 2) conds.push_back(args[n]);
            std::string fb = args.size() % 2 == 1 ? fallbackOf(args.back().first, args.back().second) : "none";
            std::map<std::string, Group> groups;
            collect(conds, groups);
            emit(groups, "multiIf", fb, open - 7, close + 1);
        }
        // if(cond, x, if(cond, y, z)) chains.
        std::set<size_t> inChain;
        for (size_t open : callsAt(a, b, "if")) {
            if (inChain.count(open)) continue;
            std::vector<std::pair<size_t, size_t>> conds;
            std::string fb = "none";
            size_t cur = open, last = open;
            while (true) {
                size_t close = matchBracket(low_, cur);
                if (close >= b) break;
                auto args = splitTop(low_, cur + 1, close);
                if (args.size() != 3) break;
                conds.push_back(args[0]);
                last = close;
                size_t e0 = args[2].first, e1 = args[2].second;
                trimRange(s_, e0, e1);
                size_t j = e0;
                if (startsWord(low_, j, "if")) {
                    j += 2;
                    skipSpaces(low_, j);
                    if (j < e1 && low_[j] == '(') {
                        inChain.insert(j);
                        cur = j;
                        continue;
                    }
                }
                fb = fallbackOf(e0, e1);
                break;
            }
            if (conds.size() < 2) continue;
            std::map<std::string, Group> groups;
            collect(conds, groups);
            emit(groups, "multiIf", fb, open - 2, last + 1);
        }
        // transform(col, ['a', 'b'], [...][, default])
        for (size_t open : callsAt(a, b, "transform")) {
            size_t close = matchBracket(low_, open);
            if (close >= b) continue;
            auto args = splitTop(low_, open + 1, close);
            if (args.size() < 3 || args.size() > 4) continue;
            size_t sc = spanCovering(spans, args[0].first, args[0].second);
            if (sc == std::string::npos) continue;
            size_t x0 = args[1].first, x1 = args[1].second;
            trimRange(s_, x0, x1);
            if (startsWord(low_, x0, "array")) {
                x0 += 5;
                skipSpaces(low_, x0);
            }
            if (x0 >= x1 || (low_[x0] != '[' && low_[x0] != '(')) continue;
            size_t e = matchBracket(low_, x0);
            ValueUse u;
            u.ref = spans[sc].ref;
            if (e >= x1 || !literalList(x0 + 1, e, u.values) || u.values.size() < 2) continue;
            u.context = "transform";
            u.fallback = args.size() == 4 ? fallbackOf(args[3].first, args[3].second) : "passthrough";
            u.text = shortText(open - 9, close + 1);
            r.values.push_back(std::move(u));
        }
        // CAST(col AS Enum8(...)), CAST(col, 'Enum8(...)'), col::Enum8(...)
        auto enumValues = [&](size_t t0, size_t t1, std::vector<std::string>& out) {
            std::string t = low_.substr(t0, t1 - t0);
            if (t.find("enum8(") == std::string::npos && t.find("enum16(") == std::string::npos &&
                t.find("enum(") == std::string::npos)
                return false;
            for (size_t k = t0; k < t1; ++k) {
                if (s_[k] != '\'') continue;
                size_t k2 = k;
                std::string v;
                if (literalAt(k2, t1, v)) addUnique(out, v);
                k = k2 - 1;
            }
            return !out.empty();
        };
        for (size_t open : callsAt(a, b, "cast")) {
            size_t close = matchBracket(low_, open);
            if (close >= b) continue;
            size_t asAt = findTop(low_, "as", open + 1, close);
            auto args = splitTop(low_, open + 1, close);
            size_t e0, e1, t0, t1;
            if (asAt != std::string::npos) {
                e0 = open + 1, e1 = asAt, t0 = asAt + 2, t1 = close;
            } else if (args.size() == 2) {
                e0 = args[0].first, e1 = args[0].second, t0 = args[1].first, t1 = args[1].second;
            } else {
                continue;
            }
            size_t sc = spanCovering(spans, e0, e1);
            ValueUse u;
            if (sc == std::string::npos || !enumValues(t0, t1, u.values)) continue;
            // CAST(x, 'Enum8(''a'' = 1)'): the names are inside one string literal.
            if (asAt == std::string::npos) {
                std::string inner;
                size_t k = t0;
                if (literalAt(k, t1, inner)) {
                    u.values.clear();
                    Parser sub(inner);
                    std::vector<std::string> vals;
                    for (size_t q = 0; q < inner.size(); ++q) {
                        if (inner[q] != '\'') continue;
                        size_t q2 = q;
                        std::string v;
                        if (sub.literalAt(q2, inner.size(), v)) addUnique(u.values, v);
                        q = q2 - 1;
                    }
                }
            }
            u.ref = spans[sc].ref;
            u.context = "enum_cast";
            u.fallback = "error";
            u.text = shortText(open - 4, close + 1);
            r.values.push_back(std::move(u));
        }
        for (size_t n = 0; n < spans.size(); ++n) {
            if (!spans[n].direct) continue;
            size_t k = spans[n].b;
            skipSpaces(low_, k);
            if (low_.compare(k, 2, "::") != 0) continue;
            size_t t0 = k + 2, t1 = t0;
            readName(s_, t1);
            skipSpaces(s_, t1);
            if (t1 < b && s_[t1] == '(') t1 = matchBracket(low_, t1) + 1;
            ValueUse u;
            if (t1 > b || !enumValues(t0, t1, u.values)) continue;
            u.ref = spans[n].ref;
            u.context = "enum_cast";
            u.fallback = "error";
            u.text = shortText(spans[n].a, t1);
            r.values.push_back(std::move(u));
        }
        // The rest: filters.
        std::map<std::string, ValueUse> filters;
        for (const auto& c : cmps) {
            if (c.used) continue;
            ValueUse& u = filters[refKey(spans[c.span].ref)];
            u.ref = spans[c.span].ref;
            u.context = "filter";
            for (const auto& v : c.values) addUnique(u.values, v);
            if (u.text.empty()) u.text = shortText(c.pos, std::min(b, c.pos + 80));
        }
        for (auto& kv : filters) r.values.push_back(std::move(kv.second));
        // dictGet*('dict', 'attr', key): the key must exist in the dictionary.
        for (size_t k : wordsAt(a, b, "dictget")) {
            size_t j = k;
            while (j < b && identChar(low_[j])) ++j;
            std::string fn = low_.substr(k, j - k);
            skipSpaces(low_, j);
            if (j >= b || low_[j] != '(') continue;
            size_t close = matchBracket(low_, j);
            if (close >= b) continue;
            auto args = splitTop(low_, j + 1, close);
            if (args.size() < 3) continue;
            size_t q = args[0].first;
            std::string dict;
            if (!literalAt(q, args[0].second, dict) || dict.empty()) continue;
            size_t sc = spanCovering(spans, args[2].first, args[2].second);
            if (sc == std::string::npos) continue;
            JoinLink l;
            l.kind = "dict";
            l.pairs.push_back({spans[sc].ref, ColumnRef{{dict}, ""}});
            l.joined = {dict};
            l.text = shortText(k, close + 1);
            r.links.push_back(std::move(l));
            (void)fn;
        }
    }


    std::string text(size_t a, size_t b) const {
        trimRange(s_, a, b);
        return s_.substr(a, b - a);
    }

    // Resolves the identifiers of an expression against the sources of a SELECT.
    Expr expr(size_t a, size_t b, const std::map<std::string, Source>& aliases, const std::vector<std::string>& tables,
              const std::vector<SelPtr>& subs) {
        Expr r;
        trimRange(s_, a, b);
        r.display = s_.substr(a, b - a);
        r.a = a;
        r.b = b;
        size_t i = a;
        while (i < b) {
            char c = s_[i];
            if (c == '\'') {
                size_t e = std::min(skipQuoted(s_, i), b);
                r.resolved += s_.substr(i, e - i);
                i = e;
                continue;
            }
            if (c == '{' && i + 1 < b && (s_[i + 1] == '{' || s_[i + 1] == '%')) {
                size_t e = std::min(matchBracket(low_, i) + 1, b);
                std::string t = s_.substr(i, e - i);
                for (const auto& p : templateParams(t)) addUnique(r.params, p);
                r.resolved += t;
                i = e;
                continue;
            }
            if (c == '{') {  // f-string placeholder {NAME}
                size_t e = std::min(matchBracket(low_, i) + 1, b);
                std::string t = s_.substr(i, e - i);
                for (const auto& p : templateParams(t)) addUnique(r.params, p);
                r.resolved += t;
                i = e;
                continue;
            }
            if (std::isdigit(static_cast<unsigned char>(c))) {
                while (i < b && (identChar(s_[i]) || s_[i] == '.')) r.resolved += s_[i++];
                continue;
            }
            if (identStart(c) || c == '"' || c == '`') {
                size_t j = i;
                std::string name = readName(s_, j);
                if (j > b) j = b;
                size_t k = j;
                skipSpaces(s_, k);
                bool call = k < b && s_[k] == '(';
                std::string lname = d2d::toLower(name);
                bool dotted = lname.find('.') != std::string::npos;
                if (name.empty()) {
                    r.resolved += c;
                    ++i;
                    continue;
                }
                if (call || (!dotted && keywords().count(lname)) || lname.find("{{") != std::string::npos) {
                    r.resolved += s_.substr(i, j - i);
                    i = j;
                    continue;
                }
                // A column reference: [qualifier.]column
                size_t dot = lname.rfind('.');
                std::string col = dot == std::string::npos ? lname : lname.substr(dot + 1);
                std::string qual = dot == std::string::npos ? std::string() : lname.substr(0, dot);
                bool done = false;
                auto span = [&](const ColumnRef& ref, bool direct) { r.spans.push_back({i, j, ref, direct}); };
                auto fromSub = [&](const SelPtr& sub) {
                    for (const auto& oc : sub->cols) {
                        if (oc.name != col) continue;
                        r.resolved += "(" + oc.resolved + ")";
                        r.refs.insert(r.refs.end(), oc.refs.begin(), oc.refs.end());
                        for (const auto& p : oc.params) addUnique(r.params, p);
                        span(oc.refs.empty() ? ColumnRef() : oc.refs[0], oc.direct && oc.refs.size() == 1);
                        return true;
                    }
                    if (!sub->star.empty()) {
                        r.resolved += s_.substr(i, j - i);
                        r.refs.push_back({sub->star, col});
                        span(r.refs.back(), true);
                        return true;
                    }
                    return false;
                };
                if (!qual.empty()) {
                    auto it = aliases.find(qual);
                    if (it != aliases.end()) {
                        if (it->second.sub) done = fromSub(it->second.sub);
                        else {
                            r.resolved += s_.substr(i, j - i);
                            r.refs.push_back({{it->second.table}, col});
                            span(r.refs.back(), true);
                            done = true;
                        }
                    }
                    if (!done) {
                        r.resolved += s_.substr(i, j - i);
                        r.refs.push_back({{qual}, col});
                        span(r.refs.back(), true);
                        done = true;
                    }
                } else {
                    for (const auto& sub : subs) {
                        if (fromSub(sub)) {
                            done = true;
                            break;
                        }
                    }
                    if (!done) {
                        r.resolved += s_.substr(i, j - i);
                        if (!tables.empty()) {
                            r.refs.push_back({tables, col});
                            span(r.refs.back(), true);
                        }
                    }
                }
                i = j;
                continue;
            }
            r.resolved += c;
            ++i;
        }
        analyzeValues(a, b, r);
        return r;
    }

    // Column pairs of a JOIN condition: ON a.x = b.y [AND ...] or USING (x, ...).
    void joinLink(size_t c0, size_t c1, size_t piece, const std::vector<std::string>& words,
                  const std::vector<std::vector<std::string>>& pieceTables,
                  const std::vector<std::vector<std::string>>& before, const std::map<std::string, Source>& aliases,
                  const std::vector<std::string>& tables, const std::vector<SelPtr>& subs, Sel& sel) {
        if (piece == 0 || piece >= words.size()) return;
        const std::string& w = words[piece];
        for (const char* bad : {"right", "full", "cross", "anti", "asof", "array", "paste"}) {
            if (w.find(bad) != std::string::npos) return;
        }
        JoinLink l;
        l.kind = w.find("left") != std::string::npos ? "left" : "inner";
        l.joined = pieceTables[piece];
        l.text = text(c0, c1);
        if (l.text.size() > 160) l.text = l.text.substr(0, 157) + "...";
        if (startsWord(low_, c0, "using")) {
            size_t k = c0 + 5;
            skipSpaces(low_, k);
            if (k >= c1 || low_[k] != '(' || l.joined.size() != 1) return;
            size_t e = std::min(matchBracket(low_, k), c1);
            for (auto part : splitTop(low_, k + 1, e)) {
                size_t q = part.first;
                std::string n = d2d::toLower(readName(s_, q));
                if (n.empty()) continue;
                l.pairs.push_back({ColumnRef{before[piece], n}, ColumnRef{l.joined, n}});
            }
        } else {
            size_t from = c0 + 2;
            while (from < c1) {
                size_t andAt = findTop(low_, "and", from, c1);
                size_t to = andAt == std::string::npos ? c1 : andAt;
                size_t x0 = from, x1 = to;
                trimRange(s_, x0, x1);
                while (x0 < x1 && s_[x0] == '(' && matchBracket(low_, x0) == x1 - 1) {
                    ++x0;
                    --x1;
                    trimRange(s_, x0, x1);
                }
                size_t eq = std::string::npos;
                scanTop(low_, x0, x1, [&](size_t k) {
                    if (low_[k] != '=') return true;
                    char prev = k > x0 ? low_[k - 1] : 0;
                    if (prev == '!' || prev == '<' || prev == '>' || prev == '=') return true;
                    eq = k;
                    return false;
                });
                if (eq != std::string::npos) {
                    size_t r0 = eq + 1 + (eq + 1 < x1 && low_[eq + 1] == '=' ? 1 : 0);
                    Expr le = expr(x0, eq, aliases, tables, subs), re = expr(r0, x1, aliases, tables, subs);
                    bool ld = le.spans.size() == 1 && le.spans[0].direct && le.spans[0].a == le.a && le.spans[0].b == le.b;
                    bool rd = re.spans.size() == 1 && re.spans[0].direct && re.spans[0].a == re.a && re.spans[0].b == re.b;
                    if (ld && rd) l.pairs.push_back({le.spans[0].ref, re.spans[0].ref});
                }
                if (andAt == std::string::npos) break;
                from = andAt + 3;
            }
        }
        if (!l.pairs.empty()) sel.joins.push_back(std::move(l));
    }

    SelPtr select(size_t a, size_t b, const Scope& scope) {
        auto sel = std::make_shared<Sel>();
        trimRange(s_, a, b);
        while (a < b && s_[a] == '(' && matchBracket(low_, a) == b - 1) {
            ++a;
            --b;
            trimRange(s_, a, b);
        }
        if (!startsWord(low_, a, "select")) {
            // A bare table: (TABLE t) or a VALUES list: nothing to resolve.
            return sel;
        }
        size_t i = a + 6;
        skipSpaces(low_, i);
        bool distinct = false;
        std::string distinctText;
        if (startsWord(low_, i, "distinct")) {
            distinct = true;
            size_t d0 = i;
            i += 8;
            skipSpaces(low_, i);
            if (startsWord(low_, i, "on")) {
                i += 2;
                skipSpaces(low_, i);
                if (i < b && s_[i] == '(') i = matchBracket(low_, i) + 1;
            }
            distinctText = text(d0, i);
        } else if (startsWord(low_, i, "all")) {
            i += 3;
        }
        if (startsWord(low_, i, "top")) {
            i += 3;
            skipSpaces(low_, i);
            while (i < b && !std::isspace(static_cast<unsigned char>(s_[i]))) ++i;
        }
        size_t listStart = i;
        static const std::vector<std::string> kClauses = {"from",      "where",    "group by", "having", "qualify",
                                                          "window",    "order by", "limit",    "offset", "settings",
                                                          "format",    "prewhere", "into",     "fetch",  "array join",
                                                          "left array join"};
        std::map<std::string, size_t> at;
        for (const auto& kw : kClauses) {
            size_t p = findTop(low_, kw, listStart, b);
            if (p != std::string::npos) at[kw] = p;
        }
        auto clauseEnd = [&](size_t from) {
            size_t e = b;
            for (const auto& kv : at) {
                if (kv.second > from && kv.second < e) e = kv.second;
            }
            return e;
        };
        size_t listEnd = clauseEnd(listStart - 1);
        if (at.count("from") && at["from"] < listEnd) listEnd = at["from"];

        // FROM and JOIN.
        std::map<std::string, Source> aliases;
        std::vector<std::string> tables;
        std::vector<SelPtr> subs;
        std::vector<std::pair<size_t, size_t>> conditions;
        std::vector<size_t> condPiece;                     // piece of each condition
        std::vector<std::vector<std::string>> pieceTables;  // real tables of each piece
        std::vector<std::vector<std::string>> before;       // real tables before each piece
        std::vector<std::string> pieceWords;
        std::string fromKey;
        if (at.count("from")) {
            size_t f0 = at["from"] + 4;
            size_t f1 = clauseEnd(at["from"]);
            // ClickHouse ARRAY JOIN belongs to FROM.
            for (const char* kw : {"array join", "left array join"}) {
                if (at.count(kw) && at[kw] > f0) {
                    size_t e2 = b;
                    for (const auto& kv : at) {
                        if (kv.second > at[kw] && kv.second < e2 && kv.first.find("array join") == std::string::npos)
                            e2 = kv.second;
                    }
                    f1 = std::max(f1, e2);
                }
            }
            // Split at JOIN (and the words before it).
            std::vector<std::pair<size_t, size_t>> pieces;
            std::vector<std::string> joinWords;
            size_t start = f0;
            std::string pendingWords;
            scanTop(low_, f0, f1, [&](size_t k) {
                if (!startsWord(low_, k, "join") || (k > 0 && identChar(low_[k - 1]))) return true;
                // Walk back over join modifiers.
                size_t w = k;
                std::string words;
                while (true) {
                    size_t e = w;
                    while (e > start && std::isspace(static_cast<unsigned char>(low_[e - 1]))) --e;
                    size_t s0 = e;
                    while (s0 > start && identChar(low_[s0 - 1])) --s0;
                    std::string word = low_.substr(s0, e - s0);
                    static const std::set<std::string> mods = {"left", "right", "full", "inner", "outer", "cross",
                                                               "any", "all", "semi", "anti", "asof", "global",
                                                               "natural", "lateral", "array", "paste"};
                    if (word.empty() || !mods.count(word)) break;
                    words = word + (words.empty() ? "" : " ") + words;
                    w = s0;
                }
                pieces.emplace_back(start, w);
                joinWords.push_back(pendingWords);
                pendingWords = words.empty() ? "join" : words + " join";
                start = k + 4;
                return true;
            });
            pieces.emplace_back(start, f1);
            joinWords.push_back(pendingWords);
            pieceWords = joinWords;
            pieceTables.resize(pieces.size());
            before.resize(pieces.size());
            for (size_t n = 0; n < pieces.size(); ++n) {
                before[n] = tables;
                size_t p0 = pieces[n].first, p1 = pieces[n].second;
                // Condition: ON ... / USING (...)
                size_t on = findTop(low_, "on", p0, p1);
                size_t using_ = findTop(low_, "using", p0, p1);
                size_t condAt = std::min(on, using_);
                size_t itemEnd = condAt == std::string::npos ? p1 : condAt;
                if (condAt != std::string::npos) {
                    conditions.emplace_back(condAt, p1);
                    condPiece.push_back(n);
                }
                // Several comma separated items (old style joins) in the first piece.
                for (auto item : splitTop(low_, p0, itemEnd)) {
                    size_t x0 = item.first, x1 = item.second;
                    trimRange(s_, x0, x1);
                    if (x0 >= x1) continue;
                    Source src;
                    size_t j = x0;
                    std::string key;
                    if (s_[j] == '(') {
                        size_t e = matchBracket(low_, j);
                        src.sub = query(j + 1, std::min(e, x1), scope);
                        j = e + 1;
                    } else {
                        std::string name = readName(s_, j);
                        skipSpaces(s_, j);
                        if (j < x1 && s_[j] == '(') {  // table function
                            j = matchBracket(low_, j) + 1;
                            key = d2d::toLower(text(x0, j));
                        } else {
                            std::string lname = d2d::toLower(name);
                            auto sc = scope.find(lname);
                            if (sc != scope.end()) src.sub = sc->second;
                            else src.table = name;
                            if (!lname.empty()) {
                                aliases[lname] = src;
                                aliases[shortTable(lname)] = src;
                            }
                        }
                    }
                    // Alias.
                    skipSpaces(s_, j);
                    if (startsWord(low_, j, "as")) j += 2;
                    size_t j2 = j;
                    std::string alias = d2d::toLower(readName(s_, j2));
                    static const std::set<std::string> notAlias = {"final", "sample", "on", "using", "where", "with",
                                                                   "prewhere", "tablesample", "for", "limit"};
                    if (!alias.empty() && !notAlias.count(alias) && alias.find('.') == std::string::npos) {
                        aliases[alias] = src;
                    }
                    if (src.sub) {
                        for (const auto& t : src.sub->sources) addUnique(pieceTables[n], t);
                        for (auto u : src.sub->values) {
                            u.position = -1;  // a column of the subquery, not of this SELECT list
                            sel->values.push_back(std::move(u));
                        }
                        sel->joins.insert(sel->joins.end(), src.sub->joins.begin(), src.sub->joins.end());
                        subs.push_back(src.sub);
                        for (const auto& t : src.sub->sources) addUnique(sel->sources, t);
                        sel->rowRefs.insert(sel->rowRefs.end(), src.sub->rowRefs.begin(), src.sub->rowRefs.end());
                        for (const auto& p : src.sub->rowParams) addUnique(sel->rowParams, p);
                        key = "(" + src.sub->rowKey + ")";
                    } else if (!src.table.empty()) {
                        addUnique(pieceTables[n], src.table);
                        tables.push_back(src.table);
                        addUnique(sel->sources, src.table);
                        key = d2d::toLower(src.table);
                    }
                    // FINAL, SAMPLE ... change the rows too.
                    std::string rest = d2d::toLower(text(j2 > x1 ? x1 : j, x1));
                    if (!alias.empty() && rest.compare(0, alias.size(), alias) == 0 && !notAlias.count(alias))
                        rest = d2d::trim(rest.substr(alias.size()));
                    fromKey += (fromKey.empty() ? "" : " ") + joinWords[n] + (joinWords[n].empty() ? "" : " ") + key +
                               (rest.empty() ? "" : " " + rest);
                }
            }
            sel->clauses["from"] = text(f0, f1);
        }

        // Output columns.
        for (auto item : splitTop(low_, listStart, listEnd)) {
            size_t x0 = item.first, x1 = item.second;
            trimRange(s_, x0, x1);
            if (x0 >= x1) continue;
            std::string itemLow = low_.substr(x0, x1 - x0);
            if (itemLow == "*" || (itemLow.size() > 2 && itemLow.compare(itemLow.size() - 2, 2, ".*") == 0)) {
                std::string qual = itemLow == "*" ? std::string() : itemLow.substr(0, itemLow.size() - 2);
                std::vector<Source> from;
                if (qual.empty()) {
                    for (const auto& t : tables) from.push_back({t, nullptr});
                    for (const auto& s2 : subs) from.push_back({std::string(), s2});
                } else {
                    auto it = aliases.find(qual);
                    if (it != aliases.end()) from.push_back(it->second);
                }
                for (const auto& src : from) {
                    if (src.sub) {
                        for (const auto& oc : src.sub->cols) sel->cols.push_back(oc);
                        for (const auto& t : src.sub->star) addUnique(sel->star, t);
                    } else {
                        addUnique(sel->star, src.table);
                    }
                }
                continue;
            }
            // Alias: "expr AS name" or "expr name".
            size_t exprEnd = x1;
            std::string name;
            size_t asAt = std::string::npos;
            scanTop(low_, x0, x1, [&](size_t k) {
                if (startsWord(low_, k, "as") && k > x0 && !identChar(low_[k - 1])) asAt = k;
                return true;
            });
            if (asAt != std::string::npos) {
                size_t j = asAt + 2;
                std::string n2 = readName(s_, j);
                skipSpaces(s_, j);
                if (!n2.empty() && j >= x1) {
                    name = d2d::toLower(n2);
                    exprEnd = asAt;
                }
            }
            if (name.empty()) {
                size_t e = x1;
                size_t s0 = e;
                while (s0 > x0 && (identChar(s_[s0 - 1]) || s_[s0 - 1] == '"' || s_[s0 - 1] == '`')) --s0;
                std::string last = d2d::toLower(s_.substr(s0, e - s0));
                last.erase(std::remove(last.begin(), last.end(), '"'), last.end());
                last.erase(std::remove(last.begin(), last.end(), '`'), last.end());
                size_t before = s0;
                while (before > x0 && std::isspace(static_cast<unsigned char>(s_[before - 1]))) --before;
                bool spaced = before < s0 && before > x0;
                char prev = before > x0 ? s_[before - 1] : 0;
                bool afterOperand = prev && (identChar(prev) || prev == ')' || prev == '\'' || prev == '"' || prev == '`');
                if (spaced && afterOperand && !last.empty() && identStart(last[0]) && !keywords().count(last)) {
                    // "sum(x) total": the last word is an alias, unless the part before ends with a keyword.
                    size_t w1 = before, w0 = w1;
                    while (w0 > x0 && identChar(low_[w0 - 1])) --w0;
                    std::string prevWord = low_.substr(w0, w1 - w0);
                    if (!keywords().count(prevWord) || prevWord == "end" || prevWord == "null") {
                        name = last;
                        exprEnd = before;
                    }
                }
            }
            Expr e = expr(x0, exprEnd, aliases, tables, subs);
            if (name.empty()) {
                // The column name of a plain reference: o.amount -> amount.
                std::string d = d2d::toLower(d2d::trim(e.display));
                bool plain = !d.empty();
                for (char ch : d) plain &= identChar(ch) || ch == '.' || ch == '"' || ch == '`';
                if (plain) {
                    size_t dot = d.rfind('.');
                    name = dot == std::string::npos ? d : d.substr(dot + 1);
                    name.erase(std::remove(name.begin(), name.end(), '"'), name.end());
                    name.erase(std::remove(name.begin(), name.end(), '`'), name.end());
                }
            }
            OutputColumn oc;
            oc.name = name;
            oc.expr = e.display;
            oc.resolved = e.resolved;
            oc.key = normalizeExpr(e.resolved);
            oc.refs = e.refs;
            oc.params = e.params;
            oc.direct = e.spans.size() == 1 && e.spans[0].direct && e.spans[0].a == e.a && e.spans[0].b == e.b &&
                        e.refs.size() == 1;
            for (auto& u : e.values) {
                u.column = name;
                u.position = static_cast<int>(sel->cols.size());
                sel->values.push_back(std::move(u));
            }
            sel->joins.insert(sel->joins.end(), e.links.begin(), e.links.end());
            sel->cols.push_back(std::move(oc));
        }

        // Row clauses.
        std::string rowKey = (distinct ? "distinct " + normalizeExpr(distinctText) + " " : std::string()) + "from " + fromKey;
        if (distinct) sel->clauses["distinct"] = distinctText;
        auto rowClause = [&](const std::string& kw) {
            if (!at.count(kw)) return;
            size_t c0 = at[kw] + kw.size(), c1 = clauseEnd(at[kw]);
            Expr e = expr(c0, c1, aliases, tables, subs);
            sel->clauses[kw] = e.display;
            rowKey += " " + kw + " " + normalizeExpr(e.resolved);
            sel->rowRefs.insert(sel->rowRefs.end(), e.refs.begin(), e.refs.end());
            for (const auto& p : e.params) addUnique(sel->rowParams, p);
            sel->values.insert(sel->values.end(), e.values.begin(), e.values.end());
            sel->joins.insert(sel->joins.end(), e.links.begin(), e.links.end());
        };
        for (const char* kw : {"prewhere", "where", "group by", "having", "qualify", "limit", "offset"}) rowClause(kw);
        for (size_t ci = 0; ci < conditions.size(); ++ci) {
            const auto& c = conditions[ci];
            Expr e = expr(c.first, c.second, aliases, tables, subs);
            rowKey += " [" + normalizeExpr(e.resolved) + "]";
            sel->rowRefs.insert(sel->rowRefs.end(), e.refs.begin(), e.refs.end());
            for (const auto& p : e.params) addUnique(sel->rowParams, p);
            sel->values.insert(sel->values.end(), e.values.begin(), e.values.end());
            sel->joins.insert(sel->joins.end(), e.links.begin(), e.links.end());
            joinLink(c.first, c.second, condPiece[ci], pieceWords, pieceTables, before, aliases, tables, subs, *sel);
        }
        sel->rowKey = rowKey;
        sel->ok = true;
        return sel;
    }
};

}  // namespace

std::string normalizeExpr(const std::string& expr0) {
    std::string expr = lowerOutsideStrings(expr0);
    std::string r;
    size_t i = 0;
    auto punct = [](char c) { return c && !identChar(c) && c != ' ' && c != '\'' && c != '"' && c != '`'; };
    while (i < expr.size()) {
        char c = expr[i];
        if (c == '\'') {
            size_t e = skipQuoted(expr, i);
            r += expr.substr(i, e - i);
            i = e;
            continue;
        }
        if (c == '"' || c == '`') {  // quoted identifier: drop the quotes
            size_t e = skipQuoted(expr, i);
            r += expr.substr(i + 1, e > i + 1 ? e - i - 2 : 0);
            i = e;
            continue;
        }
        if (std::isspace(static_cast<unsigned char>(c))) {
            while (i < expr.size() && std::isspace(static_cast<unsigned char>(expr[i]))) ++i;
            char next = i < expr.size() ? expr[i] : 0;
            char prev = r.empty() ? 0 : r.back();
            if (prev && next && !punct(prev) && !punct(next)) r += ' ';
            continue;
        }
        if (identStart(c)) {
            // Drop qualifiers: a.b.c -> c (not inside numbers).
            size_t j = i;
            std::string part;
            while (true) {
                part.clear();
                while (j < expr.size() && identChar(expr[j])) part += expr[j++];
                if (j < expr.size() && expr[j] == '.' && j + 1 < expr.size() && identStart(expr[j + 1])) {
                    ++j;
                    continue;
                }
                break;
            }
            r += part;
            i = j;
            continue;
        }
        r += c;
        ++i;
    }
    return r;
}

std::vector<std::string> templateParams(const std::string& text) {
    std::vector<std::string> r;
    size_t i = 0;
    while ((i = text.find('{', i)) != std::string::npos) {
        size_t e = matchBracket(text, i);
        if (e >= text.size()) break;
        std::string inner = d2d::trim(text.substr(i + 1, e - i - 1));
        if (!inner.empty() && (inner[0] == '{' || inner[0] == '%')) inner = d2d::trim(inner.substr(1, inner.size() - 2));
        // Identifier chains in the template expression.
        size_t k = 0;
        while (k < inner.size()) {
            if (inner[k] == '\'' || inner[k] == '"') {
                k = skipQuoted(inner, k);
                continue;
            }
            if (!identStart(inner[k])) {
                ++k;
                continue;
            }
            std::string chain;
            while (k < inner.size() && (identChar(inner[k]) || inner[k] == '.')) chain += inner[k++];
            std::string lc = d2d::toLower(chain);
            static const std::set<std::string> skip = {"if", "else", "endif", "for", "in", "endfor", "set", "and", "or",
                                                       "not", "is", "none", "true", "false"};
            if (skip.count(lc)) continue;
            if (d2d::startsWith(lc, "params.") || d2d::startsWith(lc, "var.") || d2d::startsWith(lc, "macros.") ||
                chain.find('.') == std::string::npos) {
                addUnique(r, chain);
            }
        }
        i = e + 1;
    }
    return r;
}

std::vector<WriteQuery> parseWrites(const std::string& sql, const std::string& file, int line0) {
    std::vector<WriteQuery> out;
    for (const auto& p : splitSql(sql)) {
        if (isSchemaStatement(p)) continue;
        std::string s = p.clean;
        std::string low = lowerOutsideStrings(s);
        size_t i = 0;
        skipSpaces(low, i);
        // WITH a AS (...) INSERT INTO t SELECT ...: the CTEs go in front of the SELECT.
        std::string withPrefix;
        if (startsWord(low, i, "with")) {
            size_t k = findTop(low, "insert", i, low.size());
            if (k == std::string::npos) continue;
            withPrefix = s.substr(i, k - i);
            s = s.substr(k);
            low = low.substr(k);
            i = 0;
        }
        WriteQuery w;
        std::vector<std::string> columnList;
        size_t q0 = std::string::npos;
        if (startsWord(low, i, "insert")) {
            i += 6;
            skipSpaces(low, i);
            if (startsWord(low, i, "into")) i += 4;
            else if (startsWord(low, i, "overwrite")) i += 9;
            skipSpaces(low, i);
            if (startsWord(low, i, "table")) i += 5;
            skipSpaces(low, i);
            if (startsWord(low, i, "function")) continue;
            w.target = readName(s, i);
            skipSpaces(low, i);
            if (startsWord(low, i, "partition")) {
                i += 9;
                skipSpaces(low, i);
                if (i < s.size() && s[i] == '(') i = matchBracket(low, i) + 1;
                skipSpaces(low, i);
            }
            if (i < s.size() && s[i] == '(') {
                size_t j = i + 1;
                skipSpaces(low, j);
                if (!startsWord(low, j, "select") && !startsWord(low, j, "with")) {
                    size_t e = matchBracket(low, i);
                    for (auto part : splitTop(low, i + 1, e)) {
                        size_t a = part.first;
                        std::string n = d2d::toLower(readName(s, a));
                        size_t dot = n.rfind('.');
                        columnList.push_back(dot == std::string::npos ? n : n.substr(dot + 1));
                    }
                    i = e + 1;
                }
            }
            skipSpaces(low, i);
            if (startsWord(low, i, "select") || startsWord(low, i, "with") || (i < s.size() && s[i] == '(')) q0 = i;
            w.positional = columnList.empty();
        } else if (startsWord(low, i, "create")) {
            size_t limit = std::min(low.size(), i + 120);
            size_t kind = std::string::npos;
            bool view = false;
            for (size_t k = i; k < limit; ++k) {
                if (startsWord(low, k, "table") && (k == 0 || !identChar(low[k - 1]))) {
                    kind = k + 5;
                    break;
                }
                if (startsWord(low, k, "view") && (k == 0 || !identChar(low[k - 1]))) {
                    kind = k + 4;
                    view = true;
                    break;
                }
            }
            if (kind == std::string::npos) continue;
            i = kind;
            skipSpaces(low, i);
            if (startsWord(low, i, "if")) {
                i += 2;
                skipSpaces(low, i);
                if (startsWord(low, i, "not")) i += 3;
                skipSpaces(low, i);
                if (startsWord(low, i, "exists")) i += 6;
            }
            w.target = readName(s, i);
            skipSpaces(low, i);
            if (startsWord(low, i, "on")) {  // ON CLUSTER x
                i += 2;
                readName(s, i);
                skipSpaces(low, i);
            }
            if (view && startsWord(low, i, "to")) {
                i += 2;
                w.target = readName(s, i);
            }
            size_t as = std::string::npos;
            scanTop(low, i, low.size(), [&](size_t k) {
                if (!startsWord(low, k, "as") || identChar(low[k - 1])) return true;
                size_t j = k + 2;
                skipSpaces(low, j);
                if (startsWord(low, j, "select") || startsWord(low, j, "with") || (j < s.size() && s[j] == '(')) {
                    as = j;
                    return false;
                }
                return true;
            });
            if (as == std::string::npos) continue;
            // Column list of a view: CREATE VIEW v (a, b) AS ...
            if (view && i < s.size() && s[i] == '(' && matchBracket(low, i) < as) {
                size_t e = matchBracket(low, i);
                for (auto part : splitTop(low, i + 1, e)) {
                    size_t a = part.first;
                    std::string n = d2d::toLower(readName(s, a));
                    if (!n.empty()) columnList.push_back(n);
                }
            }
            q0 = as;
        } else {
            continue;
        }
        if (q0 == std::string::npos || w.target.empty()) continue;
        if (!withPrefix.empty()) s = s.substr(0, q0) + withPrefix + " " + s.substr(q0);
        Parser parser(s);
        SelPtr sel = parser.query(q0, s.size(), {});
        if (!sel || !sel->ok) continue;
        w.file = file + ":" + std::to_string(line0 + p.line - 1);
        w.sources = sel->sources;
        w.starFrom = sel->star;
        w.clauses = sel->clauses;
        w.rowKey = sel->rowKey;
        w.rowRefs = sel->rowRefs;
        w.rowParams = sel->rowParams;
        w.columns = sel->cols;
        w.values = sel->values;
        w.joins = sel->joins;
        if (!columnList.empty()) {
            w.positional = false;
            size_t n = std::min(columnList.size(), w.columns.size());
            w.columns.resize(n);
            for (size_t k = 0; k < n; ++k) w.columns[k].name = columnList[k];
            for (auto& u : w.values) {
                if (u.position >= 0 && static_cast<size_t>(u.position) < n) u.column = columnList[u.position];
            }
        } else {
            for (size_t k = 0; k < w.columns.size(); ++k) {
                if (w.columns[k].name.empty()) w.columns[k].name = "#" + std::to_string(k + 1);
            }
        }
        out.push_back(std::move(w));
    }
    return out;
}

}  // namespace dq
