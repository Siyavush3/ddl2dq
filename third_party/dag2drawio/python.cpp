// SPDX-License-Identifier: MIT
//
// A small Python front end: tokenizer, a tolerant parser for the statement and
// expression subset that DAG files use, and a symbolic evaluator that tracks
// DAGs, tasks and the dependencies between them. Nothing is executed.
#include "python.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <unordered_map>
#include <unordered_set>

#include "sql.hpp"
#include "util.hpp"

namespace d2d {
namespace {

// ---------------------------------------------------------------------------
// Tokenizer
// ---------------------------------------------------------------------------
enum class Tk { Name, Number, String, Op, Newline, Indent, Dedent, End };

struct Token {
    Tk t;
    std::string v;
    int line = 0;
    bool fstr = false;
};

bool idStart(unsigned char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c >= 0x80; }
bool idChar(unsigned char c) { return idStart(c) || (c >= '0' && c <= '9'); }

std::vector<Token> tokenize(const std::string& s) {
    std::vector<Token> out;
    std::vector<int> indents{0};
    const size_t n = s.size();
    size_t i = 0;
    int line = 1, depth = 0;
    bool lineStart = true;

    auto push = [&](Tk t, std::string v, int ln, bool f = false) { out.push_back(Token{t, std::move(v), ln, f}); };
    auto needNewline = [&]() {
        return !out.empty() && out.back().t != Tk::Newline && out.back().t != Tk::Indent && out.back().t != Tk::Dedent;
    };

    while (i < n) {
        if (lineStart && depth == 0) {
            int col = 0;
            size_t j = i;
            while (j < n && (s[j] == ' ' || s[j] == '\t' || s[j] == '\f')) {
                if (s[j] == '\t') col = (col / 8 + 1) * 8;
                else if (s[j] == ' ') ++col;
                else col = 0;
                ++j;
            }
            if (j >= n) {
                i = j;
                break;
            }
            if (s[j] == '\n' || s[j] == '\r' || s[j] == '#') {
                while (j < n && s[j] != '\n') ++j;
                if (j < n) {
                    ++j;
                    ++line;
                }
                i = j;
                continue;
            }
            if (col > indents.back()) {
                indents.push_back(col);
                push(Tk::Indent, "", line);
            } else {
                while (col < indents.back()) {
                    indents.pop_back();
                    push(Tk::Dedent, "", line);
                }
                if (col > indents.back()) indents.push_back(col);  // inconsistent dedent
            }
            i = j;
            lineStart = false;
        }
        unsigned char c = static_cast<unsigned char>(s[i]);
        if (c == '\n') {
            if (depth == 0) {
                if (needNewline()) push(Tk::Newline, "", line);
                lineStart = true;
            }
            ++line;
            ++i;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r' || c == '\f') {
            ++i;
            continue;
        }
        if (c == '#') {
            while (i < n && s[i] != '\n') ++i;
            continue;
        }
        if (c == '\\' && i + 1 < n && (s[i + 1] == '\n' || s[i + 1] == '\r')) {
            ++i;
            if (i < n && s[i] == '\r') ++i;
            if (i < n && s[i] == '\n') {
                ++i;
                ++line;
            }
            continue;
        }
        // Strings, with optional prefix
        size_t qpos = std::string::npos;
        std::string prefix;
        if (c == '\'' || c == '"') {
            qpos = i;
        } else if (idStart(c)) {
            size_t j = i;
            while (j < n && idChar(static_cast<unsigned char>(s[j]))) ++j;
            if (j < n && (s[j] == '\'' || s[j] == '"') && j - i <= 2) {
                std::string p = toLower(s.substr(i, j - i));
                if (std::all_of(p.begin(), p.end(), [](char ch) { return ch == 'r' || ch == 'b' || ch == 'u' || ch == 'f' || ch == 't'; })) {
                    qpos = j;
                    prefix = p;
                }
            }
            if (qpos == std::string::npos) {
                push(Tk::Name, s.substr(i, j - i), line);
                i = j;
                continue;
            }
        }
        if (qpos != std::string::npos) {
            bool raw = prefix.find('r') != std::string::npos;
            bool f = prefix.find('f') != std::string::npos || prefix.find('t') != std::string::npos;
            char q = s[qpos];
            bool triple = qpos + 2 < n && s[qpos + 1] == q && s[qpos + 2] == q;
            size_t k = qpos + (triple ? 3 : 1);
            std::string v;
            int startLine = line;
            while (k < n) {
                char d = s[k];
                if (d == '\\' && k + 1 < n) {
                    char e = s[k + 1];
                    if (raw) {
                        v += d;
                        v += e;
                    } else {
                        switch (e) {
                            case 'n': v += '\n'; break;
                            case 't': v += '\t'; break;
                            case '\\': v += '\\'; break;
                            case '\'': v += '\''; break;
                            case '"': v += '"'; break;
                            case '\n': break;
                            default: v += d; v += e;
                        }
                    }
                    if (e == '\n') ++line;
                    k += 2;
                    continue;
                }
                if (triple) {
                    if (d == q && k + 2 < n && s[k + 1] == q && s[k + 2] == q) {
                        k += 3;
                        break;
                    }
                } else {
                    if (d == q) {
                        ++k;
                        break;
                    }
                    if (d == '\n') break;  // unterminated
                }
                if (d == '\n') ++line;
                v += d;
                ++k;
            }
            i = k;
            push(Tk::String, std::move(v), startLine, f);
            continue;
        }
        if ((c >= '0' && c <= '9') || (c == '.' && i + 1 < n && s[i + 1] >= '0' && s[i + 1] <= '9')) {
            size_t j = i;
            while (j < n) {
                char d = s[j];
                if ((d == 'e' || d == 'E') && j + 1 < n && (s[j + 1] == '+' || s[j + 1] == '-') &&
                    !(j > i + 1 && (s[i + 1] == 'x' || s[i + 1] == 'X'))) {
                    j += 2;
                } else if (idChar(static_cast<unsigned char>(d)) || d == '.') {
                    ++j;
                } else {
                    break;
                }
            }
            push(Tk::Number, s.substr(i, j - i), line);
            i = j;
            continue;
        }
        static const char* ops3[] = {"**=", "//=", ">>=", "<<=", "..."};
        static const char* ops2[] = {"**", "//", ">>", "<<", "<=", ">=", "==", "!=", "->", ":=", "+=", "-=",
                                     "*=", "/=", "%=", "&=", "|=", "^=", "@="};
        bool matched = false;
        for (auto* op : ops3) {
            if (s.compare(i, 3, op) == 0) {
                push(Tk::Op, op, line);
                i += 3;
                matched = true;
                break;
            }
        }
        if (!matched) {
            for (auto* op : ops2) {
                if (s.compare(i, 2, op) == 0) {
                    push(Tk::Op, op, line);
                    i += 2;
                    matched = true;
                    break;
                }
            }
        }
        if (matched) continue;
        if (c == '(' || c == '[' || c == '{') ++depth;
        if (c == ')' || c == ']' || c == '}') depth = std::max(0, depth - 1);
        push(Tk::Op, std::string(1, static_cast<char>(c)), line);
        ++i;
    }
    if (needNewline()) push(Tk::Newline, "", line);
    while (indents.size() > 1) {
        indents.pop_back();
        push(Tk::Dedent, "", line);
    }
    push(Tk::End, "", line);
    return out;
}

// ---------------------------------------------------------------------------
// AST
// ---------------------------------------------------------------------------
struct Expr;
using EP = std::shared_ptr<Expr>;

enum class EK { Name, Attr, Call, Str, Num, Const, List, Tuple, Dict, Set, BinOp, UnOp, BoolOp, Compare, Subscript,
                Starred, Comp, Lambda, IfExp, NamedExpr, Other };

struct Arg {
    std::string name;
    EP value;
    int star = 0;  // 1: *x, 2: **x
};

struct Expr {
    EK k = EK::Other;
    std::string s;  // Name id, Attr name, Str value, operator
    bool fstr = false;
    EP a, b, c;
    std::vector<EP> items;
    std::vector<EP> keys;
    std::vector<Arg> args;
    int line = 0;
};

struct Stmt;
using SP = std::shared_ptr<Stmt>;

enum class SK { Expr, Assign, AugAssign, With, Def, Class, For, Block, Return, Other };

struct Stmt {
    SK k = SK::Other;
    int line = 0;
    std::vector<EP> targets;
    EP value;
    std::string name, op;
    std::vector<EP> decorators;
    std::vector<std::string> params;
    std::string varArgs, varKw;  // names of *args and **kwargs
    std::vector<std::pair<EP, EP>> withItems;
    std::vector<SP> body;
};

struct ParseError {};

EP mk(EK k, int line) {
    auto e = std::make_shared<Expr>();
    e->k = k;
    e->line = line;
    return e;
}

const std::unordered_set<std::string>& hardKeywords() {
    static const std::unordered_set<std::string> s = {"and",    "as",     "assert", "break", "class",  "continue",
                                                      "def",    "del",    "elif",   "else",  "except", "finally",
                                                      "for",    "from",   "global", "if",    "import", "in",
                                                      "is",     "nonlocal", "or",   "pass",  "raise",  "return",
                                                      "try",    "while",  "with"};
    return s;
}

// ---------------------------------------------------------------------------
// Parser
// ---------------------------------------------------------------------------
class Parser {
public:
    explicit Parser(const std::vector<Token>& t) : t_(t) {}

    std::vector<SP> parseModule() {
        std::vector<SP> out;
        parseStatements(out, false);
        return out;
    }

    // One expression, as inside an f-string. Returns nullptr if it cannot be parsed.
    EP parseExpression() {
        try {
            while (peek().t == Tk::Newline || peek().t == Tk::Indent) next();
            EP e = parseTestListStar();
            return e;
        } catch (const ParseError&) {
            return nullptr;
        }
    }

    int errors = 0;

private:
    const std::vector<Token>& t_;
    size_t p_ = 0;

    const Token& peek(size_t k = 0) const { return t_[std::min(p_ + k, t_.size() - 1)]; }
    bool atEnd() const { return peek().t == Tk::End; }
    bool isOp(const char* o, size_t k = 0) const {
        const Token& x = peek(k);
        return x.t == Tk::Op && x.v == o;
    }
    bool isKw(const char* w, size_t k = 0) const {
        const Token& x = peek(k);
        return x.t == Tk::Name && x.v == w;
    }
    const Token& next() {
        const Token& x = t_[p_];
        if (p_ + 1 < t_.size()) ++p_;
        return x;
    }
    void expectOp(const char* o) {
        if (!isOp(o)) throw ParseError{};
        next();
    }
    void expectKw(const char* w) {
        if (!isKw(w)) throw ParseError{};
        next();
    }
    std::string expectName() {
        if (peek().t != Tk::Name) throw ParseError{};
        return next().v;
    }
    bool atLineEnd() const { return peek().t == Tk::Newline || peek().t == Tk::End || isOp(";"); }

    SP mkStmt(SK k) {
        auto s = std::make_shared<Stmt>();
        s->k = k;
        s->line = peek().line;
        return s;
    }

    void parseStatements(std::vector<SP>& out, bool block) {
        while (!atEnd()) {
            if (peek().t == Tk::Dedent) {
                next();
                if (block) return;
                continue;
            }
            if (peek().t == Tk::Newline) {
                next();
                continue;
            }
            if (peek().t == Tk::Indent) {
                next();
                auto b = mkStmt(SK::Block);
                parseStatements(b->body, true);
                out.push_back(b);
                continue;
            }
            size_t start = p_;
            try {
                parseStatement(out);
            } catch (const ParseError&) {
                ++errors;
                recover(out);
            }
            if (p_ == start) next();
        }
    }

    void recover(std::vector<SP>& out) {
        while (!atEnd() && peek().t != Tk::Newline) next();
        if (peek().t == Tk::Newline) next();
        if (peek().t == Tk::Indent) {
            next();
            auto b = mkStmt(SK::Block);
            parseStatements(b->body, true);
            out.push_back(b);
        }
    }

    void parseSuite(std::vector<SP>& body) {
        if (peek().t == Tk::Newline) {
            next();
            if (peek().t != Tk::Indent) throw ParseError{};
            next();
            parseStatements(body, true);
            return;
        }
        parseSimpleLine(body);
    }

    void skipToColon() {
        int depth = 0;
        while (!atEnd()) {
            const Token& x = peek();
            if (x.t == Tk::Newline && depth == 0) throw ParseError{};
            if (x.t == Tk::Op) {
                if (x.v == "(" || x.v == "[" || x.v == "{") ++depth;
                else if (x.v == ")" || x.v == "]" || x.v == "}") --depth;
                else if (x.v == ":" && depth <= 0) {
                    next();
                    return;
                }
            }
            next();
        }
        throw ParseError{};
    }

    bool colonHeaderAhead() const {
        int depth = 0;
        for (size_t k = 0;; ++k) {
            const Token& x = peek(k);
            if (x.t == Tk::End || (x.t == Tk::Newline && depth == 0)) return false;
            if (x.t == Tk::Op) {
                if (x.v == "(" || x.v == "[" || x.v == "{") ++depth;
                else if (x.v == ")" || x.v == "]" || x.v == "}") --depth;
                else if (x.v == ":" && depth == 0) return true;
                else if (x.v == "=" && depth == 0) return false;
            }
            if (k > 400) return false;
        }
    }

