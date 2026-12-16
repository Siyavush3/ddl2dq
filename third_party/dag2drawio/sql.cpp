// SPDX-License-Identifier: MIT
#include "sql.hpp"

#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <unordered_set>

#include "util.hpp"

namespace d2d {
namespace {

enum class T { Word, Quoted, String, Number, Sym };

struct Tok {
    T t;
    std::string text;  // original text (quoted identifiers without quotes)
    std::string up;    // upper case text for words
    int line;
};

bool isIdStart(unsigned char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c >= 0x80; }
bool isIdChar(unsigned char c) { return isIdStart(c) || (c >= '0' && c <= '9') || c == '$'; }

// ---------------------------------------------------------------------------
// Lexer with dbt / Jinja support
// ---------------------------------------------------------------------------
class Lexer {
public:
    Lexer(const std::string& s, std::string model) : s_(s), model_(std::move(model)) {}

    std::vector<Tok> run();

    bool dbt = false;
    std::string snapshot;
    std::string materialized;

private:
    const std::string& s_;
    std::string model_;
    size_t i_ = 0;
    int line_ = 1;
    size_t lastEnd_ = std::string::npos;  // end offset of the last token
    std::vector<Tok> out_;

    void push(T t, std::string text, size_t end) {
        Tok tok{t, text, t == T::Word ? toUpper(text) : std::string(), line_};
        out_.push_back(std::move(tok));
        lastEnd_ = end;
    }
    void countLines(size_t from, size_t to) {
        for (size_t k = from; k < to && k < s_.size(); ++k) {
            if (s_[k] == '\n') ++line_;
        }
    }
    void jinjaExpr(const std::string& inner, size_t start, size_t end);
    void jinjaStmt(const std::string& inner, size_t end);
    static std::vector<std::string> stringArgs(const std::string& inner, size_t from);
};

std::vector<std::string> Lexer::stringArgs(const std::string& inner, size_t from) {
    // Collects positional string literals of a call like ref('a', 'b', v=2).
    std::vector<std::string> args;
    size_t k = from;
    int depth = 0;
    while (k < inner.size()) {
        char c = inner[k];
        if (c == '(') {
            ++depth;
            ++k;
            continue;
        }
        if (c == ')') {
            if (--depth <= 0) break;
            ++k;
            continue;
        }
        if (c == '\'' || c == '"') {
            size_t e = inner.find(c, k + 1);
            if (e == std::string::npos) break;
            // Skip keyword arguments like version='2'.
            size_t b = k;
            while (b > 0 && (inner[b - 1] == ' ' || inner[b - 1] == '\t')) --b;
            bool kw = b > 0 && inner[b - 1] == '=';
            if (!kw) args.push_back(inner.substr(k + 1, e - k - 1));
            k = e + 1;
            continue;
        }
        ++k;
    }
    return args;
}

void Lexer::jinjaExpr(const std::string& raw, size_t start, size_t end) {
    std::string inner = trim(raw);
    if (!inner.empty() && inner.front() == '-') inner = trim(inner.substr(1));
    if (!inner.empty() && inner.back() == '-') inner = trim(inner.substr(0, inner.size() - 1));
    auto callName = [&](const char* name) {
        std::string n = name;
        if (!startsWith(inner, n)) return false;
        size_t k = n.size();
        while (k < inner.size() && inner[k] == ' ') ++k;
        return k < inner.size() && inner[k] == '(';
    };
    if (callName("ref")) {
        dbt = true;
        auto args = stringArgs(inner, inner.find('('));
        if (!args.empty()) push(T::Quoted, toLower(args.back()), end);
        return;
    }
    if (callName("source")) {
        dbt = true;
        auto args = stringArgs(inner, inner.find('('));
        if (args.size() >= 2) {
            push(T::Quoted, toLower(args[0]), end);
            push(T::Sym, ".", end);
            push(T::Quoted, toLower(args[1]), end);
        } else if (args.size() == 1) {
            push(T::Quoted, toLower(args[0]), end);
        }
        return;
    }
    if (callName("config")) {
        dbt = true;
        size_t m = inner.find("materialized");
        if (m != std::string::npos) {
            size_t q = inner.find_first_of("'\"", m);
            if (q != std::string::npos) {
                size_t e = inner.find(inner[q], q + 1);
                if (e != std::string::npos) materialized = toLower(inner.substr(q + 1, e - q - 1));
            }
        }
        return;
    }
    if (inner == "this") {
        std::string name = !snapshot.empty() ? snapshot : model_;
        push(T::Quoted, name.empty() ? std::string("this") : name, end);
        return;
    }
    // Any other expression stays in the name as a placeholder, for example {{ var('schema') }}.
    std::string text = "{{" + inner + "}}";
    if (!out_.empty() && lastEnd_ == start &&
        (out_.back().t == T::Word || out_.back().t == T::Quoted)) {
        out_.back().text += text;
        out_.back().t = T::Quoted;
        lastEnd_ = end;
        return;
    }
    push(T::Quoted, text, end);
}

void Lexer::jinjaStmt(const std::string& raw, size_t end) {
    std::string inner = trim(raw);
    if (!inner.empty() && inner.front() == '-') inner = trim(inner.substr(1));
    if (startsWith(inner, "snapshot ")) {
        dbt = true;
        snapshot = trim(inner.substr(9));
        size_t sp = snapshot.find_first_of(" \t-");
        if (sp != std::string::npos) snapshot = snapshot.substr(0, sp);
        snapshot = toLower(snapshot);
    } else if (startsWith(inner, "macro ")) {
        // Macro bodies are templates, not statements: skip to endmacro.
        size_t e = s_.find("endmacro", end);
        if (e != std::string::npos) {
            size_t close = s_.find("%}", e);
            if (close != std::string::npos) {
                countLines(end, close);
                i_ = close + 2;
            }
        }
    } else if (startsWith(inner, "if") || startsWith(inner, "for ") || startsWith(inner, "set ")) {
        if (inner.find("is_incremental") != std::string::npos) dbt = true;
    }
}

std::vector<Tok> Lexer::run() {
    const std::string& s = s_;
    const size_t n = s.size();
    while (i_ < n) {
        unsigned char c = static_cast<unsigned char>(s[i_]);
        if (c == '\n') {
            ++line_;
            ++i_;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v') {
            ++i_;
            continue;
        }
        // Comments
        if (c == '-' && i_ + 1 < n && s[i_ + 1] == '-') {
            while (i_ < n && s[i_] != '\n') ++i_;
            continue;
        }
        if (c == '/' && i_ + 1 < n && s[i_ + 1] == '*') {
            size_t e = s.find("*/", i_ + 2);
            if (e == std::string::npos) e = n;
            countLines(i_, e);
            i_ = std::min(n, e + 2);
            continue;
        }
        // Jinja
        if (c == '{' && i_ + 1 < n && (s[i_ + 1] == '{' || s[i_ + 1] == '%' || s[i_ + 1] == '#')) {
            char kind = s[i_ + 1];
            const char* close = kind == '{' ? "}}" : (kind == '%' ? "%}" : "#}");
            size_t e = s.find(close, i_ + 2);
            if (e == std::string::npos) e = n;
            std::string inner = s.substr(i_ + 2, e - i_ - 2);
            size_t start = i_;
            countLines(i_, e);
            i_ = std::min(n, e + 2);
            if (kind == '{') {
                jinjaExpr(inner, start, i_);
                // A word glued to the expression, like {{ prefix }}_orders.
                if (i_ < n && isIdChar(static_cast<unsigned char>(s[i_])) && !out_.empty()) {
                    size_t b = i_;
                    while (i_ < n && isIdChar(static_cast<unsigned char>(s[i_]))) ++i_;
                    out_.back().text += s.substr(b, i_ - b);
                    out_.back().t = T::Quoted;
                    lastEnd_ = i_;
                }
            } else if (kind == '%') {
                jinjaStmt(inner, i_);
            }
            continue;
        }
        // '#': T-SQL temp table (#name) or MySQL comment (# text)
        if (c == '#') {
            if (i_ + 1 < n && (isIdStart(static_cast<unsigned char>(s[i_ + 1])) || s[i_ + 1] == '#')) {
                size_t b = i_;
                ++i_;
                while (i_ < n && (isIdChar(static_cast<unsigned char>(s[i_])) || s[i_] == '#')) ++i_;
                push(T::Word, s.substr(b, i_ - b), i_);
                continue;
            }
            while (i_ < n && s[i_] != '\n') ++i_;
            continue;
        }
        // String literal
        if (c == '\'') {
            size_t b = i_ + 1;
            std::string v;
            size_t k = b;
            int startLine = line_;
            while (k < n) {
                if (s[k] == '\\' && k + 1 < n) {
                    v += s[k + 1];
                    k += 2;
                    continue;
                }
                if (s[k] == '\'') {
                    if (k + 1 < n && s[k + 1] == '\'') {
                        v += '\'';
                        k += 2;
                        continue;
                    }
                    break;
                }
                if (s[k] == '\n') ++line_;
                v += s[k];
                ++k;
            }
            i_ = std::min(n, k + 1);
            out_.push_back(Tok{T::String, v, {}, startLine});
            lastEnd_ = i_;
            continue;
        }
        // Quoted identifiers
        if (c == '"' || c == '`') {
            size_t k = i_ + 1;
            std::string v;
            while (k < n) {
                if (s[k] == static_cast<char>(c)) {
                    if (k + 1 < n && s[k + 1] == static_cast<char>(c)) {
                        v += static_cast<char>(c);
                        k += 2;
                        continue;
                    }
                    break;
                }
                if (s[k] == '\n') ++line_;
                v += s[k];
                ++k;
            }
            i_ = std::min(n, k + 1);
            push(T::Quoted, v, i_);
            continue;
        }
        if (c == '[') {
            bool subscript = !out_.empty() && lastEnd_ == i_ &&
                             (out_.back().t == T::Word || out_.back().t == T::Quoted ||
                              (out_.back().t == T::Sym && (out_.back().text == ")" || out_.back().text == "]")));
            size_t e = s.find(']', i_ + 1);
            size_t nl = s.find('\n', i_ + 1);
            if (!subscript && e != std::string::npos && (nl == std::string::npos || e < nl) && e > i_ + 1) {
                std::string v = s.substr(i_ + 1, e - i_ - 1);
                bool ident = std::all_of(v.begin(), v.end(), [](char ch) {
                    return ch != '[' && ch != ',' && ch != '\'' && ch != '(';
                });
                if (ident) {
                    i_ = e + 1;
                    push(T::Quoted, v, i_);
                    continue;
                }
            }
            ++i_;
            push(T::Sym, "[", i_);
            continue;
        }
        // Dollar quoting: $$ ... $$ or $tag$ ... $tag$
        if (c == '$') {
            size_t k = i_ + 1;
            while (k < n && isIdChar(static_cast<unsigned char>(s[k])) && s[k] != '$') ++k;
            if (k < n && s[k] == '$') {
                std::string tag = s.substr(i_, k - i_ + 1);
                size_t e = s.find(tag, k + 1);
                if (e == std::string::npos) e = n;
                std::string body = s.substr(k + 1, e - k - 1);
                int startLine = line_;
                countLines(i_, e);
                i_ = std::min(n, e + tag.size());
                out_.push_back(Tok{T::String, body, {}, startLine});
                lastEnd_ = i_;
                continue;
            }
            if (i_ + 1 < n && s[i_ + 1] == '{') {  // ${var}
                size_t e = s.find('}', i_);
                if (e == std::string::npos) e = n - 1;
                std::string v = s.substr(i_, e - i_ + 1);
                i_ = e + 1;
                push(T::Quoted, v, i_);
                continue;
            }
            size_t b = i_++;
            while (i_ < n && isIdChar(static_cast<unsigned char>(s[i_]))) ++i_;
            push(T::Word, s.substr(b, i_ - b), i_);
            continue;
        }
        if (c >= '0' && c <= '9') {
            size_t b = i_;
            while (i_ < n && (isIdChar(static_cast<unsigned char>(s[i_])) || s[i_] == '.')) ++i_;
            out_.push_back(Tok{T::Number, s.substr(b, i_ - b), {}, line_});
            lastEnd_ = i_;
            continue;
        }
        if (isIdStart(c) || c == '@') {
            size_t b = i_++;
            bool stage = c == '@';
            while (i_ < n) {
                unsigned char d = static_cast<unsigned char>(s[i_]);
                if (isIdChar(d) || (stage && (d == '/' || d == '.' || d == '~' || d == '%' || d == '-'))) {
                    ++i_;
                } else {
                    break;
                }
            }
            push(T::Word, s.substr(b, i_ - b), i_);
            continue;
        }
        if (c == ':') {
            if (i_ + 1 < n && s[i_ + 1] == ':') {
                i_ += 2;
                push(T::Sym, "::", i_);
                continue;
            }
            if (i_ + 1 < n && isIdStart(static_cast<unsigned char>(s[i_ + 1]))) {  // bind parameter
                size_t b = i_++;
                while (i_ < n && isIdChar(static_cast<unsigned char>(s[i_]))) ++i_;
                push(T::Word, s.substr(b, i_ - b), i_);
                continue;
            }
        }
        ++i_;
        push(T::Sym, std::string(1, static_cast<char>(c)), i_);
    }
    return std::move(out_);
}

// ---------------------------------------------------------------------------
// Statement analysis
// ---------------------------------------------------------------------------
const std::unordered_set<std::string>& reservedFirst() {
    static const std::unordered_set<std::string> s = {
        "SELECT", "FROM",    "WHERE",   "JOIN",   "ON",        "USING",    "LATERAL", "VALUES",  "AS",
        "SET",    "WITH",    "INTO",    "ONLY",   "AND",       "OR",       "NOT",     "CASE",    "WHEN",
        "THEN",   "ELSE",    "END",     "GROUP",  "ORDER",     "BY",       "HAVING",  "LIMIT",   "UNION",
        "ALL",    "DISTINCT", "INNER",  "LEFT",   "RIGHT",     "FULL",     "OUTER",   "CROSS",   "NATURAL",
        "IF",     "EXISTS",  "NULL",    "TRUE",   "FALSE",     "PARTITION", "IN",     "IS",      "TABLE",
        "UNNEST", "INSERT",  "UPDATE",  "DELETE", "MERGE",     "CREATE",   "DROP",    "WINDOW",  "QUALIFY",
        "INTERSECT", "EXCEPT", "MINUS", "OFFSET", "FETCH",     "RETURNING", "DEFAULT", "OVERWRITE", "DIRECTORY",
        "SELECT"};
    return s;
}

const std::unordered_set<std::string>& aliasStop() {
    static const std::unordered_set<std::string> s = {
        "WHERE",  "JOIN",     "INNER",   "LEFT",      "RIGHT",   "FULL",     "OUTER",   "CROSS",    "NATURAL",
        "ON",     "USING",    "GROUP",   "ORDER",     "HAVING",  "LIMIT",    "UNION",   "INTERSECT", "EXCEPT",
        "MINUS",  "WINDOW",   "QUALIFY", "SET",       "WHEN",    "THEN",     "ELSE",    "END",      "AND",
        "OR",     "FOR",      "WITH",    "FETCH",     "OFFSET",  "LATERAL",  "PIVOT",   "UNPIVOT",  "SAMPLE",
        "TABLESAMPLE", "VALUES", "SELECT", "FROM",    "INTO",    "AS",       "RETURNING", "PARTITION", "CLUSTER",
        "DISTRIBUTE", "SORT", "ANTI",    "SEMI",      "APPLY",   "NOT",      "MATCHED", "DO",       "BY",
        "IS",     "IN",       "PREWHERE", "FINAL",    "GLOBAL",  "ARRAY",    "ASOF",    "START",    "CONNECT",
        "MODEL",  "OPTION",   "STRAIGHT_JOIN", "USE", "FORCE",   "IGNORE",   "LOCK",    "AT",       "BEFORE",
        "CHANGES", "INSERT",  "UPDATE",  "DELETE",    "MERGE",   "CREATE",   "DROP",    "TRUNCATE", "ALTER",
        "COPY",   "OVERWRITE", "IF",     "BEGIN",     "GO",      "DECLARE",  "EXEC",    "EXECUTE",  "CALL",
        "TO",     "FILE_FORMAT", "PATTERN", "CREDENTIALS", "STORAGE_INTEGRATION", "LIKE", "CLONE", "OPTIONS",
        "TBLPROPERTIES", "LOCATION", "STORED", "ROW", "COMMENT", "PRIMARY", "UNIQUE", "CONSTRAINT"};
    return s;
}

// Words before '(' that do not make a function call.
const std::unordered_set<std::string>& parenIntro() {
    static const std::unordered_set<std::string> s = {
        "IN",    "EXISTS", "FROM",  "JOIN",  "AS",    "USING", "ANY",   "ALL",    "SOME",     "LATERAL", "VALUES",
        "INTO",  "ON",     "WHERE", "AND",   "OR",    "NOT",   "SELECT", "UNION", "INTERSECT", "EXCEPT", "MINUS",
        "THEN",  "ELSE",   "WHEN",  "CASE",  "RETURN", "BY",   "HAVING", "SET",   "WITH",     "IS",      "LIKE",
        "BETWEEN", "APPLY", "TABLE", "DISTINCT"};
    return s;
}

const std::unordered_set<std::string>& tableFunctionsWithFiles() {
    static const std::unordered_set<std::string> s = {"read_csv",     "read_csv_auto", "read_parquet", "read_json",
                                                      "read_json_auto", "parquet_scan", "delta_scan",   "iceberg_scan",
                                                      "openrowset",   "s3",            "url",          "file"};
    return s;
}

const std::unordered_set<std::string>& splitHeads() {
    static const std::unordered_set<std::string> s = {"INSERT", "UPDATE", "DELETE", "MERGE",   "CREATE",
                                                      "DROP",   "TRUNCATE", "ALTER", "DECLARE", "COPY",
                                                      "GRANT",  "UPSERT"};
    return s;
}

class StatementAnalyzer {
public:
    StatementAnalyzer(const std::vector<Tok>& toks, size_t b, size_t e) : t_(toks), b_(b), e_(e) {
        // Match parentheses inside the chunk.
        match_.assign(e - b, e);
        std::vector<size_t> stack;
        for (size_t i = b; i < e; ++i) {
            if (isSym(i, "(")) {
                stack.push_back(i);
            } else if (isSym(i, ")") && !stack.empty()) {
                match_[stack.back() - b] = i;
                stack.pop_back();
            }
        }
    }

