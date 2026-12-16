// SPDX-License-Identifier: MIT
#include "theme.hpp"

#include <QApplication>
#include <QPalette>
#include <QSettings>
#include <QStyle>
#include <QStyleFactory>
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
#include <QStyleHints>
#endif

namespace gui {

namespace {

bool gDark = false;

struct Scheme {
    QColor window, base, alt, card, text, muted, border, button, accent, accentHover, selection, selectionText;
};

Scheme lightScheme() {
    return {QColor("#f3f5f8"), QColor("#ffffff"), QColor("#f7f9fb"), QColor("#ffffff"), QColor("#1f2328"),
            QColor("#656d76"), QColor("#d8dee4"), QColor("#ffffff"), QColor("#2f6fde"), QColor("#245bc0"),
            QColor("#cfe0fb"), QColor("#1f2328")};
}

Scheme darkScheme() {
    return {QColor("#0f1318"), QColor("#161b22"), QColor("#1b2129"), QColor("#161b22"), QColor("#e6edf3"),
            QColor("#8d96a0"), QColor("#30363d"), QColor("#21262d"), QColor("#4493f8"), QColor("#5aa2ff"),
            QColor("#1f3a5f"), QColor("#e6edf3")};
}

bool systemIsDark() {
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    auto scheme = QGuiApplication::styleHints()->colorScheme();
    if (scheme == Qt::ColorScheme::Dark) return true;
    if (scheme == Qt::ColorScheme::Light) return false;
#endif
#ifdef Q_OS_WIN
    QSettings reg("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                  QSettings::NativeFormat);
    return reg.value("AppsUseLightTheme", 1).toInt() == 0;
#else
    return QApplication::palette().color(QPalette::Window).lightness() < 128;
#endif
}

QPalette makePalette(const Scheme& s) {
    QPalette p;
    p.setColor(QPalette::Window, s.window);
    p.setColor(QPalette::WindowText, s.text);
    p.setColor(QPalette::Base, s.base);
    p.setColor(QPalette::AlternateBase, s.alt);
    p.setColor(QPalette::ToolTipBase, s.card);
    p.setColor(QPalette::ToolTipText, s.text);
    p.setColor(QPalette::PlaceholderText, s.muted);
    p.setColor(QPalette::Text, s.text);
    p.setColor(QPalette::Button, s.button);
    p.setColor(QPalette::ButtonText, s.text);
    p.setColor(QPalette::BrightText, Qt::white);
    p.setColor(QPalette::Highlight, s.selection);
    p.setColor(QPalette::HighlightedText, s.selectionText);
    p.setColor(QPalette::Link, s.accent);
    p.setColor(QPalette::Mid, s.border);
    p.setColor(QPalette::Dark, s.border.darker(130));
    p.setColor(QPalette::Light, s.base.lighter(110));
    for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText}) {
        p.setColor(QPalette::Disabled, role, s.muted);
    }
    p.setColor(QPalette::Disabled, QPalette::Base, s.window);
    return p;
}

QString styleSheet(const Scheme& s) {
    QString css = R"(
QWidget { font-size: 9.5pt; }
QMainWindow, QScrollArea, QScrollArea > QWidget > QWidget#leftPane { background: @window; }
QGroupBox {
    background: @card; border: 1px solid @border; border-radius: 10px;
    margin-top: 16px; padding: 14px 10px 10px 10px;
}
QGroupBox::title {
    subcontrol-origin: margin; subcontrol-position: top left; left: 12px; top: 2px; padding: 0 4px;
    color: @accent; font-weight: 600;
}
QLabel#hint { color: @muted; font-size: 8.5pt; }
QLabel#dropHint { color: @muted; font-size: 8.5pt; }
QPushButton {
    background: @button; border: 1px solid @border; border-radius: 6px; padding: 5px 12px; color: @text;
}
QPushButton:hover, QToolButton:hover { border-color: @accent; }
QPushButton:pressed { background: @alt; }
QPushButton:disabled { color: @muted; }
QPushButton#primary {
    background: @accent; color: #ffffff; border: none; border-radius: 8px; padding: 10px; font-size: 10.5pt;
    font-weight: 600;
}
QPushButton#primary:hover { background: @accentHover; }
QPushButton#primary:disabled { background: @border; color: @muted; }
QToolButton { background: @button; border: 1px solid @border; border-radius: 6px; padding: 4px; }
QLineEdit, QComboBox {
    background: @base; border: 1px solid @border; border-radius: 6px; padding: 4px 7px; color: @text;
    selection-background-color: @selection;
}
QLineEdit:focus, QComboBox:focus { border-color: @accent; }
QLineEdit:disabled, QComboBox:disabled { color: @muted; background: @window; }
QComboBox::drop-down { border: none; width: 22px; }
QComboBox QAbstractItemView { background: @base; border: 1px solid @border; selection-background-color: @selection; }
QListWidget, QTreeWidget, QPlainTextEdit, QTextBrowser {
    background: @base; border: 1px solid @border; border-radius: 8px; color: @text;
}
QListWidget::item, QTreeWidget::item { padding: 4px 2px; }
QTreeWidget { alternate-background-color: @alt; }
QHeaderView::section {
    background: @card; color: @muted; border: none; border-bottom: 1px solid @border; padding: 6px 8px;
    font-weight: 600;
}
QTabWidget::pane { border: none; top: 0px; }
QTabBar::tab {
    background: transparent; color: @muted; padding: 7px 16px; border: none; border-bottom: 2px solid transparent;
    margin-right: 4px; font-weight: 600;
}
QTabBar::tab:selected { color: @text; border-bottom: 2px solid @accent; }
QTabBar::tab:hover { color: @text; }
QFrame#stat { background: @card; border: 1px solid @border; border-radius: 10px; }
QLabel#statNum { font-size: 17pt; font-weight: 600; color: @text; }
QLabel#statLbl { color: @muted; font-size: 8.5pt; }
QLabel#summaryNote { color: @muted; }
QStatusBar { color: @muted; background: @window; }
QStatusBar::item { border: none; }
QSplitter::handle { background: transparent; }
QMenuBar { background: @window; }
QMenuBar::item:selected { background: @selection; border-radius: 4px; }
QMenu { background: @card; border: 1px solid @border; padding: 4px; }
QMenu::item { padding: 5px 22px 5px 22px; border-radius: 4px; }
QMenu::item:selected { background: @selection; color: @text; }
QToolTip { background: @card; color: @text; border: 1px solid @border; padding: 4px; }
QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; }
QScrollBar:horizontal { background: transparent; height: 10px; margin: 2px; }
QScrollBar::handle { background: @border; border-radius: 4px; min-height: 24px; min-width: 24px; }
QScrollBar::handle:hover { background: @muted; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
QCheckBox { spacing: 6px; }
)";
    css.replace("@accentHover", s.accentHover.name());
    css.replace("@window", s.window.name());
    css.replace("@base", s.base.name());
    css.replace("@alt", s.alt.name());
    css.replace("@card", s.card.name());
    css.replace("@text", s.text.name());
    css.replace("@muted", s.muted.name());
    css.replace("@border", s.border.name());
    css.replace("@button", s.button.name());
    css.replace("@accent", s.accent.name());
    css.replace("@selection", s.selection.name());
    return css;
}

}  // namespace

bool applyTheme(ThemeMode mode) {
    gDark = mode == ThemeMode::Dark || (mode == ThemeMode::System && systemIsDark());
    Scheme s = gDark ? darkScheme() : lightScheme();
    if (QStyle* fusion = QStyleFactory::create("Fusion")) QApplication::setStyle(fusion);
    QApplication::setPalette(makePalette(s));
    qApp->setStyleSheet(styleSheet(s));
    return gDark;
}

bool themeIsDark() { return gDark; }

QColor themeAccent() { return gDark ? darkScheme().accent : lightScheme().accent; }
QColor themeMuted() { return gDark ? darkScheme().muted : lightScheme().muted; }

QColor roleColor(const QString& role) {
    if (role == "source") return gDark ? QColor("#79c0ff") : QColor("#0550ae");
    if (role == "final") return gDark ? QColor("#56d364") : QColor("#116329");
    if (role == "intermediate") return gDark ? QColor("#d2a8ff") : QColor("#6e40c9");
    if (role == "temp") return gDark ? QColor("#e3b341") : QColor("#7d4e00");
    return themeMuted();
}

}  // namespace gui
