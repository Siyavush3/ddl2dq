// SPDX-License-Identifier: MIT
// Interface language. English text is the key; Russian is looked up in a table.
#pragma once

#include <QString>

namespace gui {

enum class Lang { En, Ru };

void setLanguage(Lang lang);
Lang language();

// The system language: Russian for ru/be/uk/kk/uz/ky locales, English otherwise.
Lang systemLanguage();

// Translates an English UI string. Unknown strings are returned unchanged.
QString L(const char* en);

}  // namespace gui
