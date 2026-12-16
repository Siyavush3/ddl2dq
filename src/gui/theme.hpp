// SPDX-License-Identifier: MIT
// Light and dark themes: Fusion style, a palette and one style sheet for the whole app.
#pragma once

#include <QColor>
#include <QString>

namespace gui {

enum class ThemeMode { System = 0, Light = 1, Dark = 2 };

// Applies the theme to the application. Returns true if the result is dark.
bool applyTheme(ThemeMode mode);

// True if the theme applied last is dark.
bool themeIsDark();

// Colors of the current theme, for code that paints by itself.
QColor themeAccent();
QColor themeMuted();
QColor roleColor(const QString& role);  // source, final, intermediate, temp, other

}  // namespace gui