    bool analyze(SqlStatement& st);

private:
    const std::vector<Tok>& t_;
    size_t b_, e_;
    std::vector<size_t> match_;
    std::set<std::string> ctes_;
    std::set<size_t> skipFrom_;
    std::map<std::string, std::string> aliases_;  // alias -> table
    SqlStatement* st_ = nullptr;

    bool isSym(size_t i, const char* s) const { return i < e_ && t_[i].t == T::Sym && t_[i].text == s; }
    bool isKw(size_t i, const char* s) const { return i < e_ && t_[i].t == T::Word && t_[i].up == s; }
    size_t matchOf(size_t i) const { return i >= b_ && i < e_ ? match_[i - b_] : e_; }

    static std::string partText(const Tok& t) { return t.t == T::Quoted ? t.text : toLower(t.text); }

    // Parses a dotted name. Returns the index after it, or `i` if there is no name.
    size_t parseName(size_t i, std::string& out, bool allowKeyword = false) const {
        out.clear();
        std::vector<std::string> parts;
        size_t k = i;
        while (k < e_) {
            const Tok& tk = t_[k];
            bool ok = false;
            if (tk.t == T::Quoted) {
                ok = true;
            } else if (tk.t == T::Word) {
                if (tk.text[0] == ':' || tk.text[0] == '$') {
                    ok = parts.empty() ? false : true;
                } else {
                    ok = !parts.empty() || allowKeyword || !reservedFirst().count(tk.up);
                }
            }
            if (!ok) {
                if (parts.empty()) return i;
                break;
            }
            parts.push_back(partText(tk));
            ++k;
            if (isSym(k, ".")) {
                // a..b (default schema) or a.b
                while (isSym(k + 1, ".")) {
                    parts.emplace_back();
                    ++k;
                }
                if (k + 1 < e_ && (t_[k + 1].t == T::Word || t_[k + 1].t == T::Quoted)) {
                    ++k;
                    continue;
                }
                break;  // t.* or trailing dot
            }
            break;
        }
        if (parts.empty()) return i;
        out = join(parts, ".");
        return k;
    }

