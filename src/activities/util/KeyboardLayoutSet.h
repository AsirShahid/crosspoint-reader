#pragma once

#include <FreeInkUI.h>
#include <I18n.h>

#include <cstdint>

namespace keyboard_layouts {

struct LayoutInfo {
  freeink::ui::KeyboardLayoutId id;
  Language language;
  // Shown in the layout list in place of the language's name. For layouts that are an arrangement
  // rather than a language.
  const char* name = nullptr;
};

// Layouts the app defines itself (KeyboardEntryActivity draws them from its own tables). Their ids
// start well above the SDK's enum, so an SDK that adds layouts cannot land on one. Never pass them
// to the SDK's builtinKeyboardLayout().
inline constexpr freeink::ui::KeyboardLayoutId COLEMAK_EN = static_cast<freeink::ui::KeyboardLayoutId>(0x80);

// Table position is the persisted bit assignment. Keep existing rows in place
// and append new layouts so SDK enum changes cannot reinterpret saved masks.
inline constexpr LayoutInfo ALL[] = {
    {freeink::ui::KeyboardLayoutId::QwertyEn, Language::EN},
    {freeink::ui::KeyboardLayoutId::AzertyFr, Language::FR},
    {freeink::ui::KeyboardLayoutId::QwertzDe, Language::DE},
    {freeink::ui::KeyboardLayoutId::SpanishEs, Language::ES},
    {freeink::ui::KeyboardLayoutId::CyrillicRu, Language::RU},
    {freeink::ui::KeyboardLayoutId::CyrillicUk, Language::UK},
    {freeink::ui::KeyboardLayoutId::CyrillicBe, Language::BE},
    {freeink::ui::KeyboardLayoutId::CyrillicKk, Language::KK},
    {freeink::ui::KeyboardLayoutId::HebrewIl, Language::HE},
    {freeink::ui::KeyboardLayoutId::ArabicAr, Language::AR},
    // After QwertyEn on purpose: the layout for the English UI is the first English row.
    {COLEMAK_EN, Language::EN, "Colemak"},
};
inline constexpr uint8_t COUNT = sizeof(ALL) / sizeof(ALL[0]);
static_assert(COUNT <= 16, "keyboard layout mask is uint16_t");

inline constexpr uint16_t bitAt(const uint8_t i) { return static_cast<uint16_t>(1u << i); }
// Symbol layers have no Latin letters, so credentials and URLs require at
// least one of these layouts to remain enabled.
inline constexpr uint16_t LATIN_BITS = bitAt(0) | bitAt(1) | bitAt(2) | bitAt(3) | bitAt(10);
static_assert(ALL[10].id == COLEMAK_EN, "LATIN_BITS names Colemak by its table position");

uint16_t enabled();
freeink::ui::KeyboardLayoutId startingLayout();
// URL keyboards are English-arranged app tables with no language key: QWERTY, or Colemak when that
// is what the text keyboard opens on.
freeink::ui::KeyboardLayoutId urlLayout();
freeink::ui::KeyboardLayoutId next(freeink::ui::KeyboardLayoutId current);

}  // namespace keyboard_layouts