    void parseStatement(std::vector<SP>& out) {
        std::vector<EP> decorators;
        while (isOp("@")) {
            next();
            decorators.push_back(parseTest());
            if (peek().t != Tk::Newline) throw ParseError{};
            next();
            while (peek().t == Tk::Newline) next();
        }
        if (isKw("async") && (isKw("def", 1) || isKw("with", 1) || isKw("for", 1))) next();
        if (isKw("def")) {
            out.push_back(parseDef(std::move(decorators)));
            return;
        }
        if (isKw("class")) {
            auto s = mkStmt(SK::Class);
            next();
            s->name = expectName();
            s->decorators = std::move(decorators);
            if (isOp("(")) skipBalanced();
            expectOp(":");
            parseSuite(s->body);
            out.push_back(s);
            return;
        }
        if (!decorators.empty()) throw ParseError{};
        if (isKw("with")) {
            out.push_back(parseWith());
            return;
        }
        if (isKw("for")) {
            out.push_back(parseFor());
            return;
        }
        if (isKw("if") || isKw("elif") || isKw("while") || isKw("except") || isKw("else") || isKw("try") ||
            isKw("finally") ||
            ((isKw("match") || isKw("case")) && !isOp("=", 1) && !isOp(":", 1) && !isOp(".", 1) && colonHeaderAhead())) {
            auto s = mkStmt(SK::Block);
            next();
            skipToColon();
            parseSuite(s->body);
            out.push_back(s);
            return;
        }
        parseSimpleLine(out);
    }

    void parseSimpleLine(std::vector<SP>& out) {
        parseSimple(out);
        while (isOp(";")) {
            next();
            if (peek().t == Tk::Newline || atEnd()) break;
            parseSimple(out);
        }
        if (peek().t == Tk::Newline) {
            next();
        } else if (!atEnd()) {
            throw ParseError{};
        }
    }

    void skipBalanced() {
        // Current token is an opening bracket; skip to after the matching one.
        int depth = 0;
        do {
            const Token& x = next();
            if (x.t == Tk::Op) {
                if (x.v == "(" || x.v == "[" || x.v == "{") ++depth;
                else if (x.v == ")" || x.v == "]" || x.v == "}") --depth;
            }
            if (x.t == Tk::End) throw ParseError{};
        } while (depth > 0);
    }

    // Skips to the closing bracket of the current nesting level (does not consume it).
    void skipUntilClose() {
        int depth = 0;
        while (!atEnd()) {
            const Token& x = peek();
            if (x.t == Tk::Op) {
                if (x.v == "(" || x.v == "[" || x.v == "{") ++depth;
                else if (x.v == ")" || x.v == "]" || x.v == "}") {
                    if (depth == 0) return;
                    --depth;
                }
            }
            next();
        }
        throw ParseError{};
    }

    SP parseDef(std::vector<EP> decorators) {
        auto s = mkStmt(SK::Def);
        next();  // def
        s->name = expectName();
        s->decorators = std::move(decorators);
        expectOp("(");
        int depth = 1;
        bool expectParam = true;
        int stars = 0;
        while (depth > 0) {
            const Token& x = next();
            if (x.t == Tk::End) throw ParseError{};
            if (x.t == Tk::Op) {
                if (x.v == "(" || x.v == "[" || x.v == "{") {
                    ++depth;
                    expectParam = false;
                } else if (x.v == ")" || x.v == "]" || x.v == "}") {
                    --depth;
                } else if (depth == 1 && x.v == ",") {
                    expectParam = true;
                    stars = 0;
                } else if (depth == 1 && (x.v == "*" || x.v == "**" || x.v == "/")) {
                    stars = x.v == "*" ? 1 : x.v == "**" ? 2 : 0;
                } else {
                    expectParam = false;
                }
            } else if (x.t == Tk::Name && depth == 1 && expectParam) {
                if (stars == 1) s->varArgs = x.v;
                else if (stars == 2) s->varKw = x.v;
                else s->params.push_back(x.v);
                expectParam = false;
            } else {
                expectParam = false;
            }
        }
        if (isOp("->")) {
            next();
            parseTest();
        }
        expectOp(":");
        parseSuite(s->body);
        return s;
    }

    SP parseWith() {
        auto s = mkStmt(SK::With);
        next();
        // Parenthesized form: with (A() as a, B() as b):
        if (isOp("(")) {
            size_t save = p_;
            try {
                next();
                parseWithItems(s);
                expectOp(")");
                if (!isOp(":")) throw ParseError{};
            } catch (const ParseError&) {
                p_ = save;
                s->withItems.clear();
                parseWithItems(s);
            }
        } else {
            parseWithItems(s);
        }
        expectOp(":");
        parseSuite(s->body);
        return s;
    }

    void parseWithItems(const SP& s) {
        for (;;) {
            EP ctx = parseTest();
            EP target;
            if (isKw("as")) {
                next();
                target = parseTargetList();
            }
            s->withItems.emplace_back(ctx, target);
            if (isOp(",")) {
                next();
                if (isOp(")")) break;
                continue;
            }
            break;
        }
    }

    SP parseFor() {
        auto s = mkStmt(SK::For);
        next();
        s->targets.push_back(parseTargetList());
        expectKw("in");
        s->value = parseTestListStar();
        expectOp(":");
        parseSuite(s->body);
        return s;
    }

    void parseSimple(std::vector<SP>& out) {
        const Token& x = peek();
        if (x.t == Tk::Name) {
            if (x.v == "pass" || x.v == "break" || x.v == "continue") {
                next();
                return;
            }
            if (x.v == "return") {
                auto s = mkStmt(SK::Return);
                next();
                if (!atLineEnd()) s->value = parseTestListStar();
                out.push_back(s);
                return;
            }
            if (x.v == "import" || x.v == "from" || x.v == "global" || x.v == "nonlocal" || x.v == "del" ||
                x.v == "assert" || x.v == "raise" || (x.v == "type" && peek(1).t == Tk::Name && isOp("=", 2))) {
                while (!atLineEnd()) next();
                return;
            }
        }
        EP e = parseTestListStar();
        if (isOp("=")) {
            auto s = mkStmt(SK::Assign);
            s->targets.push_back(e);
            while (isOp("=")) {
                next();
                EP v = isKw("yield") ? parseYield() : parseTestListStar();
                if (isOp("=")) {
                    s->targets.push_back(v);
                } else {
                    s->value = v;
                }
            }
            out.push_back(s);
            return;
        }
        static const std::unordered_set<std::string> aug = {"+=", "-=", "*=", "/=", "//=", "%=", "**=",
                                                            ">>=", "<<=", "&=", "|=", "^=", "@="};
        if (peek().t == Tk::Op && aug.count(peek().v)) {
            auto s = mkStmt(SK::AugAssign);
            s->op = next().v;
            s->targets.push_back(e);
            s->value = isKw("yield") ? parseYield() : parseTestListStar();
            out.push_back(s);
            return;
        }
        if (isOp(":")) {  // annotated assignment
            next();
            parseTest();
            if (isOp("=")) {
                next();
                auto s = mkStmt(SK::Assign);
                s->targets.push_back(e);
                s->value = parseTestListStar();
                out.push_back(s);
            }
            return;
        }
        auto s = mkStmt(SK::Expr);
        s->value = e;
        out.push_back(s);
    }

    // ---- expressions ----
    bool exprListEnd() const {
        const Token& x = peek();
        if (x.t == Tk::Newline || x.t == Tk::End) return true;
        if (x.t == Tk::Op) {
            static const std::unordered_set<std::string> stops = {"=", ")", "]", "}", ":", ";", "+=", "-=", "*=",
                                                                  "/=", "//=", "%=", "**=", ">>=", "<<=", "&=",
                                                                  "|=", "^=", "@="};
            return stops.count(x.v) != 0;
        }
        if (x.t == Tk::Name && (x.v == "in" || x.v == "for")) return true;
        return false;
    }

    EP parseTestListStar() {
        int line = peek().line;
        EP first = parseTestOrStar();
        if (!isOp(",")) return first;
        auto t = mk(EK::Tuple, line);
        t->items.push_back(first);
        while (isOp(",")) {
            next();
            if (exprListEnd()) break;
            t->items.push_back(parseTestOrStar());
        }
        return t;
    }

    EP parseTestOrStar() {
        if (isOp("*")) {
            int line = peek().line;
            next();
            auto e = mk(EK::Starred, line);
            e->a = parseOrExpr();
            return e;
        }
        return parseTest();
    }

    EP parseTargetList() {
        int line = peek().line;
        auto item = [&]() -> EP {
            if (isOp("*")) {
                next();
                auto e = mk(EK::Starred, line);
                e->a = parseOrExpr();
                return e;
            }
            return parseOrExpr();
        };
        EP first = item();
        if (!isOp(",")) return first;
        auto t = mk(EK::Tuple, line);
        t->items.push_back(first);
        while (isOp(",")) {
            next();
            if (exprListEnd() || isKw("in")) break;
            t->items.push_back(item());
        }
        return t;
    }

    EP parseYield() {
        int line = peek().line;
        next();  // yield
        if (isKw("from")) next();
        auto e = mk(EK::Other, line);
        if (!exprListEnd()) e->a = parseTestListStar();
        return e;
    }

    EP parseTest() {
        int line = peek().line;
        if (isKw("lambda")) {
            next();
            int depth = 0;
            while (!atEnd()) {
                if (isOp("(") || isOp("[") || isOp("{")) ++depth;
                if (isOp(")") || isOp("]") || isOp("}")) --depth;
                if (isOp(":") && depth == 0) break;
                if (peek().t == Tk::Newline) throw ParseError{};
                next();
            }
            expectOp(":");
            auto e = mk(EK::Lambda, line);
            e->a = parseTest();
            return e;
        }
        EP e = parseOrTest();
        if (e->k == EK::Name && isOp(":=")) {
            next();
            auto ne = mk(EK::NamedExpr, line);
            ne->a = e;
            ne->b = parseTest();
            return ne;
        }
        if (isKw("if")) {
            // Only a conditional expression if an "else" follows; inside comprehensions
            // "if" is a filter and is handled by parseCompTail.
            size_t save = p_;
            next();
            EP cond = parseOrTest();
            if (!isKw("else")) {
                p_ = save;
                return e;
            }
            next();
            auto ie = mk(EK::IfExp, line);
            ie->a = e;
            ie->b = cond;
            ie->c = parseTest();
            return ie;
        }
        return e;
    }

    EP parseOrTest() {
        int line = peek().line;
        EP e = parseAndTest();
        if (!isKw("or")) return e;
        auto b = mk(EK::BoolOp, line);
        b->s = "or";
        b->items.push_back(e);
        while (isKw("or")) {
            next();
            b->items.push_back(parseAndTest());
        }
        return b;
    }

    EP parseAndTest() {
        int line = peek().line;
        EP e = parseNotTest();
        if (!isKw("and")) return e;
        auto b = mk(EK::BoolOp, line);
        b->s = "and";
        b->items.push_back(e);
        while (isKw("and")) {
            next();
            b->items.push_back(parseNotTest());
        }
        return b;
    }

    EP parseNotTest() {
        if (isKw("not")) {
            int line = peek().line;
            next();
            auto e = mk(EK::UnOp, line);
            e->s = "not";
            e->a = parseNotTest();
            return e;
        }
        return parseComparison();
    }

    EP parseComparison() {
        int line = peek().line;
        EP e = parseOrExpr();
        for (;;) {
            static const std::unordered_set<std::string> ops = {"<", ">", "==", ">=", "<=", "!="};
            if (peek().t == Tk::Op && ops.count(peek().v)) {
                next();
            } else if (isKw("in")) {
                next();
            } else if (isKw("not") && isKw("in", 1)) {
                next();
                next();
            } else if (isKw("is")) {
                next();
                if (isKw("not")) next();
            } else {
                break;
            }
            auto c = mk(EK::Compare, line);
            c->a = e;
            c->b = parseOrExpr();
            e = c;
        }
        return e;
    }

    EP binLevel(const std::function<EP()>& sub, std::initializer_list<const char*> ops) {
        int line = peek().line;
        EP e = sub();
        for (;;) {
            const char* found = nullptr;
            for (auto* o : ops) {
                if (isOp(o)) {
                    found = o;
                    break;
                }
            }
            if (!found) return e;
            next();
            auto b = mk(EK::BinOp, line);
            b->s = found;
            b->a = e;
            b->b = sub();
            e = b;
        }
    }

    EP parseOrExpr() { return binLevel([this] { return parseXor(); }, {"|"}); }
    EP parseXor() { return binLevel([this] { return parseAnd(); }, {"^"}); }
    EP parseAnd() { return binLevel([this] { return parseShift(); }, {"&"}); }
    EP parseShift() { return binLevel([this] { return parseArith(); }, {">>", "<<"}); }
    EP parseArith() { return binLevel([this] { return parseTerm(); }, {"+", "-"}); }
    EP parseTerm() { return binLevel([this] { return parseFactor(); }, {"*", "/", "//", "%", "@"}); }

    EP parseFactor() {
        if (isOp("+") || isOp("-") || isOp("~")) {
            int line = peek().line;
            auto e = mk(EK::UnOp, line);
            e->s = next().v;
            e->a = parseFactor();
            return e;
        }
        return parsePower();
    }

    EP parsePower() {
        if (isKw("await")) next();
        int line = peek().line;
        EP e = parsePrimary();
        if (isOp("**")) {
            next();
            auto b = mk(EK::BinOp, line);
            b->s = "**";
            b->a = e;
            b->b = parseFactor();
            return b;
        }
        return e;
    }