    size_t skipParens(size_t i) const {
        if (!isSym(i, "(")) return i;
        size_t m = matchOf(i);
        return m >= e_ ? e_ : m + 1;
    }

    // Skips an alias, column alias list and table hints after a table name.
    size_t skipAlias(size_t i, const std::string& table) {
        std::string alias;
        if (isKw(i, "AS")) {
            ++i;
            if (i < e_ && (t_[i].t == T::Word || t_[i].t == T::Quoted)) {
                alias = partText(t_[i]);
                ++i;
            }
        } else if (i < e_ && ((t_[i].t == T::Word && !aliasStop().count(t_[i].up) && t_[i].text[0] != '@') ||
                              t_[i].t == T::Quoted)) {
            alias = partText(t_[i]);
            ++i;
        }
        if (!alias.empty() && !table.empty()) aliases_[alias] = table;
        if (!alias.empty() && isSym(i, "(")) i = skipParens(i);
        // Hints: WITH (NOLOCK), FINAL, time travel AT(...)/BEFORE(...)
        for (int guard = 0; guard < 4; ++guard) {
            if (isKw(i, "WITH") && isSym(i + 1, "(")) {
                i = skipParens(i + 1);
            } else if (isKw(i, "FINAL")) {
                ++i;
            } else if ((isKw(i, "AT") || isKw(i, "BEFORE") || isKw(i, "TABLESAMPLE") || isKw(i, "SAMPLE")) &&
                       isSym(i + 1, "(")) {
                i = skipParens(i + 1);
            } else {
                break;
            }
        }
        return i;
    }

