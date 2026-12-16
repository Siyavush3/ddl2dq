// SPDX-License-Identifier: MIT
#include "highlighter.hpp"

#include <QColor>
#include <QFont>

namespace gui {

namespace {

QTextCharFormat fmt(const QColor& color, bool bold = false, bool italic = false) {
    QTextCharFormat f;
    f.setForeground(color);
    if (bold) f.setFontWeight(QFont::Bold);
    f.setFontItalic(italic);
    return f;
}

}  // namespace

Highlighter::Highlighter(QTextDocument* doc) : QSyntaxHighlighter(doc) { buildRules(false); }

void Highlighter::setDark(bool dark) {
    buildRules(dark);
    rehighlight();
}

void Highlighter::buildRules(bool dark) {
    sql_.clear();
    yaml_.clear();
    const QColor keyword = dark ? QColor("#ff7b72") : QColor("#cf222e");
    const QColor function = dark ? QColor("#d2a8ff") : QColor("#8250df");
    const QColor string = dark ? QColor("#a5d6ff") : QColor("#0a3069");
    const QColor number = dark ? QColor("#79c0ff") : QColor("#0550ae");
    const QColor comment = dark ? QColor("#8b949e") : QColor("#6e7781");
    const QColor okColumn = dark ? QColor("#56d364") : QColor("#116329");
    const auto ci = QRegularExpression::CaseInsensitiveOption;

    sql_.push_back({QRegularExpression(
                        "\\b(SELECT|FROM|WHERE|WITH|AS|AND|OR|NOT|IN|IS|NULL|CASE|WHEN|THEN|ELSE|END|GROUP|BY|ORDER|"
                        "FINAL|DISTINCT|LIMIT|ON|JOIN|LEFT|INNER|UNION|ALL|TRUE|FALSE|INTERVAL|LOCALTIMESTAMP)\\b",
                        ci),
                    fmt(keyword, true)});
    sql_.push_back({QRegularExpression("\\b([A-Za-z_][A-Za-z0-9_]*)\\s*\\("), fmt(function), 1});
    sql_.push_back({QRegularExpression("\\bok_[A-Za-z0-9_]*\\b"), fmt(okColumn, true)});
    sql_.push_back({QRegularExpression("\\b\\d+(\\.\\d+)?\\b"), fmt(number)});
    sql_.push_back({QRegularExpression("'(?:[^'\\\\]|''|\\\\.)*'"), fmt(string)});
    sql_.push_back({QRegularExpression("--.*$"), fmt(comment, false, true)});

    yaml_.push_back({QRegularExpression("^\\s*(?:- )?([A-Za-z_][A-Za-z0-9_.*-]*)\\s*:(?=\\s|$)"), fmt(keyword, true), 1});
    yaml_.push_back({QRegularExpression("\\b\\d+(\\.\\d+)?%?\\b"), fmt(number)});
    yaml_.push_back({QRegularExpression("'(?:[^']|'')*'|\"(?:[^\"\\\\]|\\\\.)*\""), fmt(string)});
    yaml_.push_back({QRegularExpression("(^|\\s)#.*$"), fmt(comment, false, true)});
}

void Highlighter::setMode(Mode mode) {
    if (mode_ == mode) return;
    mode_ = mode;
    rehighlight();
}

void Highlighter::highlightBlock(const QString& text) {
    const std::vector<Rule>* rules = mode_ == Mode::Sql ? &sql_ : mode_ == Mode::Yaml ? &yaml_ : nullptr;
    if (!rules) return;
    // Later rules win: strings and comments are applied last.
    for (const auto& r : *rules) {
        auto it = r.re.globalMatch(text);
        while (it.hasNext()) {
            auto m = it.next();
            setFormat(m.capturedStart(r.group), m.capturedLength(r.group), r.format);
        }
    }
}

}  // namespace gui