    EP parsePrimary() {
        EP e = parseAtom();
        for (;;) {
            int line = peek().line;
            if (isOp("(")) {
                auto c = mk(EK::Call, line);
                c->a = e;
                parseArgs(c->args);
                e = c;
            } else if (isOp("[")) {
                next();
                auto sub = mk(EK::Subscript, line);
                sub->a = e;
                EP first;
                if (!isOp(":")) first = parseTest();
                if (isOp(":")) {
                    // Slice: a[start:stop:step]; the step is ignored.
                    next();
                    sub->s = "slice";
                    sub->b = first;
                    if (!isOp("]") && !isOp(":")) sub->c = parseTest();
                    if (isOp(":")) {
                        next();
                        if (!isOp("]")) parseTest();
                    }
                } else {
                    sub->b = first;
                }
                if (!isOp("]")) skipUntilClose();
                expectOp("]");
                e = sub;
            } else if (isOp(".")) {
                next();
                auto a = mk(EK::Attr, line);
                a->a = e;
                a->s = expectName();
                e = a;
            } else {
                return e;
            }
        }
    }

    void parseArgs(std::vector<Arg>& args) {
        expectOp("(");
        while (!isOp(")")) {
            Arg a;
            if (isOp("*") || isOp("**")) {
                a.star = isOp("*") ? 1 : 2;
                next();
                a.value = parseTest();
            } else if (peek().t == Tk::Name && isOp("=", 1)) {
                a.name = next().v;
                next();
                a.value = parseTest();
            } else {
                a.value = parseTest();
                if (isKw("for") || isKw("async")) a.value = parseCompTail(a.value, "gen");
            }
            args.push_back(std::move(a));
            if (isOp(",")) {
                next();
                continue;
            }
            break;
        }
        expectOp(")");
    }

    EP parseCompTail(EP elem, const char* kind) {
        auto c = mk(EK::Comp, elem ? elem->line : peek().line);
        c->s = kind;
        c->a = elem;
        bool first = true;
        while (isKw("for") || isKw("async")) {
            if (isKw("async")) next();
            expectKw("for");
            EP target = parseTargetList();
            expectKw("in");
            EP iter = parseOrTest();
            if (first) {
                c->items.push_back(target);
                c->b = iter;
                first = false;
            }
            while (isKw("if")) {
                next();
                parseOrTest();
            }
        }
        return c;
    }

    EP parseAtom() {
        const Token& x = peek();
        int line = x.line;
        if (x.t == Tk::Name) {
            if (x.v == "None" || x.v == "True" || x.v == "False") {
                next();
                auto e = mk(EK::Const, line);
                e->s = x.v;
                return e;
            }
            if (x.v == "yield") return parseYield();
            if (hardKeywords().count(x.v)) throw ParseError{};
            auto e = mk(EK::Name, line);
            e->s = next().v;
            return e;
        }
        if (x.t == Tk::Number) {
            auto e = mk(EK::Num, line);
            e->s = next().v;
            return e;
        }
        if (x.t == Tk::String) {
            auto e = mk(EK::Str, line);
            while (peek().t == Tk::String) {
                const Token& st = next();
                e->s += st.v;
                e->fstr = e->fstr || st.fstr;
            }
            return e;
        }
        if (x.t != Tk::Op) throw ParseError{};
        if (x.v == "...") {
            next();
            auto e = mk(EK::Const, line);
            e->s = "...";
            return e;
        }
        if (x.v == "(") {
            next();
            if (isOp(")")) {
                next();
                return mk(EK::Tuple, line);
            }
            if (isKw("yield")) {
                EP y = parseYield();
                expectOp(")");
                return y;
            }
            EP first = parseTestOrStar();
            if (isKw("for") || isKw("async")) {
                EP c = parseCompTail(first, "gen");
                expectOp(")");
                return c;
            }
            if (!isOp(",")) {
                expectOp(")");
                return first;
            }
            auto t = mk(EK::Tuple, line);
            t->items.push_back(first);
            while (isOp(",")) {
                next();
                if (isOp(")")) break;
                t->items.push_back(parseTestOrStar());
            }
            expectOp(")");
            return t;
        }
        if (x.v == "[") {
            next();
            auto l = mk(EK::List, line);
            if (isOp("]")) {
                next();
                return l;
            }
            EP first = parseTestOrStar();
            if (isKw("for") || isKw("async")) {
                EP c = parseCompTail(first, "list");
                expectOp("]");
                return c;
            }
            l->items.push_back(first);
            while (isOp(",")) {
                next();
                if (isOp("]")) break;
                l->items.push_back(parseTestOrStar());
            }
            expectOp("]");
            return l;
        }
        if (x.v == "{") {
            next();
            auto d = mk(EK::Dict, line);
            if (isOp("}")) {
                next();
                return d;
            }
            if (isOp("**")) {
                next();
                d->keys.push_back(nullptr);
                d->items.push_back(parseOrExpr());
            } else {
                EP first = parseTestOrStar();
                if (isOp(":")) {
                    next();
                    EP v = parseTest();
                    if (isKw("for") || isKw("async")) {  // dict comprehension
                        skipUntilClose();
                        expectOp("}");
                        return mk(EK::Other, line);
                    }
                    d->keys.push_back(first);
                    d->items.push_back(v);
                } else {
                    auto set = mk(EK::Set, line);
                    if (isKw("for") || isKw("async")) {
                        EP c = parseCompTail(first, "set");
                        expectOp("}");
                        return c;
                    }
                    set->items.push_back(first);
                    while (isOp(",")) {
                        next();
                        if (isOp("}")) break;
                        set->items.push_back(parseTestOrStar());
                    }
                    expectOp("}");
                    return set;
                }
            }
            while (isOp(",")) {
                next();
                if (isOp("}")) break;
                if (isOp("**")) {
                    next();
                    d->keys.push_back(nullptr);
                    d->items.push_back(parseOrExpr());
                    continue;
                }
                EP k = parseTest();
                expectOp(":");
                d->keys.push_back(k);
                d->items.push_back(parseTest());
            }
            expectOp("}");
            return d;
        }
        throw ParseError{};
    }
};

// ---------------------------------------------------------------------------
// Symbolic evaluation
// ---------------------------------------------------------------------------
struct FuncInfo;

struct Value {
    enum K { Unknown, None, Str, Num, Tasks, List, Dict, Dag, TaskFunc, GroupFunc, DagFunc, Func, Partial, Dataset, File };
    K k = Unknown;
    std::string s;              // string, number, dataset uri, operator class (Partial)
    std::vector<PyRef> refs;    // tasks and task groups
    std::vector<Value> items;   // list/tuple items, dict values, partial kwargs
    std::vector<std::string> keys;  // dict keys, partial kwarg names
    std::shared_ptr<FuncInfo> fn;
    int dag = -1;

    static Value str(std::string v) {
        Value x;
        x.k = Str;
        x.s = std::move(v);
        return x;
    }
};

struct FuncInfo {
    std::string name;
    std::string kind;  // task, group, dag, func
    SP def;
    std::string taskId;
    std::string op;
    std::vector<std::string> kwNames;
    std::vector<Value> kwValues;
    bool mapped = false;
};

using Kwargs = std::vector<std::pair<std::string, Value>>;

const Value* kwGet(const Kwargs& kw, const std::string& name) {
    for (auto& p : kw) {
        if (p.first == name) return &p.second;
    }
    return nullptr;
}

std::string dotted(const EP& e) {
    if (!e) return {};
    if (e->k == EK::Name) return e->s;
    if (e->k == EK::Attr) {
        std::string base = dotted(e->a);
        return base.empty() ? std::string() : base + "." + e->s;
    }
    if (e->k == EK::Call) return dotted(e->a);
    return {};
}

std::string lastPart(const std::string& d) {
    size_t p = d.rfind('.');
    return p == std::string::npos ? d : d.substr(p + 1);
}

std::string taskVariant(const std::string& op) {
    std::string l = toLower(op);
    if (l.find("sensor") != std::string::npos) return "sensor";
    if (l.find("empty") != std::string::npos || l.find("dummy") != std::string::npos) return "empty";
    if (l.find("branch") != std::string::npos || l.find("shortcircuit") != std::string::npos ||
        l.find("short_circuit") != std::string::npos)
        return "branch";
    if (l.find("trigger") != std::string::npos) return "trigger";
    static const char* sqlish[] = {"sql",   "postgres", "mysql",  "snowflake", "bigquery", "redshift", "hive",
                                   "trino", "presto",   "mssql",  "oracle",    "athena",   "clickhouse", "vertica",
                                   "teradata", "databricks", "spark", "dbt", "jdbc", "sqlite", "exasol", "duckdb"};
    for (auto* k : sqlish) {
        if (l.find(k) != std::string::npos) return "sql";
    }
    if (l.find("bash") != std::string::npos || l.find("ssh") != std::string::npos) return "bash";
    if (l.find("kubernetes") != std::string::npos || l.find("docker") != std::string::npos ||
        l.find("ecs") != std::string::npos || l.find("container") != std::string::npos)
        return "container";
    if (l.find("python") != std::string::npos || l.find("@task") != std::string::npos ||
        l.find("@op") != std::string::npos || l.find("@asset") != std::string::npos || l.find("virtualenv") != std::string::npos)
        return "python";
    if (l.find("email") != std::string::npos || l.find("slack") != std::string::npos ||
        l.find("telegram") != std::string::npos || l.find("http") != std::string::npos)
        return "notify";
    return "default";
}

// ---- paths (os.path and pathlib on plain strings, '/' separators) ----
std::string normPath(const std::string& p) {
    std::string s = p;
    for (auto& c : s) {
        if (c == '\\') c = '/';
    }
    bool abs = !s.empty() && s[0] == '/';
    std::string drive;
    if (s.size() >= 2 && s[1] == ':') {
        drive = s.substr(0, 2);
        s = s.substr(2);
        abs = !s.empty() && s[0] == '/';
    }
    std::vector<std::string> out;
    for (auto& part : split(s, '/')) {
        if (part.empty() || part == ".") continue;
        if (part == ".." && !out.empty() && out.back() != "..") {
            out.pop_back();
            continue;
        }
        out.push_back(part);
    }
    std::string r = drive + (abs ? "/" : "") + join(out, "/");
    return r.empty() ? std::string(".") : r;
}

std::string pathJoin(const std::vector<std::string>& parts) {
    std::string r;
    for (auto& p : parts) {
        if (p.empty()) continue;
        bool absolute = p[0] == '/' || p[0] == '\\' || (p.size() >= 2 && p[1] == ':');
        if (absolute || r.empty()) r = p;
        else r += (r.back() == '/' || r.back() == '\\' ? "" : "/") + p;
    }
    return normPath(r);
}

std::string pathBase(const std::string& p) {
    std::string n = normPath(p);
    size_t s = n.rfind('/');
    return s == std::string::npos ? n : n.substr(s + 1);
}

std::string pathDir(const std::string& p) {
    std::string n = normPath(p);
    size_t s = n.rfind('/');
    if (s == std::string::npos) return std::string();
    return s == 0 ? std::string("/") : n.substr(0, s);
}

std::string pathSuffix(const std::string& p) {
    std::string b = pathBase(p);
    size_t d = b.rfind('.');
    return d == std::string::npos || d == 0 ? std::string() : b.substr(d);
}

std::string pathStem(const std::string& p) {
    std::string b = pathBase(p);
    return b.substr(0, b.size() - pathSuffix(p).size());
}

class Interp {
public:
    Interp(std::string stem, const PyOptions& opt) : stem_(std::move(stem)), opt_(opt) { scopes_.emplace_back(); }

    PyAnalysis run(const std::vector<SP>& module) {
        if (!opt_.path.empty()) bindName("__file__", Value::str(opt_.path));
        exec(module);
        runProbes();
        finish();
        return std::move(res_);
    }

private:
    PyAnalysis res_;
    std::string stem_;
    const PyOptions& opt_;
    std::vector<std::unordered_map<std::string, Value>> scopes_;
    // While the code a task runs is followed, findings go to this task.
    bool probing_ = false;
    PyRef probe_;
    long probeBudget_ = 3000000;  // for all probes of the file together
    struct Ctx {
        int dag;
        std::string group;
    };
    std::vector<Ctx> ctx_;
    std::vector<Value> returns_;
    int callDepth_ = 0;
    long budget_ = 400000;
    int orphan_ = -1;
    int assetDag_ = -1;
    std::set<std::pair<PyRef, PyRef>> depSet_;
    std::map<std::pair<int, std::string>, size_t> taskIdx_;
    std::set<std::pair<int, std::string>> groupIds_;

    // ---- scope ----
    Value* lookup(const std::string& name) {
        for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it) {
            auto f = it->find(name);
            if (f != it->end()) return &f->second;
        }
        return nullptr;
    }
    void bindName(const std::string& name, const Value& v) { scopes_.back()[name] = v; }

    void bind(const EP& target, const Value& v) {
        if (!target) return;
        if (target->k == EK::Name) {
            bindName(target->s, v);
        } else if (target->k == EK::Tuple || target->k == EK::List) {
            for (size_t i = 0; i < target->items.size(); ++i) {
                const EP& t = target->items[i];
                if (t->k == EK::Starred) {
                    bind(t->a, Value{});
                    continue;
                }
                if (v.k == Value::List && i < v.items.size()) {
                    bind(t, v.items[i]);
                } else {
                    bind(t, Value{});
                }
            }
        }
    }