    void addSource(const std::string& name) {
        if (name.empty()) return;
        std::string low = toLower(name);
        if (low == "dual") return;
        if (ctes_.count(name) || ctes_.count(low)) return;
        if (name[0] == '@') {
            pushUnique(st_->externalSources, name);
            return;
        }
        pushUnique(st_->sources, name);
    }

    static void pushUnique(std::vector<std::string>& v, const std::string& s) {
        if (!s.empty() && std::find(v.begin(), v.end(), s) == v.end()) v.push_back(s);
    }

    // FROM a, b c, (subquery) ...
    size_t parseTableList(size_t i, bool single) {
        for (int guard = 0; guard < 1000 && i < e_; ++guard) {
            while (isKw(i, "LATERAL") || isKw(i, "ONLY")) ++i;
            if (i >= e_) break;
            if (isSym(i, "(")) return i;  // subquery: the scanner handles it
            if (isKw(i, "TABLE") && isSym(i + 1, "(")) return i;
            if (t_[i].t == T::String) {
                pushUnique(st_->externalSources, t_[i].text);
                i = skipAlias(i + 1, {});
            } else {
                std::string name;
                size_t j = parseName(i, name);
                if (j == i) return i;
                if (isSym(j, "(")) {  // table function
                    if (tableFunctionsWithFiles().count(toLower(name)) && j + 1 < e_ && t_[j + 1].t == T::String) {
                        pushUnique(st_->externalSources, t_[j + 1].text);
                    }
                    return j;
                }
                addSource(name);
                i = skipAlias(j, name);
            }
            if (!single && isSym(i, ",")) {
                ++i;
                continue;
            }
            break;
        }
        return i;
    }

