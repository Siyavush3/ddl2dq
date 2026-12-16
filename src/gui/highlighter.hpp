// SPDX-License-Identifier: MIT
// Light syntax colors for the SQL and YAML previews.
#pragma once

#include <QRegularExpression>
#include <QSyntaxHighlighter>
#include <QTextCharFormat>
#include <vector>

namespace gui {

class Highlighter : public QSyntaxHighlighter {
public:
    enum class Mode { Plain, Sql, Yaml };

    explicit Highlighter(QTextDocument* doc);
    void setMode(Mode mode);
    void setDark(bool dark);

protected:
    void highlightBlock(const QString& text) override;

private:
    struct Rule {
        QRegularExpression re;
        QTextCharFormat format;
        int group = 0;
    };
    void buildRules(bool dark);
    Mode mode_ = Mode::Plain;
    std::vector<Rule> sql_;
    std::vector<Rule> yaml_;
};

}  // namespace gui