    // ---- DAG model ----
    int newDag(const std::string& id, const std::string& kind, int line) {
        PyDag d;
        d.id = id.empty() ? stem_ : id;
        d.kind = kind;
        d.line = line;
        res_.dags.push_back(std::move(d));
        return static_cast<int>(res_.dags.size()) - 1;
    }

    int currentDag() {
        for (auto it = ctx_.rbegin(); it != ctx_.rend(); ++it) {
            if (it->dag >= 0) return it->dag;
        }
        if (orphan_ < 0) {
            orphan_ = newDag(stem_, "tasks without a DAG", 0);
            res_.dags[orphan_].synthetic = true;
        }
        return orphan_;
    }

    std::string currentGroup(int dag) const {
        for (auto it = ctx_.rbegin(); it != ctx_.rend(); ++it) {
            if (it->dag == dag) return it->group;
            if (it->dag >= 0) break;
        }
        return {};
    }

    void addDeps(const std::vector<PyRef>& from, const std::vector<PyRef>& to) {
        for (auto& a : from) {
            for (auto& b : to) {
                if (a == b) continue;
                if (depSet_.insert({a, b}).second) res_.deps.push_back(PyDep{a, b});
            }
        }
    }

    static std::vector<PyRef> flatten(const Value& v) {
        std::vector<PyRef> out;
        if (v.k == Value::Tasks) {
            out = v.refs;
        } else if (v.k == Value::List) {
            for (auto& it : v.items) {
                auto sub = flatten(it);
                out.insert(out.end(), sub.begin(), sub.end());
            }
        } else if (v.k == Value::Dict) {
            for (auto& it : v.items) {
                auto sub = flatten(it);
                out.insert(out.end(), sub.begin(), sub.end());
            }
        }
        return out;
    }

    std::string uniqueGroupId(int dag, const std::string& base) {
        std::string id = base;
        for (int n = 1; groupIds_.count({dag, id}) || taskIdx_.count({dag, id}); ++n) {
            id = base + "__" + std::to_string(n);
        }
        return id;
    }

    Value makeGroup(const std::string& groupId, const Kwargs& kw, int line) {
        int dag = -1;
        if (auto* d = kwGet(kw, "dag")) {
            if (d->k == Value::Dag) dag = d->dag;
        }
        std::string parent;
        if (auto* pg = kwGet(kw, "parent_group")) {
            if (pg->k == Value::Tasks && !pg->refs.empty()) {
                dag = pg->refs[0].dag;
                parent = pg->refs[0].id;
            }
        }
        if (dag < 0) dag = currentDag();
        if (parent.empty()) parent = currentGroup(dag);
        std::string full = parent.empty() ? groupId : parent + "." + groupId;
        full = uniqueGroupId(dag, full);
        groupIds_.insert({dag, full});
        PyGroup g;
        g.id = full;
        g.label = groupId;
        g.parent = parent;
        g.line = line;
        res_.dags[dag].groups.push_back(g);
        Value v;
        v.k = Value::Tasks;
        v.refs.push_back(PyRef{dag, full});
        return v;
    }

    bool isGroupRef(const PyRef& r) const { return groupIds_.count({r.dag, r.id}) != 0; }

    static void collectStrings(const Value& v, std::vector<std::string>& out) {
        if (v.k == Value::Str) {
            out.push_back(v.s);
        } else if (v.k == Value::List || v.k == Value::Dict) {
            for (auto& it : v.items) collectStrings(it, out);
        }
    }

    static void collectDatasets(const Value& v, std::vector<std::string>& out) {
        if (v.k == Value::Dataset) {
            out.push_back(v.s);
        } else if (v.k == Value::List || v.k == Value::Dict) {
            for (auto& it : v.items) collectDatasets(it, out);
        }
    }

    static void collectSql(const Value& v, PyTask& t) {
        std::vector<std::string> strs;
        collectStrings(v, strs);
        for (auto& s : strs) {
            std::string tr = trim(s);
            if (tr.empty()) continue;
            if (endsWith(toLower(tr), ".sql") && tr.find('\n') == std::string::npos && tr.find(' ') == std::string::npos) {
                t.sqlFiles.push_back(tr);
            } else {
                t.sqlTexts.push_back(s);
            }
        }
    }

    Value createTask(const std::string& taskId, const std::string& op, const Kwargs& kw,
                     const std::vector<Value>& upstreamValues, bool mapped, int line, bool fromFunction) {
        int dag = -1;
        std::string group;
        if (auto* d = kwGet(kw, "dag")) {
            if (d->k == Value::Dag) dag = d->dag;
        }
        if (auto* tg = kwGet(kw, "task_group")) {
            if (tg->k == Value::Tasks && !tg->refs.empty() && isGroupRef(tg->refs[0])) {
                dag = tg->refs[0].dag;
                group = tg->refs[0].id;
            }
        }
        if (dag < 0) dag = currentDag();
        if (group.empty()) group = currentGroup(dag);
        std::string id = group.empty() ? taskId : group + "." + taskId;
        auto key = std::make_pair(dag, id);
        if (taskIdx_.count(key)) {
            if (!fromFunction) {
                Value v;
                v.k = Value::Tasks;
                v.refs.push_back(PyRef{dag, id});
                std::vector<PyRef> up;
                for (auto& u : upstreamValues) {
                    auto f = flatten(u);
                    up.insert(up.end(), f.begin(), f.end());
                }
                addDeps(up, v.refs);
                return v;
            }
            std::string base = id;
            for (int n = 1; taskIdx_.count({dag, id}); ++n) id = base + "__" + std::to_string(n);
        }
        PyTask t;
        t.id = id;
        t.label = id.substr(group.empty() ? 0 : group.size() + 1);
        t.op = op;
        t.group = group;
        t.variant = taskVariant(op);
        t.mapped = mapped;
        t.line = line;
        static const std::unordered_set<std::string> sqlKeys = {"sql", "query", "hql", "sql_query", "statement",
                                                                "statements", "select_statement", "sql_file", "bql",
                                                                "configuration", "sqls"};
        for (auto& p : kw) {
            if (sqlKeys.count(p.first)) collectSql(p.second, t);
            if (p.first == "doc_md" || p.first == "doc" || p.first == "description") {
                if (p.second.k == Value::Str) t.doc = trim(p.second.s);
            }
            if (p.first == "outlets") collectDatasets(p.second, t.outlets);
            if (p.first == "inlets") collectDatasets(p.second, t.inlets);
            if (p.first == "external_dag_id" && p.second.k == Value::Str) t.externalDag = p.second.s;
            if (p.first == "external_task_id" && p.second.k == Value::Str) t.externalTask = p.second.s;
            if (p.first == "external_task_ids" && p.second.k == Value::List && !p.second.items.empty() &&
                p.second.items[0].k == Value::Str)
                t.externalTask = p.second.items[0].s;
            if (p.first == "trigger_dag_id" && p.second.k == Value::Str) t.triggerDag = p.second.s;
        }
        taskIdx_[{dag, id}] = res_.dags[dag].tasks.size();
        res_.dags[dag].tasks.push_back(std::move(t));
        Value v;
        v.k = Value::Tasks;
        v.refs.push_back(PyRef{dag, id});
        std::vector<PyRef> up;
        for (auto& u : upstreamValues) {
            auto f = flatten(u);
            for (auto& r : f) {
                if (!(r == v.refs[0])) up.push_back(r);
            }
        }
        for (auto& p : kw) {
            if (p.first == "dag" || p.first == "task_group" || p.first == "outlets" || p.first == "inlets") continue;
            auto f = flatten(p.second);
            up.insert(up.end(), f.begin(), f.end());
        }
        addDeps(up, v.refs);
        return v;
    }

    // ---- statements ----
    void exec(const std::vector<SP>& body) {
        for (auto& s : body) {
            if (--budget_ < 0) return;
            execStmt(*s, s);
        }
    }

    void execStmt(const Stmt& s, const SP& self) {
        switch (s.k) {
            case SK::Expr: eval(s.value); break;
            case SK::Assign: {
                Value v = eval(s.value);
                for (auto& t : s.targets) bind(t, v);
                break;
            }
            case SK::AugAssign: {
                Value v = eval(s.value);
                if (!s.targets.empty() && s.targets[0]->k == EK::Name) {
                    Value* cur = lookup(s.targets[0]->s);
                    if (cur && s.op == "+=") {
                        if (cur->k == Value::List && v.k == Value::List) {
                            cur->items.insert(cur->items.end(), v.items.begin(), v.items.end());
                        } else if (cur->k == Value::Str && v.k == Value::Str) {
                            cur->s += v.s;
                        }
                    } else if (cur && (s.op == ">>=" || s.op == "<<=")) {
                        auto a = flatten(*cur), b = flatten(v);
                        if (s.op == ">>=") addDeps(a, b);
                        else addDeps(b, a);
                        *cur = v;
                    }
                }
                break;
            }
            case SK::With: execWith(s); break;
            case SK::Def: execDef(s, self); break;
            case SK::Class: break;
            case SK::For: execFor(s); break;
            case SK::Block: exec(s.body); break;
            case SK::Return: {
                Value v = s.value ? eval(s.value) : Value{};
                if (!returns_.empty() && v.k != Value::Unknown) returns_.back() = v;
                break;
            }
            case SK::Other: break;
        }
    }

    void execWith(const Stmt& s) {
        size_t pushed = 0;
        for (auto& item : s.withItems) {
            Value v = eval(item.first);
            if (v.k == Value::Dag) {
                ctx_.push_back(Ctx{v.dag, {}});
                ++pushed;
            } else if (v.k == Value::Tasks && v.refs.size() == 1 && isGroupRef(v.refs[0])) {
                ctx_.push_back(Ctx{v.refs[0].dag, v.refs[0].id});
                ++pushed;
            }
            if (item.second) bind(item.second, v);
        }
        exec(s.body);
        for (size_t i = 0; i < pushed; ++i) ctx_.pop_back();
    }

    void execFor(const Stmt& s) {
        Value it = eval(s.value);
        EP target = s.targets.empty() ? nullptr : s.targets[0];
        if (it.k == Value::Dict) {  // for key in some_dict
            Value keys;
            keys.k = Value::List;
            for (auto& k : it.keys) keys.items.push_back(Value::str(k));
            it = keys;
        }
        if (it.k == Value::List && !it.items.empty()) {
            size_t n = std::min<size_t>(it.items.size(), 200);
            for (size_t i = 0; i < n && budget_ > 0; ++i) {
                bind(target, it.items[i]);
                exec(s.body);
            }
            return;
        }
        if (it.k == Value::Tasks) {
            bind(target, it);
        } else {
            bind(target, Value{});
        }
        exec(s.body);
    }

    struct DecoInfo {
        std::string kind;  // task, group, dag, asset, op
        std::string op;
        std::string dagKind;
        Kwargs kw;
    };

    DecoInfo decorator(const EP& d) {
        DecoInfo info;
        std::string dn = dotted(d);
        if (d->k == EK::Call) info.kw = evalKwargs(d->args);
        std::string last = lastPart(dn);
        std::vector<std::string> parts = split(dn, '.');
        bool hasTask = std::find(parts.begin(), parts.end(), "task") != parts.end();
        if (last == "task_group") {
            info.kind = "group";
        } else if (hasTask) {
            info.kind = "task";
            auto it = std::find(parts.begin(), parts.end(), "task");
            std::vector<std::string> rest(it, parts.end());
            info.op = "@" + join(rest, ".");
        } else if (last == "dag") {
            info.kind = "dag";
            info.dagKind = "Airflow DAG";
        } else if (last == "flow") {
            info.kind = "dag";
            info.dagKind = "Prefect flow";
        } else if (last == "job" || last == "graph") {
            info.kind = "dag";
            info.dagKind = "Dagster job";
        } else if (last == "op") {
            info.kind = "task";
            info.op = "@op";
        } else if (last == "asset" || last == "multi_asset") {
            info.kind = "asset";
            info.op = "@" + last;
        }
        return info;
    }

    static std::string kwString(const Kwargs& kw, std::initializer_list<const char*> names) {
        for (auto* n : names) {
            if (auto* v = kwGet(kw, n)) {
                if (v->k == Value::Str) return v->s;
            }
        }
        return {};
    }

    void applyDagKwargs(int dag, const Kwargs& kw) {
        PyDag& d = res_.dags[dag];
        for (auto& p : kw) {
            const Value& v = p.second;
            if (p.first == "schedule" || p.first == "schedule_interval") {
                if (v.k == Value::Str) d.schedule = v.s;
                else if (v.k == Value::None) d.schedule = "None";
                collectDatasets(v, d.scheduleDatasets);
                if (v.k == Value::Dataset) d.scheduleDatasets.push_back(v.s);
            } else if (p.first == "timetable") {
                d.schedule = "timetable";
            } else if (p.first == "description" && v.k == Value::Str) {
                d.description = v.s;
            } else if (p.first == "tags") {
                collectStrings(v, d.tags);
            } else if (p.first == "template_searchpath") {
                collectStrings(v, d.templateSearchPath);
            }
        }
    }