    void collectCtes(size_t& mainStart) {
        mainStart = e_;
        bool first = true;
        for (size_t i = b_; i < e_; ++i) {
            if (!isKw(i, "WITH") || isSym(i + 1, "(")) continue;
            size_t j = i + 1;
            if (isKw(j, "RECURSIVE")) ++j;
            bool found = false;
            for (int guard = 0; guard < 500 && j < e_; ++guard) {
                if (!(t_[j].t == T::Word || t_[j].t == T::Quoted)) break;
                std::string name = partText(t_[j]);
                size_t k = j + 1;
                if (isSym(k, "(")) k = skipParens(k);
                if (!isKw(k, "AS")) break;
                ++k;
                if (isKw(k, "NOT")) ++k;
                if (isKw(k, "MATERIALIZED")) ++k;
                if (!isSym(k, "(")) break;
                ctes_.insert(name);
                found = true;
                j = skipParens(k);
                if (isSym(j, ",")) {
                    ++j;
                    continue;
                }
                break;
            }
            if (found && first) {
                mainStart = j;
                first = false;
            }
        }
    }

    void scanSources() {
        std::vector<char> stack;  // 'f' function call, 'g' group or subquery
        for (size_t i = b_; i < e_; ++i) {
            const Tok& tk = t_[i];
            if (tk.t == T::Sym && tk.text == "(") {
                char kind = 'g';
                if (i > b_) {
                    const Tok& prev = t_[i - 1];
                    if ((prev.t == T::Word && !parenIntro().count(prev.up)) || prev.t == T::Quoted) kind = 'f';
                }
                if (isKw(i + 1, "SELECT") || isKw(i + 1, "WITH")) kind = 'g';
                stack.push_back(kind);
                continue;
            }
            if (tk.t == T::Sym && tk.text == ")") {
                if (!stack.empty()) stack.pop_back();
                continue;
            }
            if (!stack.empty() && stack.back() == 'f') continue;
            if (tk.t != T::Word) continue;
            if (tk.up == "FROM") {
                if (skipFrom_.count(i)) continue;
                if (i >= b_ + 2 && isKw(i - 1, "DISTINCT") && isKw(i - 2, "IS")) continue;
                size_t j = parseTableList(i + 1, false);
                if (j > i + 1) i = j - 1;
            } else if (tk.up == "JOIN" || tk.up == "STRAIGHT_JOIN") {
                size_t j = parseTableList(i + 1, true);
                if (j > i + 1) i = j - 1;
            } else if (tk.up == "USING" && !isSym(i + 1, "(")) {
                size_t j = parseTableList(i + 1, true);
                if (j > i + 1) i = j - 1;
            } else if ((tk.up == "LIKE" || tk.up == "CLONE") && i > b_ && st_->kind == "CREATE TABLE") {
                // CREATE TABLE x LIKE y / CLONE y: only right after the target name
                std::string name;
                size_t j = parseName(i + 1, name);
                if (j > i + 1 && !isSym(j, "(")) {
                    addSource(name);
                    st_->kind = tk.up == "LIKE" ? "LIKE" : "CLONE";
                    i = j - 1;
                }
            }
        }
    }

