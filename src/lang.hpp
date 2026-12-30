// SPDX-License-Identifier: GPL-3.0-or-later
// The menu's three languages. English text is the key; the translations are in lang_table.inc.
#pragma once
#include <initializer_list>
#include <string>
#include <string_view>

// Translates `en` into the language picked in Menu Settings. Every %s in it is replaced by one
// item of `args`, in order. Text without a translation stays English.
std::string tr(std::string_view en, std::initializer_list<std::string_view> args = {});
// True if `en` has a German and a Spanish text in the table. The tests check that every mod has one.
bool hasTranslation(std::string_view en);