    void execDef(const Stmt& s, const SP& self) {
        auto fi = std::make_shared<FuncInfo>();
        fi->name = s.name;
        fi->def = self;
        fi->kind = "func";
        DecoInfo deco;
        for (auto& d : s.decorators) {
            DecoInfo di = decorator(d);
            if (!di.kind.empty()) {
                deco = di;
                break;
            }
        }
        Value v;
        if (deco.kind == "task") {
            fi->kind = "task";
            fi->op = deco.op;
            fi->taskId = kwString(deco.kw, {"task_id", "name"});
            if (fi->taskId.empty()) fi->taskId = s.name;
            for (auto& p : deco.kw) {
                fi->kwNames.push_back(p.first);
                fi->kwValues.push_back(p.second);
            }
            v.k = Value::TaskFunc;
            v.fn = fi;
        } else if (deco.kind == "group") {
            fi->kind = "group";
            fi->taskId = kwString(deco.kw, {"group_id"});
            if (fi->taskId.empty()) fi->taskId = s.name;
            v.k = Value::GroupFunc;
            v.fn = fi;
        } else if (deco.kind == "dag") {
            std::string id = kwString(deco.kw, {"dag_id", "name"});
            if (id.empty()) id = s.name;
            int dag = newDag(id, deco.dagKind, s.line);
            applyDagKwargs(dag, deco.kw);
            ctx_.push_back(Ctx{dag, {}});
            callFunction(*fi, {}, {});
            ctx_.pop_back();
            v.k = Value::DagFunc;
            v.dag = dag;
            v.fn = fi;
        } else if (deco.kind == "asset") {
            if (assetDag_ < 0) {
                assetDag_ = newDag(toLower(stem_).find("asset") != std::string::npos ? stem_ : stem_ + " assets", "Assets", s.line);
            }
            std::string name = kwString(deco.kw, {"name", "key"});
            if (name.empty()) name = s.name;
            ctx_.push_back(Ctx{assetDag_, {}});
            Kwargs kw;
            Value t = createTask(name, deco.op, kw, {}, false, s.line, false);
            ctx_.pop_back();
            probeTask(t, *fi, {}, {});
            for (auto& p : s.params) {
                if (p == "context" || p == "self" || p == "config" || p == "cls") continue;
                res_.assetDeps.emplace_back(t.refs[0], p);
            }
            if (auto* deps = kwGet(deco.kw, "deps")) {
                addDeps(flatten(*deps), t.refs);
                std::vector<std::string> names;
                collectStrings(*deps, names);
                for (auto& n : names) res_.assetDeps.emplace_back(t.refs[0], n);
            }
            if (auto* sched = kwGet(deco.kw, "schedule")) {
                addDeps(flatten(*sched), t.refs);
            }
            v = t;
        } else {
            v.k = Value::Func;
            v.fn = fi;
        }
        bindName(s.name, v);
    }

    Value callFunction(const FuncInfo& fi, const std::vector<Value>& args, const Kwargs& kw) {
        if (callDepth_ > 8 || !fi.def) return Value{};
        ++callDepth_;
        scopes_.emplace_back();
        const auto& params = fi.def->params;
        for (size_t i = 0; i < params.size(); ++i) {
            Value v;
            if (i < args.size()) v = args[i];
            if (auto* k = kwGet(kw, params[i])) v = *k;
            bindName(params[i], v);
        }
        if (!fi.def->varArgs.empty()) {
            Value rest;
            rest.k = Value::List;
            for (size_t i = params.size(); i < args.size(); ++i) rest.items.push_back(args[i]);
            bindName(fi.def->varArgs, rest);
        }
        if (!fi.def->varKw.empty()) {
            Value extra;
            extra.k = Value::Dict;
            for (auto& p : kw) {
                if (std::find(params.begin(), params.end(), p.first) != params.end()) continue;
                extra.keys.push_back(p.first);
                extra.items.push_back(p.second);
            }
            bindName(fi.def->varKw, extra);
        }
        returns_.emplace_back();
        exec(fi.def->body);
        Value r = returns_.back();
        returns_.pop_back();
        scopes_.pop_back();
        --callDepth_;
        return r;
    }

    // ---- expressions ----
    // Text of a value inside an f-string or str.format(); false if it is not known.
    static bool valueText(const Value& v, std::string& out) {
        if (v.k == Value::Str || v.k == Value::Num) {
            out = v.s;
            return true;
        }
        return false;
    }

    // Evaluates the text of one f-string field, such as "dag.dag_id" or "basename(__file__)[:-3]".
    bool evalFieldText(const std::string& expr, std::string& out) {
        if (expr.empty()) return false;
        std::vector<Token> toks = tokenize(expr);
        Parser p(toks);
        EP e = p.parseExpression();
        if (!e) return false;
        return valueText(eval(e), out);
    }