    bool analyzeHead(size_t k);
};

bool StatementAnalyzer::analyzeHead(size_t k) {
    SqlStatement& st = *st_;
    const std::string h = t_[k].up;
    std::string name;
    if (h == "CREATE") {
        size_t j = k + 1;
        bool temp = false, view = false, found = false;
        for (int guard = 0; guard < 12 && j < e_; ++guard, ++j) {
            const std::string& w = t_[j].up;
            if (t_[j].t != T::Word) break;
            if (w == "TABLE") {
                found = true;
                break;
            }
            if (w == "VIEW") {
                view = true;
                found = true;
                break;
            }
            if (w == "TEMP" || w == "TEMPORARY" || w == "VOLATILE") temp = true;
            static const std::unordered_set<std::string> mods = {
                "OR",       "REPLACE", "TEMP",    "TEMPORARY", "TRANSIENT", "VOLATILE", "GLOBAL", "LOCAL",
                "UNLOGGED", "EXTERNAL", "MULTISET", "SET",     "SECURE",    "RECURSIVE", "MATERIALIZED", "DYNAMIC",
                "ICEBERG",  "HYBRID",  "ALTER",   "FORCE",     "NOFORCE",   "EDITIONABLE", "NONEDITIONABLE",
                "PRIVATE",  "STREAMING", "LIVE",  "SNAPSHOT",  "INCREMENTAL"};
            if (!mods.count(w)) break;
        }
        if (!found) return false;
        ++j;
        if (isKw(j, "IF") && isKw(j + 1, "NOT") && isKw(j + 2, "EXISTS")) j += 3;
        size_t after = parseName(j, name, true);
        if (after == j) return false;
        st.targets.push_back(name);
        st.targetIsView = view;
        st.targetIsTemp = temp || name[0] == '#';
        st.kind = view ? "VIEW" : "CREATE TABLE";
        // CTAS: AS SELECT / AS WITH / AS ( at depth 0 after the name
        size_t i = after;
        if (isSym(i, "(")) i = skipParens(i);
        for (; i < e_; ++i) {
            if (isSym(i, "(")) {
                i = skipParens(i) - 1;
                continue;
            }
            if (isKw(i, "AS") && (isKw(i + 1, "SELECT") || isKw(i + 1, "WITH") || isSym(i + 1, "("))) {
                if (!view) st.kind = "CTAS";
                break;
            }
            if (isKw(i, "SELECT")) {
                if (!view) st.kind = "CTAS";
                break;
            }
        }
        return true;
    }
    if (h == "INSERT" || h == "UPSERT" || h == "REPLACE") {
        size_t j = k + 1;
        if (isKw(j, "ALL") || isKw(j, "FIRST")) {  // Oracle multi-table insert
            for (size_t i = j; i < e_; ++i) {
                if (isKw(i, "INTO")) {
                    if (parseName(i + 1, name, true) > i + 1) {
                        pushUnique(st.targets, name);
                    }
                }
            }
            st.kind = "INSERT";
            return !st.targets.empty();
        }
        static const std::unordered_set<std::string> mods = {"INTO", "OVERWRITE", "TABLE", "IGNORE", "OR",
                                                             "REPLACE", "LOW_PRIORITY", "DELAYED", "HIGH_PRIORITY",
                                                             "ROLLBACK", "ABORT", "FAIL"};
        while (j < e_ && t_[j].t == T::Word && mods.count(t_[j].up)) ++j;
        if (isKw(j, "DIRECTORY") || isKw(j, "LOCAL")) {
            while (j < e_ && t_[j].t != T::String) ++j;
            if (j < e_) pushUnique(st.externalTargets, t_[j].text);
            st.kind = "EXPORT";
            return true;
        }
        if (parseName(j, name, true) == j) return false;
        st.targets.push_back(name);
        st.kind = h == "INSERT" ? "INSERT" : h;
        return true;
    }
    if (h == "MERGE") {
        size_t j = k + 1;
        if (isKw(j, "INTO")) ++j;
        if (parseName(j, name, true) == j) return false;
        st.targets.push_back(name);
        st.kind = "MERGE";
        return true;
    }
    if (h == "UPDATE") {
        size_t j = k + 1;
        while (isKw(j, "ONLY") || isKw(j, "LOW_PRIORITY") || isKw(j, "IGNORE")) ++j;
        if (parseName(j, name, true) == j) return false;
        st.targets.push_back(name);
        st.kind = "UPDATE";
        return true;
    }
    if (h == "DELETE") {
        size_t j = k + 1;
        if (isKw(j, "FROM")) {
            skipFrom_.insert(j);
            ++j;
        }
        if (isKw(j, "ONLY")) ++j;
        if (parseName(j, name, true) == j) return false;
        st.targets.push_back(name);
        st.kind = "DELETE";
        return true;
    }
    if (h == "COPY") {
        size_t j = k + 1;
        if (isKw(j, "INTO")) ++j;
        bool toFile = false;
        if (j < e_ && t_[j].t == T::String) {
            pushUnique(st.externalTargets, t_[j].text);
            ++j;
            toFile = true;
        } else if (j < e_ && t_[j].t == T::Word && t_[j].text[0] == '@') {
            pushUnique(st.externalTargets, t_[j].text);
            ++j;
            toFile = true;
        } else {
            size_t a = parseName(j, name, true);
            if (a == j) return false;
            j = a;
        }
        if (isSym(j, "(")) j = skipParens(j);
        if (isKw(j, "TO")) {  // PostgreSQL COPY t TO 'file'
            if (!name.empty()) pushUnique(st.sources, name);
            if (j + 1 < e_ && t_[j + 1].t == T::String) pushUnique(st.externalTargets, t_[j + 1].text);
            st.kind = "COPY";
            return true;
        }
        if (!toFile && !name.empty()) st.targets.push_back(name);
        st.kind = "COPY";
        if (isKw(j, "FROM") && j + 1 < e_) {
            skipFrom_.insert(j);
            const Tok& src = t_[j + 1];
            if (src.t == T::String || (src.t == T::Word && src.text[0] == '@')) {
                pushUnique(st.externalSources, src.text);
            } else {
                std::string s;
                if (parseName(j + 1, s) > j + 1) addSource(s);
            }
        }
        return true;
    }
    if (h == "LOAD") {
        for (size_t i = k; i < e_; ++i) {
            if (t_[i].t == T::String && st.externalSources.empty()) pushUnique(st.externalSources, t_[i].text);
            if (isKw(i, "INTO")) {
                size_t j = i + 1;
                if (isKw(j, "TABLE")) ++j;
                if (parseName(j, name, true) > j) st.targets.push_back(name);
                break;
            }
        }
        st.kind = "LOAD";
        return !st.targets.empty();
    }
    if (h == "EXCHANGE" && (isKw(k + 1, "TABLES") || isKw(k + 1, "TABLE") || isKw(k + 1, "DICTIONARIES"))) {
        // ClickHouse: EXCHANGE TABLES live AND staged — the staged data becomes the live table.
        size_t a = parseName(k + 2, name, true);
        std::string other;
        if (a > k + 2 && isKw(a, "AND") && parseName(a + 1, other, true) > a + 1) {
            st.sources.push_back(other);
            st.targets.push_back(name);
            st.kind = "EXCHANGE";
            return true;
        }
        return false;
    }
    if (h == "RENAME" && isKw(k + 1, "TABLE")) {
        // ClickHouse / MySQL: RENAME TABLE a TO b [, c TO d]
        size_t j = k + 2;
        while (j < e_) {
            std::string from, to;
            size_t a = parseName(j, from, true);
            if (a == j || !isKw(a, "TO")) break;
            size_t b = parseName(a + 1, to, true);
            if (b == a + 1) break;
            st.sources.push_back(from);
            st.targets.push_back(to);
            j = b;
            if (!isSym(j, ",")) break;
            ++j;
        }
        st.kind = "RENAME";
        return !st.targets.empty();
    }
    if (h == "ALTER") {
        size_t j = k + 1;
        if (!isKw(j, "TABLE")) return false;
        ++j;
        if (isKw(j, "IF") && isKw(j + 1, "EXISTS")) j += 2;
        size_t a = parseName(j, name, true);
        if (a == j) return false;
        if (isKw(a, "RENAME") && isKw(a + 1, "TO")) {
            std::string to;
            if (parseName(a + 2, to, true) > a + 2) {
                st.sources.push_back(name);
                st.targets.push_back(to);
                st.kind = "RENAME";
                return true;
            }
        }
        return false;
    }
    if (h == "SELECT") {
        // SELECT ... INTO new_table FROM ...
        int depth = 0;
        for (size_t i = k + 1; i < e_; ++i) {
            if (isSym(i, "(")) ++depth;
            else if (isSym(i, ")")) --depth;
            else if (depth == 0 && isKw(i, "FROM")) break;
            else if (depth == 0 && isKw(i, "INTO")) {
                size_t j = i + 1;
                if (isKw(j, "TEMP") || isKw(j, "TEMPORARY") || isKw(j, "UNLOGGED")) ++j;
                if (isKw(j, "TABLE")) ++j;
                if (j < e_ && t_[j].t == T::Word && (t_[j].text[0] == '@' || t_[j].text[0] == ':')) break;
                if (parseName(j, name, true) > j) {
                    st.targets.push_back(name);
                    st.targetIsTemp = name[0] == '#';
                    st.kind = "SELECT INTO";
                    return true;
                }
                break;
            }
        }
        st.kind = "SELECT";
        st.isQuery = true;
        return true;
    }
    if (h == "VALUES" || h == "TABLE") {
        st.kind = "SELECT";
        st.isQuery = true;
        return true;
    }
    return false;
}

bool StatementAnalyzer::analyze(SqlStatement& st) {
    st_ = &st;
    if (b_ >= e_) return false;
    st.line = t_[b_].line;
    size_t head = b_;
    while (isSym(head, "(")) ++head;  // (SELECT ...) UNION ...
    size_t mainStart = e_;
    collectCtes(mainStart);
    if (isKw(head, "WITH")) {
        if (mainStart >= e_) return false;
        head = mainStart;
        while (isSym(head, "(")) ++head;
    }
    if (head >= e_ || t_[head].t != T::Word) return false;
    if (!analyzeHead(head)) return false;
    scanSources();
    // UPDATE alias SET ... FROM table alias (T-SQL)
    for (auto& t : st.targets) {
        auto it = aliases_.find(t);
        if (it != aliases_.end() && it->second != t) t = it->second;
    }
    // A statement never reads from itself in the lineage graph.
    st.sources.erase(std::remove_if(st.sources.begin(), st.sources.end(),
                                    [&](const std::string& s) {
                                        if (aliases_.count(s) && !ctes_.count(s)) {
                                            // alias used as a table name in DELETE/UPDATE: ignore
                                        }
                                        return std::find(st.targets.begin(), st.targets.end(), s) != st.targets.end();
                                    }),
                     st.sources.end());
    if (!st.isQuery && st.kind == "CREATE TABLE" && st.sources.empty() && st.externalSources.empty()) {
        st.definitionOnly = true;
    }
    if (st.isQuery && st.sources.empty() && st.externalSources.empty()) return false;
    return true;
}

}  // namespace

SqlAnalysis analyzeSql(const std::string& text, const std::string& modelName) {
    SqlAnalysis res;
    Lexer lex(text, toLower(modelName));
    std::vector<Tok> toks = lex.run();
    res.dbtModel = lex.dbt;
    res.materialized = lex.materialized;
    res.modelName = !lex.snapshot.empty() ? lex.snapshot : toLower(modelName);

    // Split into statements: ';', GO lines and statement keywords at depth 0.
    std::vector<std::pair<size_t, size_t>> chunks;
    size_t start = 0;
    int depth = 0;
    bool withMainSeen = false;
    auto flush = [&](size_t end) {
        if (end > start) chunks.emplace_back(start, end);
        start = end;
        withMainSeen = false;
    };
    for (size_t i = 0; i < toks.size(); ++i) {
        const Tok& t = toks[i];
        if (t.t == T::Sym) {
            if (t.text == "(") ++depth;
            else if (t.text == ")") depth = std::max(0, depth - 1);
            else if (t.text == ";") {
                flush(i);
                start = i + 1;
                depth = 0;
            }
            continue;
        }
        if (t.t != T::Word || depth != 0) continue;
        if (t.up == "GO") {
            bool alone = (i == 0 || toks[i - 1].line != t.line) && (i + 1 >= toks.size() || toks[i + 1].line != t.line);
            if (alone) {
                flush(i);
                start = i + 1;
                continue;
            }
        }
        if (i == start) continue;
        bool chunkIsWith = toks[start].t == T::Word && toks[start].up == "WITH";
        if (chunkIsWith && !withMainSeen &&
            (t.up == "SELECT" || t.up == "INSERT" || t.up == "UPDATE" || t.up == "DELETE" || t.up == "MERGE")) {
            withMainSeen = true;
            continue;
        }
        if (!splitHeads().count(t.up)) continue;
        const Tok& prev = toks[i - 1];
        if (prev.t == T::Word) {
            static const std::unordered_set<std::string> noSplitAfter = {"THEN", "DO", "FOR", "ON", "COMMIT", "OR",
                                                                         "BEFORE", "AFTER", "INSTEAD", "OF", "GRANT",
                                                                         "CASCADE", "IF", "REPLACE", "NOT", "TO", "ALTER"};
            if (noSplitAfter.count(prev.up)) continue;
        }
        if (prev.t == T::Sym && prev.text == ",") continue;  // GRANT SELECT, INSERT, UPDATE
        flush(i);
    }
    flush(toks.size());

    for (auto& c : chunks) {
        SqlStatement st;
        StatementAnalyzer an(toks, c.first, c.second);
        if (an.analyze(st)) res.statements.push_back(std::move(st));
    }

    // dbt: the bare SELECT of a model file is the model itself.
    if (res.dbtModel && !res.modelName.empty()) {
        for (auto& st : res.statements) {
            if (!st.isQuery) continue;
            st.isQuery = false;
            st.targets = {res.modelName};
            st.sources.erase(std::remove(st.sources.begin(), st.sources.end(), res.modelName), st.sources.end());
            st.kind = lex.snapshot.empty() ? "dbt model" : "dbt snapshot";
            st.targetIsView = res.materialized == "view";
            st.targetIsTemp = res.materialized == "ephemeral";
        }
    }
    return res;
}

bool looksLikeSql(const std::string& text) {
    if (text.size() < 8) return false;
    if (text.find(' ') == std::string::npos && text.find('\n') == std::string::npos) return false;
    std::string up = toUpper(text);
    static const char* kws[] = {"SELECT ", "INSERT ", "CREATE ", "MERGE ", "UPDATE ", "DELETE ", "COPY ", "WITH ",
                                "EXCHANGE ", "RENAME "};
    for (auto* k : kws) {
        if (up.find(k) != std::string::npos) return true;
    }
    return false;
}

bool startsLikeSql(const std::string& text) {
    size_t i = 0;
    const size_t n = text.size();
    for (;;) {
        while (i < n && (std::isspace(static_cast<unsigned char>(text[i])) || text[i] == '(')) ++i;
        if (text.compare(i, 2, "--") == 0) {
            while (i < n && text[i] != '\n') ++i;
        } else if (text.compare(i, 2, "/*") == 0) {
            size_t e = text.find("*/", i + 2);
            i = e == std::string::npos ? n : e + 2;
        } else {
            break;
        }
    }
    size_t j = i;
    while (j < n && (std::isalpha(static_cast<unsigned char>(text[j])) || text[j] == '_')) ++j;
    if (j == i || j >= n) return false;
    std::string word = toUpper(text.substr(i, j - i));
    static const std::unordered_set<std::string> heads = {"SELECT", "WITH",  "INSERT", "UPDATE", "DELETE",  "MERGE",
                                                          "CREATE", "COPY",  "UPSERT", "REPLACE", "EXCHANGE", "RENAME",
                                                          "ALTER",  "LOAD",  "UNLOAD", "TRUNCATE"};
    if (!heads.count(word)) return false;
    if (text.find_first_of(" \t\r\n", j) != j) return false;
    // The words that make it a statement, not a sentence that starts with "Select" or "Update".
    std::string up = " ";
    for (size_t k = j; k < n; ++k) {
        char c = text[k];
        up += std::isspace(static_cast<unsigned char>(c)) ? ' ' : static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    up += " ";
    auto has = [&](const char* w) { return up.find(w) != std::string::npos; };
    auto next = [&]() {
        size_t a = up.find_first_not_of(' ');
        if (a == std::string::npos) return std::string();
        size_t b = up.find_first_of(" (", a);
        return up.substr(a, b == std::string::npos ? std::string::npos : b - a);
    };
    if (word == "SELECT") return has(" FROM ");
    if (word == "WITH") return has(" AS ") && has("SELECT");
    if (word == "INSERT" || word == "UPSERT" || word == "REPLACE") return has(" INTO ") || has(" TABLE ") || has(" OVERWRITE ");
    if (word == "UPDATE") return has(" SET ");
    if (word == "DELETE") return has(" FROM ") || has(" WHERE ");
    if (word == "MERGE") return has(" INTO ") || has(" USING ");
    if (word == "COPY") return has(" INTO ") || has(" FROM ") || has(" TO ");
    if (word == "EXCHANGE") return next() == "TABLES" || next() == "TABLE" || next() == "DICTIONARIES";
    if (word == "RENAME" || word == "ALTER") return next() == "TABLE";
    if (word == "LOAD") return next() == "DATA";
    if (word == "UNLOAD") return has("(") || has(" TO ");
    if (word == "CREATE") {
        static const std::unordered_set<std::string> kinds = {
            "TABLE", "VIEW",      "OR",       "TEMP",      "TEMPORARY", "MATERIALIZED", "GLOBAL", "LOCAL",
            "TRANSIENT", "EXTERNAL", "IF",    "DICTIONARY", "UNLOGGED", "VOLATILE",     "MULTISET", "SECURE"};
        return kinds.count(next()) != 0;
    }
    return true;  // TRUNCATE
}

}  // namespace d2d