    std::string fstring(const std::string& s) {
        std::string out;
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] == '{' && i + 1 < s.size() && s[i + 1] == '{') {
                out += '{';
                ++i;
                continue;
            }
            if (s[i] == '}' && i + 1 < s.size() && s[i + 1] == '}') {
                out += '}';
                ++i;
                continue;
            }
            if (s[i] != '{') {
                out += s[i];
                continue;
            }
            // Find the end of the field and where the expression ends (before !conv or :spec),
            // skipping brackets and quotes inside the expression.
            int depth = 0;
            char quote = 0;
            size_t exprEnd = std::string::npos, e = i + 1;
            for (; e < s.size(); ++e) {
                char c = s[e];
                if (quote) {
                    if (c == quote) quote = 0;
                    continue;
                }
                if (c == '\'' || c == '"') quote = c;
                else if (c == '(' || c == '[' || c == '{') ++depth;
                else if (c == ')' || c == ']') --depth;
                else if (c == '}') {
                    if (depth == 0) break;
                    --depth;
                } else if (depth == 0 && exprEnd == std::string::npos &&
                           ((c == '!' && e + 1 < s.size() && s[e + 1] != '=') || c == ':')) {
                    exprEnd = e;
                }
            }
            if (e >= s.size()) {
                out += s.substr(i);
                break;
            }
            std::string field = s.substr(i + 1, e - i - 1);
            std::string expr = trim(field.substr(0, exprEnd == std::string::npos ? std::string::npos : exprEnd - i - 1));
            if (endsWith(expr, "=")) expr = trim(expr.substr(0, expr.size() - 1));  // f"{x=}"
            std::string text;
            if (evalFieldText(expr, text)) out += text;
            else out += isDottedName(expr) ? "{" + expr + "}" : std::string("{...}");
            i = e;
        }
        return out;
    }

    static bool isDottedName(const std::string& s) {
        if (s.empty()) return false;
        for (char c : s) {
            if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.' || static_cast<unsigned char>(c) >= 0x80))
                return false;
        }
        return !std::isdigit(static_cast<unsigned char>(s[0]));
    }

    // str.format(): "{}", "{0}", "{name}" with known values; other fields stay as they are.
    static std::string formatText(const std::string& f, const std::vector<Value>& pos, const Kwargs& kw) {
        std::string out;
        size_t auto_ = 0;
        for (size_t i = 0; i < f.size(); ++i) {
            if (f[i] == '{' && i + 1 < f.size() && f[i + 1] == '{') {
                out += '{';
                ++i;
                continue;
            }
            if (f[i] == '}' && i + 1 < f.size() && f[i + 1] == '}') {
                out += '}';
                ++i;
                continue;
            }
            if (f[i] != '{') {
                out += f[i];
                continue;
            }
            size_t e = f.find('}', i);
            if (e == std::string::npos) {
                out += f.substr(i);
                break;
            }
            std::string field = f.substr(i + 1, e - i - 1);
            std::string name = field.substr(0, field.find_first_of("!:"));
            const Value* v = nullptr;
            if (name.empty()) {
                if (auto_ < pos.size()) v = &pos[auto_];
                ++auto_;
            } else if (std::isdigit(static_cast<unsigned char>(name[0]))) {
                size_t n = std::strtoul(name.c_str(), nullptr, 10);
                if (n < pos.size()) v = &pos[n];
            } else {
                v = kwGet(kw, name);
            }
            std::string text;
            out += v && valueText(*v, text) ? text : "{" + field + "}";
            i = e;
        }
        return out;
    }

    Value evalDottedName(const std::string& name) {
        std::vector<std::string> parts = split(name, '.');
        Value* v = lookup(parts[0]);
        if (!v) return Value{};
        Value cur = *v;
        for (size_t i = 1; i < parts.size(); ++i) {
            if (cur.k == Value::Dict) {
                auto it = std::find(cur.keys.begin(), cur.keys.end(), parts[i]);
                if (it == cur.keys.end()) return Value{};
                cur = cur.items[static_cast<size_t>(it - cur.keys.begin())];
            } else {
                return Value{};
            }
        }
        return cur;
    }

    Kwargs evalKwargs(const std::vector<Arg>& args) {
        Kwargs kw;
        for (auto& a : args) {
            if (a.name.empty()) {
                if (a.star == 2) {
                    Value d = eval(a.value);
                    if (d.k == Value::Dict) {
                        for (size_t i = 0; i < d.keys.size(); ++i) kw.emplace_back(d.keys[i], d.items[i]);
                    }
                }
                continue;
            }
            kw.emplace_back(a.name, eval(a.value));
        }
        return kw;
    }

    void evalArgs(const std::vector<Arg>& args, std::vector<Value>& pos, Kwargs& kw) {
        for (auto& a : args) {
            if (!a.name.empty()) {
                kw.emplace_back(a.name, eval(a.value));
            } else if (a.star == 1) {
                Value v = eval(a.value);
                if (v.k == Value::List) {
                    for (auto& it : v.items) pos.push_back(it);
                } else {
                    pos.push_back(v);
                }
            } else if (a.star == 2) {
                Value d = eval(a.value);
                if (d.k == Value::Dict) {
                    for (size_t i = 0; i < d.keys.size(); ++i) kw.emplace_back(d.keys[i], d.items[i]);
                }
            } else {
                pos.push_back(eval(a.value));
            }
        }
    }

    Value eval(const EP& e) {
        if (!e || --budget_ < 0) return Value{};
        switch (e->k) {
            case EK::Name: {
                Value* v = lookup(e->s);
                if (v) return *v;
                Value u;
                u.s = e->s;
                return u;
            }
            case EK::Str: return Value::str(e->fstr ? fstring(e->s) : e->s);
            case EK::Num: {
                Value v;
                v.k = Value::Num;
                v.s = e->s;
                return v;
            }
            case EK::Const: {
                Value v;
                if (e->s == "None") v.k = Value::None;
                return v;
            }
            case EK::List:
            case EK::Tuple:
            case EK::Set: {
                Value v;
                v.k = Value::List;
                for (auto& it : e->items) {
                    if (it->k == EK::Starred) {
                        Value inner = eval(it->a);
                        if (inner.k == Value::List) {
                            v.items.insert(v.items.end(), inner.items.begin(), inner.items.end());
                        } else {
                            v.items.push_back(inner);
                        }
                    } else {
                        v.items.push_back(eval(it));
                    }
                }
                return v;
            }
            case EK::Dict: {
                Value v;
                v.k = Value::Dict;
                for (size_t i = 0; i < e->items.size(); ++i) {
                    if (!e->keys[i]) {
                        Value inner = eval(e->items[i]);
                        if (inner.k == Value::Dict) {
                            v.keys.insert(v.keys.end(), inner.keys.begin(), inner.keys.end());
                            v.items.insert(v.items.end(), inner.items.begin(), inner.items.end());
                        }
                        continue;
                    }
                    Value k = eval(e->keys[i]);
                    v.keys.push_back(k.k == Value::Str || k.k == Value::Num ? k.s : std::string("?"));
                    v.items.push_back(eval(e->items[i]));
                }
                return v;
            }
            case EK::BinOp: return evalBinOp(*e);
            case EK::UnOp: {
                Value v = eval(e->a);
                if (e->s == "-" && v.k == Value::Num && !v.s.empty()) {
                    v.s = v.s[0] == '-' ? v.s.substr(1) : "-" + v.s;
                    return v;
                }
                return Value{};
            }
            case EK::BoolOp: {
                Value last;
                for (auto& it : e->items) {
                    Value v = eval(it);
                    if (v.k != Value::Unknown && v.k != Value::None && last.k == Value::Unknown) last = v;
                }
                return last;
            }
            case EK::Compare: eval(e->a); eval(e->b); return Value{};
            case EK::IfExp: {
                Value a = eval(e->a);
                eval(e->b);
                Value c = eval(e->c);
                return a.k != Value::Unknown ? a : c;
            }
            case EK::NamedExpr: {
                Value v = eval(e->b);
                bind(e->a, v);
                return v;
            }
            case EK::Attr: {
                Value base = eval(e->a);
                if (base.k == Value::Tasks && (e->s == "output" || e->s == "outputs")) return base;
                if (base.k == Value::Dag && base.dag >= 0) {
                    const PyDag& d = res_.dags[static_cast<size_t>(base.dag)];
                    if (e->s == "dag_id") return Value::str(d.id);
                    if (e->s == "description" && !d.description.empty()) return Value::str(d.description);
                }
                if (base.k == Value::Str) {  // pathlib.Path attributes on a path string
                    if (e->s == "name") return Value::str(pathBase(base.s));
                    if (e->s == "stem") return Value::str(pathStem(base.s));
                    if (e->s == "suffix") return Value::str(pathSuffix(base.s));
                    if (e->s == "parent") return Value::str(pathDir(base.s));
                }
                if (base.k == Value::Dict) {
                    auto it = std::find(base.keys.begin(), base.keys.end(), e->s);
                    if (it != base.keys.end()) return base.items[static_cast<size_t>(it - base.keys.begin())];
                }
                Value u;
                u.s = dotted(e);
                return u;
            }
            case EK::Subscript: {
                Value base = eval(e->a);
                if (e->s == "slice") return slice(base, e->b, e->c);
                Value idx = eval(e->b);
                if (base.k == Value::Str && idx.k == Value::Num) {
                    long n = std::strtol(idx.s.c_str(), nullptr, 10);
                    if (n < 0) n += static_cast<long>(base.s.size());
                    if (n >= 0 && static_cast<size_t>(n) < base.s.size()) return Value::str(base.s.substr(static_cast<size_t>(n), 1));
                    return Value{};
                }
                if (base.k == Value::List && idx.k == Value::Num) {
                    long n = std::strtol(idx.s.c_str(), nullptr, 10);
                    if (n < 0) n += static_cast<long>(base.items.size());
                    if (n >= 0 && static_cast<size_t>(n) < base.items.size()) return base.items[static_cast<size_t>(n)];
                    return Value{};
                }
                if (base.k == Value::Dict && (idx.k == Value::Str || idx.k == Value::Num)) {
                    auto it = std::find(base.keys.begin(), base.keys.end(), idx.s);
                    if (it != base.keys.end()) return base.items[static_cast<size_t>(it - base.keys.begin())];
                    return Value{};
                }
                if (base.k == Value::Tasks) return base;  // XComArg["key"]
                return Value{};
            }
            case EK::Starred: return eval(e->a);
            case EK::Comp: return evalComp(*e);
            case EK::Call: return evalCall(*e);
            case EK::Lambda:
            case EK::Other:
                if (e->a) eval(e->a);
                return Value{};
        }
        return Value{};
    }

    // s[a:b] for strings and lists.
    Value slice(const Value& base, const EP& from, const EP& to) {
        if (base.k != Value::Str && base.k != Value::List) return Value{};
        const long n = static_cast<long>(base.k == Value::Str ? base.s.size() : base.items.size());
        auto bound = [&](const EP& x, long def, long& out) {
            if (!x) {
                out = def;
                return true;
            }
            Value v = eval(x);
            if (v.k == Value::None) {
                out = def;
                return true;
            }
            if (v.k != Value::Num) return false;
            long b = std::strtol(v.s.c_str(), nullptr, 10);
            if (b < 0) b += n;
            out = std::clamp(b, 0L, n);
            return true;
        };
        long a = 0, b = n;
        if (!bound(from, 0, a) || !bound(to, n, b)) return Value{};
        if (b < a) b = a;
        if (base.k == Value::Str) return Value::str(base.s.substr(static_cast<size_t>(a), static_cast<size_t>(b - a)));
        Value out;
        out.k = Value::List;
        out.items.assign(base.items.begin() + a, base.items.begin() + b);
        return out;
    }

    Value evalBinOp(const Expr& e) {
        Value l = eval(e.a);
        Value r = eval(e.b);
        if (e.s == ">>" || e.s == "<<") {
            auto lr = flatten(l), rr = flatten(r);
            if (!lr.empty() && !rr.empty()) {
                if (e.s == ">>") addDeps(lr, rr);
                else addDeps(rr, lr);
                return r;
            }
            return Value{};
        }
        if (e.s == "+") {
            if (l.k == Value::Str && r.k == Value::Str) return Value::str(l.s + r.s);
            if (l.k == Value::List && r.k == Value::List) {
                Value v = l;
                v.items.insert(v.items.end(), r.items.begin(), r.items.end());
                return v;
            }
        }
        if (e.s == "%" && l.k == Value::Str) return percentFormat(l, r);
        if (e.s == "/" && l.k == Value::Str && r.k == Value::Str) return Value::str(pathJoin({l.s, r.s}));  // Path / "x"
        if (e.s == "|" && l.k == Value::Dict && r.k == Value::Dict) {
            Value v = l;
            v.keys.insert(v.keys.end(), r.keys.begin(), r.keys.end());
            v.items.insert(v.items.end(), r.items.begin(), r.items.end());
            return v;
        }
        return Value{};
    }

    // "load_%s" % name, "%s_%d" % (a, b), "%(name)s" % {"name": x}. Keeps the format
    // string as it is when an argument is not known.
    static Value percentFormat(const Value& fmt, const Value& args) {
        auto text = [](const Value& v, std::string& out) {
            if (v.k != Value::Str && v.k != Value::Num) return false;
            out += v.s;
            return true;
        };
        const std::string& f = fmt.s;
        std::string out;
        size_t next = 0;
        for (size_t i = 0; i < f.size(); ++i) {
            if (f[i] != '%') {
                out += f[i];
                continue;
            }
            if (i + 1 < f.size() && f[i + 1] == '%') {
                out += '%';
                ++i;
                continue;
            }
            size_t j = i + 1;
            const Value* arg = nullptr;
            if (j < f.size() && f[j] == '(') {
                size_t close = f.find(')', j);
                if (close == std::string::npos || args.k != Value::Dict) return fmt;
                std::string key = f.substr(j + 1, close - j - 1);
                for (size_t k = 0; k < args.keys.size() && k < args.items.size(); ++k)
                    if (args.keys[k] == key) arg = &args.items[k];
                j = close + 1;
            } else if (args.k == Value::List) {
                if (next < args.items.size()) arg = &args.items[next++];
            } else if (next++ == 0) {
                arg = &args;
            }
            size_t flags = j;
            while (j < f.size() && std::strchr("-+ #0123456789.", f[j])) ++j;
            if (j >= f.size() || !arg) return fmt;
            std::string piece;
            if (!text(*arg, piece)) return fmt;
            // %05d and the like: pad numbers with zeros.
            if (f[flags] == '0' && (f[j] == 'd' || f[j] == 'i')) {
                size_t width = std::strtoul(f.c_str() + flags, nullptr, 10);
                if (piece.size() < width) piece.insert(0, width - piece.size(), '0');
            }
            out += piece;
            i = j;  // skips the conversion letter (s, d, i, r, f...)
        }
        return Value::str(out);
    }

    Value evalComp(const Expr& e) {
        Value it = eval(e.b);
        EP target = e.items.empty() ? nullptr : e.items[0];
        Value out;
        out.k = Value::List;
        scopes_.emplace_back();
        if (it.k == Value::List && !it.items.empty()) {
            size_t n = std::min<size_t>(it.items.size(), 200);
            for (size_t i = 0; i < n && budget_ > 0; ++i) {
                bind(target, it.items[i]);
                out.items.push_back(eval(e.a));
            }
        } else {
            bind(target, it.k == Value::Tasks ? it : Value{});
            out.items.push_back(eval(e.a));
        }
        scopes_.pop_back();
        return out;
    }

    void chain(const std::vector<Value>& args, bool linear) {
        for (size_t i = 0; i + 1 < args.size(); ++i) {
            const Value& x = args[i];
            const Value& y = args[i + 1];
            if (!linear && x.k == Value::List && y.k == Value::List && x.items.size() == y.items.size()) {
                for (size_t k = 0; k < x.items.size(); ++k) addDeps(flatten(x.items[k]), flatten(y.items[k]));
            } else {
                addDeps(flatten(x), flatten(y));
            }
        }
    }

    Value datasetValue(const std::vector<Value>& pos, const Kwargs& kw) {
        Value v;
        v.k = Value::Dataset;
        if (!pos.empty() && pos[0].k == Value::Str) v.s = pos[0].s;
        if (v.s.empty()) v.s = kwString(kw, {"uri", "name"});
        if (v.s.empty()) v.s = "dataset";
        return v;
    }

    Value callTaskFunc(const FuncInfo& fi, const std::vector<Value>& pos, const Kwargs& kw, bool mapped, int line) {
        Kwargs all;
        for (size_t i = 0; i < fi.kwNames.size(); ++i) all.emplace_back(fi.kwNames[i], fi.kwValues[i]);
        for (auto& p : kw) all.push_back(p);
        // TaskFlow arguments are data dependencies; dag/task_group come from the decorator.
        std::vector<Value> upstream = pos;
        Value t = createTask(fi.taskId, fi.op, all, upstream, mapped || fi.mapped, line, true);
        probeTask(t, fi, pos, kw);
        return t;
    }

    Value evalCall(const Expr& e) {
        const EP& func = e.a;
        std::string dn = dotted(func);
        std::string last = lastPart(dn);
        int line = e.line;

        // Method calls on evaluated objects.
        if (func->k == EK::Attr) {
            const std::string& m = func->s;
            if (m == "set_downstream" || m == "set_upstream") {
                Value obj = eval(func->a);
                std::vector<Value> pos;
                Kwargs kw;
                evalArgs(e.args, pos, kw);
                std::vector<PyRef> others;
                for (auto& p : pos) {
                    auto f = flatten(p);
                    others.insert(others.end(), f.begin(), f.end());
                }
                if (m == "set_downstream") addDeps(flatten(obj), others);
                else addDeps(others, flatten(obj));
                return Value{};
            }
            if (m == "append" || m == "extend" || m == "add" || m == "insert") {
                std::vector<Value> pos;
                Kwargs kw;
                evalArgs(e.args, pos, kw);
                if (func->a->k == EK::Name) {
                    Value* target = lookup(func->a->s);
                    if (target && target->k == Value::List && !pos.empty()) {
                        const Value& item = pos.back();
                        if (m == "extend" && item.k == Value::List) {
                            target->items.insert(target->items.end(), item.items.begin(), item.items.end());
                        } else {
                            target->items.push_back(item);
                        }
                    }
                }
                return Value{};
            }
            if (m == "items" || m == "keys" || m == "values") {
                Value obj = eval(func->a);
                Value out;
                out.k = Value::List;
                if (obj.k == Value::Dict) {
                    for (size_t i = 0; i < obj.keys.size(); ++i) {
                        if (m == "keys") {
                            out.items.push_back(Value::str(obj.keys[i]));
                        } else if (m == "values") {
                            out.items.push_back(obj.items[i]);
                        } else {
                            Value pair;
                            pair.k = Value::List;
                            pair.items.push_back(Value::str(obj.keys[i]));
                            pair.items.push_back(obj.items[i]);
                            out.items.push_back(pair);
                        }
                    }
                    return out;
                }
                return Value{};
            }
            if (stringMethods().count(m)) {
                Value obj = eval(func->a);
                std::vector<Value> pos;
                Kwargs kw;
                evalArgs(e.args, pos, kw);
                bool handled = false;
                Value r = callMethod(obj, m, dotted(func->a), pos, kw, handled);
                if (handled) return r;
                noteCall(dn, pos, kw);
                return Value{};
            }
            if (m == "override" || m == "partial" || m == "expand" || m == "expand_kwargs" || m == "map" ||
                m == "submit" || m == "configure" || m == "with_options" || m == "alias") {
                Value base = eval(func->a);
                std::vector<Value> pos;
                Kwargs kw;
                evalArgs(e.args, pos, kw);
                if (probing_ && (base.k == Value::TaskFunc || base.k == Value::GroupFunc)) return Value{};
                if (base.k == Value::TaskFunc || base.k == Value::GroupFunc) {
                    if (m == "submit") return callTaskFunc(*base.fn, pos, kw, false, line);
                    if (m == "expand" || m == "expand_kwargs" || m == "map") {
                        if (base.k == Value::GroupFunc) return callGroupFunc(*base.fn, pos, kw, line);
                        return callTaskFunc(*base.fn, pos, kw, true, line);
                    }
                    auto clone = std::make_shared<FuncInfo>(*base.fn);
                    std::string newId = kwString(kw, {"task_id", "group_id", "name"});
                    if (!newId.empty()) clone->taskId = newId;
                    if (m == "alias" && !pos.empty() && pos[0].k == Value::Str) clone->taskId = pos[0].s;
                    for (auto& p : kw) {
                        clone->kwNames.push_back(p.first);
                        clone->kwValues.push_back(p.second);
                    }
                    if (m == "partial") clone->mapped = true;
                    Value v = base;
                    v.fn = clone;
                    return v;
                }
                if (m == "partial") {
                    Value p;
                    p.k = Value::Partial;
                    p.s = lastPart(dotted(func->a));
                    for (auto& kv : kw) {
                        p.keys.push_back(kv.first);
                        p.items.push_back(kv.second);
                    }
                    return p;
                }
                if (base.k == Value::Partial && (m == "expand" || m == "expand_kwargs")) {
                    Kwargs all;
                    for (size_t i = 0; i < base.keys.size(); ++i) all.emplace_back(base.keys[i], base.items[i]);
                    for (auto& p : kw) all.push_back(p);
                    std::string id = kwString(all, {"task_id"});
                    if (id.empty()) return Value{};
                    return createTask(id, base.s, all, pos, true, line, false);
                }
                return base;
            }
        }

        // Evaluate the callee if it is a known name.
        Value callee;
        if (func->k == EK::Name) {
            if (Value* v = lookup(func->s)) callee = *v;
        } else if (func->k != EK::Attr) {
            callee = eval(func);
        }

        std::vector<Value> pos;
        Kwargs kw;

        if (callee.k == Value::GroupFunc) {
            evalArgs(e.args, pos, kw);
            if (probing_) return Value{};
            return callGroupFunc(*callee.fn, pos, kw, line);
        }

        evalArgs(e.args, pos, kw);

        switch (callee.k) {
            case Value::TaskFunc:
                if (probing_) return Value{};
                return callTaskFunc(*callee.fn, pos, kw, false, line);
            case Value::DagFunc: {
                Value v;
                v.k = Value::Dag;
                v.dag = callee.dag;
                return v;
            }
            case Value::Func: return callFunction(*callee.fn, pos, kw);
            default: break;
        }
        noteCall(dn, pos, kw);
        {
            bool handled = false;
            Value r = callBuiltin(last, dn, pos, kw, handled);
            if (handled) return r;
        }
        if (probing_ && (last == "DAG" || last == "Flow" || last == "TaskGroup" || last == "chain" ||
                         last == "chain_linear" || last == "cross_downstream" || kwGet(kw, "task_id")))
            return Value{};

        if (last == "chain" || last == "chain_linear") {
            chain(pos, last == "chain_linear");
            return Value{};
        }
        if (last == "cross_downstream" && pos.size() >= 2) {
            addDeps(flatten(pos[0]), flatten(pos[1]));
            return Value{};
        }
        if (last == "DAG" || last == "Flow") {
            std::string id = kwString(kw, {"dag_id", "name"});
            if (id.empty() && !pos.empty() && pos[0].k == Value::Str) id = pos[0].s;
            int dag = newDag(id, last == "Flow" ? "Prefect flow" : "Airflow DAG", line);
            applyDagKwargs(dag, kw);
            Value v;
            v.k = Value::Dag;
            v.dag = dag;
            return v;
        }
        if (last == "TaskGroup") {
            std::string id = kwString(kw, {"group_id"});
            if (id.empty() && !pos.empty() && pos[0].k == Value::Str) id = pos[0].s;
            if (id.empty()) id = "group";
            return makeGroup(id, kw, line);
        }
        if (last == "Dataset" || last == "Asset" || last == "AssetAlias" || last == "DatasetAlias") {
            return datasetValue(pos, kw);
        }
        if (last == "range") {
            Value out;
            out.k = Value::List;
            long a = 0, b = 0;
            if (pos.size() == 1 && pos[0].k == Value::Num) b = std::strtol(pos[0].s.c_str(), nullptr, 10);
            if (pos.size() >= 2 && pos[0].k == Value::Num && pos[1].k == Value::Num) {
                a = std::strtol(pos[0].s.c_str(), nullptr, 10);
                b = std::strtol(pos[1].s.c_str(), nullptr, 10);
            }
            for (long i = a; i < b && out.items.size() < 200; ++i) {
                Value n;
                n.k = Value::Num;
                n.s = std::to_string(i);
                out.items.push_back(n);
            }
            return out.items.empty() ? Value{} : out;
        }
        if (last == "enumerate" && !pos.empty() && pos[0].k == Value::List) {
            Value out;
            out.k = Value::List;
            for (size_t i = 0; i < pos[0].items.size(); ++i) {
                Value pair;
                pair.k = Value::List;
                Value n;
                n.k = Value::Num;
                n.s = std::to_string(i);
                pair.items.push_back(n);
                pair.items.push_back(pos[0].items[i]);
                out.items.push_back(pair);
            }
            return out;
        }
        if (last == "zip" && !pos.empty()) {
            Value out;
            out.k = Value::List;
            size_t n = SIZE_MAX;
            for (auto& p : pos) n = p.k == Value::List ? std::min(n, p.items.size()) : 0;
            for (size_t i = 0; i < n && i < 200; ++i) {
                Value tup;
                tup.k = Value::List;
                for (auto& p : pos) tup.items.push_back(p.items[i]);
                out.items.push_back(tup);
            }
            return out;
        }
        if ((last == "list" || last == "tuple" || last == "sorted" || last == "reversed") && pos.size() == 1) {
            return pos[0];
        }
        if (last == "dict") {
            Value d;
            d.k = Value::Dict;
            for (auto& p : kw) {
                d.keys.push_back(p.first);
                d.items.push_back(p.second);
            }
            return d;
        }
        if (last == "str" && pos.size() == 1 && (pos[0].k == Value::Str || pos[0].k == Value::Num)) {
            return Value::str(pos[0].s);
        }
        if (last == "Variable" || last == "Param") return Value{};

        // Classic operator: any call with task_id=...
        if (const Value* tid = kwGet(kw, "task_id")) {
            std::string id;
            if (tid->k == Value::Str || tid->k == Value::Num) {
                id = tid->s;
            } else {
                for (auto& a : e.args) {
                    if (a.name == "task_id") id = "{" + dotted(a.value) + "}";
                }
                if (id == "{}") id = "{task_id}";
            }
            std::string op = last.empty() ? std::string("Operator") : last;
            Value t = createTask(id, op, kw, pos, false, line, false);
            noteOperator(t, op, kw);
            if (const Value* pc = kwGet(kw, "python_callable")) {
                if (pc->k == Value::Func && pc->fn) {
                    std::vector<Value> args;
                    Kwargs kwargs;
                    if (const Value* a = kwGet(kw, "op_args")) {
                        if (a->k == Value::List) args = a->items;
                    }
                    if (const Value* k = kwGet(kw, "op_kwargs")) {
                        if (k->k == Value::Dict) {
                            for (size_t i = 0; i < k->keys.size(); ++i) kwargs.emplace_back(k->keys[i], k->items[i]);
                        }
                    }
                    probeTask(t, *pc->fn, args, kwargs);
                }
            }
            return t;
        }
        return Value{};
    }

    // ---- following the code a task runs ----
    struct Probe {
        PyRef task;
        std::shared_ptr<FuncInfo> fn;
        std::vector<Value> args;
        Kwargs kw;
        std::vector<std::unordered_map<std::string, Value>> closure;  // enclosing function scopes
    };
    std::vector<Probe> probes_;

    // Remembers to follow `fi` for the task `t` once the whole module is read,
    // so that functions defined below the DAG are known too.
    void probeTask(const Value& t, const FuncInfo& fi, const std::vector<Value>& args, const Kwargs& kw) {
        if (probing_ || !fi.def || t.k != Value::Tasks || t.refs.size() != 1 || probes_.size() >= 400) return;
        Probe p;
        p.task = t.refs[0];
        p.fn = std::make_shared<FuncInfo>(fi);
        p.args = args;
        p.kw = kw;
        if (scopes_.size() > 1) p.closure.assign(scopes_.begin() + 1, scopes_.end());
        probes_.push_back(std::move(p));
    }

    void runProbes() {
        std::set<std::pair<const Stmt*, PyRef>> done;
        for (auto& p : probes_) {
            if (probeBudget_ <= 0) break;
            if (!done.insert({p.fn->def.get(), p.task}).second) continue;
            auto saved = scopes_;
            auto savedCtx = ctx_;
            ctx_.clear();
            for (auto& c : p.closure) scopes_.push_back(c);
            probing_ = true;
            probe_ = p.task;
            budget_ = std::min(probeBudget_, 300000L);
            long before = budget_;
            callFunction(*p.fn, p.args, p.kw);
            probeBudget_ -= before - std::max(budget_, 0L);
            probing_ = false;
            scopes_ = std::move(saved);
            ctx_ = std::move(savedCtx);
        }
        probes_.clear();
    }

    PyTask* probeTarget() {
        if (!probing_ || probe_.dag < 0 || static_cast<size_t>(probe_.dag) >= res_.dags.size()) return nullptr;
        auto it = taskIdx_.find({probe_.dag, probe_.id});
        if (it == taskIdx_.end()) return nullptr;
        return &res_.dags[static_cast<size_t>(probe_.dag)].tasks[it->second];
    }

    static void addOnce(std::vector<std::string>& v, const std::string& s) {
        if (!s.empty() && std::find(v.begin(), v.end(), s) == v.end()) v.push_back(s);
    }

    static bool hasWord(const std::string& lowerName, std::initializer_list<const char*> words) {
        for (auto* w : words) {
            if (lowerName.find(w) != std::string::npos) return true;
        }
        return false;
    }

    // Direction of a call that moves data: 1 reads, 2 writes, 0 unknown.
    static int callDirection(const std::string& lowerName) {
        if (hasWord(lowerName, {"from_", "read", "load_from", "download", "consume", "subscribe", "fetch", "get_object",
                                "poll", "receive", "scan", "list_keys", "list_objects"}))
            return 1;
        if (hasWord(lowerName, {"to_", "write", "upload", "produce", "publish", "send", "put_object", "dump", "save",
                                "load_file", "load_string", "load_bytes"}))
            return 2;
        return 0;
    }

    // Called for every call whose target is not a known function. While a task's code is
    // followed, SQL text passed to the call becomes the task's SQL, and Kafka topics and S3
    // become the task's reads and writes.
    void noteCall(const std::string& name, const std::vector<Value>& pos, const Kwargs& kw) {
        PyTask* t = probeTarget();
        if (!t) return;
        std::vector<std::string> strs;
        for (auto& v : pos) collectStrings(v, strs);
        for (auto& p : kw) collectStrings(p.second, strs);
        for (auto& s : strs) {
            if (startsLikeSql(s)) addOnce(t->codeSql, s);
        }
        noteIo(*t, name, pos, kw);
    }

    void noteIo(PyTask& t, const std::string& name, const std::vector<Value>& pos, const Kwargs& kw) {
        const std::string low = toLower(name);
        const int dir = callDirection(lastPart(low));
        auto add = [&](int d, const std::string& what) {
            std::vector<std::string>& list = d == 2 ? t.writes : t.reads;
            if (what == "kafka") {
                // A bare "kafka" only when no topic of it is known.
                for (auto& x : list) {
                    if (startsWith(x, "kafka:")) return;
                }
            } else if (startsWith(what, "kafka:")) {
                list.erase(std::remove(list.begin(), list.end(), std::string("kafka")), list.end());
            }
            addOnce(list, what);
        };
        // KafkaProducer(...), S3Hook(...): creating a client moves no data yet.
        const std::string lastName = lastPart(name);
        const bool constructor = !lastName.empty() && std::isupper(static_cast<unsigned char>(lastName[0])) &&
                                 lastName.find("Operator") == std::string::npos;
        // Kafka topics
        std::vector<std::string> topics;
        for (const char* k : {"topic", "topics", "kafka_topic", "kafka_topics", "topic_name"}) {
            if (const Value* v = kwGet(kw, k)) collectStrings(*v, topics);
        }
        bool kafka = low.find("kafka") != std::string::npos || low.find("consumer") != std::string::npos ||
                     low.find("producer") != std::string::npos;
        if (topics.empty() && kafka && !pos.empty() && (pos[0].k == Value::Str || pos[0].k == Value::List)) {
            std::string first = pos[0].k == Value::Str ? pos[0].s : std::string();
            if (pos[0].k == Value::List) collectStrings(pos[0], topics);
            else if (first.find_first_of(" /\n") == std::string::npos) topics.push_back(first);
        }
        if (!topics.empty() || kafka) {
            int d = dir;
            if (low.find("producer") != std::string::npos || low.find("produce") != std::string::npos) d = 2;
            if (low.find("consumer") != std::string::npos || low.find("consume") != std::string::npos) d = 1;
            if (d == 0 && !topics.empty()) d = 1;
            if (d != 0 && !(constructor && topics.empty())) {
                if (topics.empty()) add(d, "kafka");
                for (auto& tp : topics) add(d, "kafka:" + tp);
            }
        }
        // S3 and object stores
        bool s3 = false;
        std::string uri;
        std::vector<std::string> strs;
        for (auto& v : pos) collectStrings(v, strs);
        for (auto& p : kw) collectStrings(p.second, strs);
        for (auto& s : strs) {
            if (startsWith(s, "s3://") || startsWith(s, "s3a://") || startsWith(s, "s3n://")) {
                s3 = true;
                if (uri.empty()) uri = s;
            }
        }
        const std::string lastLow = lastPart(low);
        if (lastLow.find("s3") != std::string::npos || low.find("s3hook") != std::string::npos ||
            low.find("boto") != std::string::npos || low.find("minio") != std::string::npos)
            s3 = true;
        if (s3 && dir != 0 && !(constructor && uri.empty())) add(dir, uri.empty() ? std::string("s3") : uri);
    }

    // Classic operators that move data between systems.
    void noteOperator(const Value& tv, const std::string& op, const Kwargs& kw) {
        if (tv.k != Value::Tasks || tv.refs.size() != 1) return;
        auto it = taskIdx_.find({tv.refs[0].dag, tv.refs[0].id});
        if (it == taskIdx_.end()) return;
        PyTask& t = res_.dags[static_cast<size_t>(tv.refs[0].dag)].tasks[it->second];
        // <Source>To<Target>Operator, e.g. S3ToRedshiftOperator, GCSToBigQueryOperator.
        size_t to = std::string::npos;
        for (size_t i = 1; i + 2 < op.size(); ++i) {
            if (op[i] == 'T' && op[i + 1] == 'o' && std::isupper(static_cast<unsigned char>(op[i + 2])) &&
                (std::isupper(static_cast<unsigned char>(op[i - 1])) || std::islower(static_cast<unsigned char>(op[i - 1])) ||
                 std::isdigit(static_cast<unsigned char>(op[i - 1])))) {
                to = i;
                break;
            }
        }
        if (to != std::string::npos) {
            std::string from = toLower(op.substr(0, to));
            std::string target = op.substr(to + 2);
            for (const char* suf : {"Operator", "Transfer", "Sensor"}) {
                if (endsWith(target, suf)) target = target.substr(0, target.size() - std::strlen(suf));
            }
            target = toLower(target);
            auto store = [&](const std::string& sys) -> std::string {
                if (sys == "s3") {
                    std::string bucket = kwString(kw, {"s3_bucket", "bucket", "bucket_name", "dest_bucket"});
                    return bucket.empty() ? std::string("s3") : "s3://" + bucket;
                }
                if (sys == "kafka") return "kafka";
                return sys;
            };
            static const std::set<std::string> sqlStores = {"postgres", "mysql", "mssql", "oracle", "redshift",
                                                            "snowflake", "bigquery", "clickhouse", "trino", "presto",
                                                            "hive", "vertica", "teradata", "sql", "sqlite", "jdbc",
                                                            "greenplum", "exasol", "databricks"};
            if (!from.empty() && !sqlStores.count(from)) addOnce(t.reads, store(from));
            if (!target.empty() && !sqlStores.count(target)) addOnce(t.writes, store(target));
        }
        std::string low = toLower(op);
        noteIo(t, low.find("consume") != std::string::npos ? "kafka.consume"
                  : low.find("produce") != std::string::npos ? "kafka.produce" : std::string(),
               {}, kw);
    }

    // ---- methods and built-ins on strings, paths and files ----
    static const std::unordered_set<std::string>& stringMethods() {
        static const std::unordered_set<std::string> s = {
            "format",    "replace",   "strip",     "lstrip",    "rstrip",      "lower",       "upper",
            "title",     "capitalize", "casefold", "join",      "split",       "rsplit",      "removeprefix",
            "removesuffix", "read",   "read_text", "joinpath",  "with_suffix", "with_name",   "resolve",
            "absolute",  "encode",    "decode",    "basename",  "dirname",     "abspath",     "realpath",
            "normpath",  "splitext",  "open",      "expanduser", "as_posix",   "relpath"};
        return s;
    }

    bool readFile(const std::string& path, std::string& text) {
        if (!opt_.readFile || path.empty() || path.find('{') != std::string::npos) return false;
        return opt_.readFile(path, text);
    }

    // A file that the code reads becomes one of the task's files.
    Value readPath(const std::string& path) {
        if (PyTask* t = probeTarget()) {
            if (!path.empty()) addOnce(t->usedFiles, path);
        }
        std::string text;
        if (readFile(path, text)) return Value::str(text);
        return Value{};
    }

    static std::vector<std::string> textArgs(const std::vector<Value>& pos, bool& allText) {
        std::vector<std::string> out;
        allText = true;
        for (auto& v : pos) {
            std::string t;
            if (valueText(v, t)) out.push_back(t);
            else allText = false;
        }
        return out;
    }

    // os.path.* functions and their bare imported names. Sets `handled` when `name` is one.
    Value pathFunction(const std::string& name, const std::vector<Value>& pos, bool& handled) {
        static const std::unordered_set<std::string> fns = {"join", "basename", "dirname", "abspath", "realpath",
                                                            "normpath", "splitext", "expanduser", "relpath"};
        if (!fns.count(name)) return Value{};
        handled = true;
        bool all = false;
        std::vector<std::string> a = textArgs(pos, all);
        if (!all || a.empty()) return Value{};
        if (name == "join") return Value::str(pathJoin(a));
        if (name == "basename") return Value::str(pathBase(a[0]));
        if (name == "dirname") return Value::str(pathDir(a[0]));
        if (name == "splitext") {
            std::string ext = pathSuffix(a[0]);
            Value out;
            out.k = Value::List;
            out.items.push_back(Value::str(a[0].substr(0, a[0].size() - ext.size())));
            out.items.push_back(Value::str(ext));
            return out;
        }
        if (name == "relpath") return Value::str(a[0]);
        return Value::str(normPath(a[0]));
    }

    Value callMethod(const Value& obj, const std::string& m, const std::string& base, const std::vector<Value>& pos,
                     const Kwargs& kw, bool& handled) {
        handled = true;
        if (base == "os.path" || base == "path" || base == "posixpath" || base == "ntpath") {
            bool h = false;
            Value r = pathFunction(m, pos, h);
            if (h) return r;
        }
        if (obj.k == Value::File) {
            if (m == "read") return readPath(obj.s);
            handled = false;
            return Value{};
        }
        if (obj.k != Value::Str) {
            handled = false;
            return Value{};
        }
        const std::string& s = obj.s;
        auto arg = [&](size_t i, std::string& out) { return i < pos.size() && valueText(pos[i], out); };
        std::string a, b;
        if (m == "replace") {
            if (arg(0, a) && arg(1, b) && !a.empty()) {
                std::string r;
                size_t i = 0;
                for (size_t f; (f = s.find(a, i)) != std::string::npos; i = f + a.size()) r += s.substr(i, f - i) + b;
                return Value::str(r + s.substr(i));
            }
            return obj;  // the replacement is not known: keep the placeholder
        }
        if (m == "format") return Value::str(formatText(s, pos, kw));
        if (m == "join") {
            if (pos.empty() || pos[0].k != Value::List) return Value{};
            std::vector<std::string> parts;
            for (auto& it : pos[0].items) {
                std::string t;
                if (!valueText(it, t)) return Value{};
                parts.push_back(t);
            }
            return Value::str(join(parts, s));
        }
        if (m == "strip" || m == "lstrip" || m == "rstrip") {
            std::string chars = " \t\r\n";
            if (!pos.empty() && !arg(0, chars)) return Value{};
            size_t from = 0, to = s.size();
            if (m != "rstrip") from = s.find_first_not_of(chars);
            if (from == std::string::npos) return Value::str("");
            if (m != "lstrip") to = s.find_last_not_of(chars) + 1;
            return Value::str(s.substr(from, to - from));
        }
        if (m == "lower" || m == "casefold") return Value::str(toLower(s));
        if (m == "upper") return Value::str(toUpper(s));
        if (m == "title" || m == "capitalize" || m == "encode" || m == "decode" || m == "resolve" || m == "absolute" ||
            m == "expanduser" || m == "as_posix")
            return obj;
        if (m == "split" || m == "rsplit") {
            std::vector<std::string> parts;
            if (pos.empty() || pos[0].k == Value::None) {
                std::string cur;
                for (char c : s) {
                    if (std::isspace(static_cast<unsigned char>(c))) {
                        if (!cur.empty()) parts.push_back(cur);
                        cur.clear();
                    } else {
                        cur += c;
                    }
                }
                if (!cur.empty()) parts.push_back(cur);
            } else if (arg(0, a) && !a.empty()) {
                long maxSplit = -1;
                if (pos.size() > 1 && pos[1].k == Value::Num) maxSplit = std::strtol(pos[1].s.c_str(), nullptr, 10);
                if (m == "rsplit" && maxSplit == 1) {
                    size_t f = s.rfind(a);
                    if (f == std::string::npos) parts.push_back(s);
                    else parts = {s.substr(0, f), s.substr(f + a.size())};
                } else {
                    size_t i = 0;
                    for (size_t f; (maxSplit < 0 || static_cast<long>(parts.size()) < maxSplit) &&
                                   (f = s.find(a, i)) != std::string::npos;
                         i = f + a.size())
                        parts.push_back(s.substr(i, f - i));
                    parts.push_back(s.substr(i));
                }
            } else {
                return Value{};
            }
            Value out;
            out.k = Value::List;
            for (auto& p : parts) out.items.push_back(Value::str(p));
            return out;
        }
        if (m == "removeprefix") return arg(0, a) && startsWith(s, a) ? Value::str(s.substr(a.size())) : obj;
        if (m == "removesuffix") return arg(0, a) && endsWith(s, a) ? Value::str(s.substr(0, s.size() - a.size())) : obj;
        // pathlib.Path methods on a path string
        if (m == "read_text") return readPath(s);
        if (m == "open") {
            Value f;
            f.k = Value::File;
            f.s = s;
            return f;
        }
        if (m == "joinpath") {
            bool all = false;
            std::vector<std::string> parts = textArgs(pos, all);
            if (!all) return Value{};
            parts.insert(parts.begin(), s);
            return Value::str(pathJoin(parts));
        }
        if (m == "with_suffix" && arg(0, a)) return Value::str(s.substr(0, s.size() - pathSuffix(s).size()) + a);
        if (m == "with_name" && arg(0, a)) {
            std::string dir = pathDir(s);
            return Value::str(dir.empty() ? a : dir + "/" + a);
        }
        handled = false;
        return Value{};
    }

    // Built-in functions: open(), Path(), os.path functions imported by name.
    Value callBuiltin(const std::string& last, const std::string& dn, const std::vector<Value>& pos, const Kwargs& kw,
                      bool& handled) {
        handled = false;
        if (dn == last) {  // a bare name, e.g. from os.path import basename
            Value r = pathFunction(last, pos, handled);
            if (handled) return r;
        }
        if (last == "open" && (dn == "open" || dn == "io.open" || dn == "codecs.open")) {
            handled = true;
            Value f;
            f.k = Value::File;
            std::string p;
            if (!pos.empty() && valueText(pos[0], p)) f.s = p;
            else if (const Value* v = kwGet(kw, "file")) valueText(*v, f.s);
            return f;
        }
        if (last == "Path" || last == "PurePath" || last == "PosixPath" || last == "WindowsPath") {
            handled = true;
            bool all = false;
            std::vector<std::string> parts = textArgs(pos, all);
            if (!all) return Value{};
            return Value::str(parts.empty() ? std::string(".") : pathJoin(parts));
        }
        if (dn == "os.getcwd" || dn == "Path.cwd") {
            handled = true;
            return Value{};
        }
        return Value{};
    }

    Value callGroupFunc(const FuncInfo& fi, const std::vector<Value>& pos, const Kwargs& kw, int line) {
        Kwargs gk;
        for (size_t i = 0; i < fi.kwNames.size(); ++i) gk.emplace_back(fi.kwNames[i], fi.kwValues[i]);
        Value g = makeGroup(fi.taskId, gk, line);
        ctx_.push_back(Ctx{g.refs[0].dag, g.refs[0].id});
        callFunction(fi, pos, kw);
        ctx_.pop_back();
        return g;
    }

    void finish() {
        // Tasks found outside a DAG context belong to the only DAG of the file.
        if (orphan_ >= 0) {
            int real = -1, count = 0;
            for (size_t i = 0; i < res_.dags.size(); ++i) {
                if (static_cast<int>(i) == orphan_ || res_.dags[i].kind == "Assets") continue;
                real = static_cast<int>(i);
                ++count;
            }
            PyDag& o = res_.dags[orphan_];
            if (o.tasks.empty() && o.groups.empty()) {
                // nothing to move
            } else if (count == 1) {
                PyDag& d = res_.dags[real];
                std::map<std::string, std::string> rename;
                for (auto& t : o.tasks) {
                    std::string id = t.id;
                    for (int n = 1; taskIdx_.count({real, id}); ++n) id = t.id + "__" + std::to_string(n);
                    rename[t.id] = id;
                    t.id = id;
                    taskIdx_[{real, id}] = d.tasks.size();
                    d.tasks.push_back(t);
                }
                for (auto& g : o.groups) {
                    rename[g.id] = g.id;
                    d.groups.push_back(g);
                }
                for (auto& dep : res_.deps) {
                    for (PyRef* r : {&dep.from, &dep.to}) {
                        if (r->dag == orphan_) {
                            r->dag = real;
                            auto it = rename.find(r->id);
                            if (it != rename.end()) r->id = it->second;
                        }
                    }
                }
                for (auto& ad : res_.assetDeps) {
                    if (ad.first.dag == orphan_) ad.first.dag = real;
                }
                o.tasks.clear();
                o.groups.clear();
            } else if (count == 0) {
                o.kind = "tasks";
            }
        }
        // Drop empty synthetic DAGs and renumber references.
        std::vector<int> remap(res_.dags.size(), -1);
        std::vector<PyDag> kept;
        for (size_t i = 0; i < res_.dags.size(); ++i) {
            PyDag& d = res_.dags[i];
            if (d.synthetic && d.tasks.empty() && d.groups.empty()) continue;
            remap[i] = static_cast<int>(kept.size());
            kept.push_back(std::move(d));
        }
        res_.dags = std::move(kept);
        std::vector<PyDep> deps;
        for (auto& dep : res_.deps) {
            if (dep.from.dag < 0 || dep.to.dag < 0) continue;
            int a = remap[dep.from.dag], b = remap[dep.to.dag];
            if (a < 0 || b < 0) continue;
            deps.push_back(PyDep{PyRef{a, dep.from.id}, PyRef{b, dep.to.id}});
        }
        res_.deps = std::move(deps);
        for (auto& ad : res_.assetDeps) {
            if (ad.first.dag >= 0) ad.first.dag = remap[ad.first.dag];
        }
    }
};

}  // namespace

PyAnalysis analyzePython(const std::string& source, const std::string& fileStem, const PyOptions& options) {
    std::vector<Token> toks = tokenize(source);
    Parser parser(toks);
    std::vector<SP> module = parser.parseModule();
    Interp interp(fileStem, options);
    PyAnalysis res = interp.run(module);
    res.parseErrors = parser.errors;
    return res;
}

bool looksLikePipelineCode(const std::string& source) {
    static const char* markers[] = {"airflow", "DAG(", "@dag", "prefect", "dagster", "@task", "@flow", "@asset", "TaskGroup"};
    for (auto* m : markers) {
        if (source.find(m) != std::string::npos) return true;
    }
    return false;
}

}  // namespace d2d
