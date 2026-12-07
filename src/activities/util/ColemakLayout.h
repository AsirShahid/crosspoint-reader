#pragma once

#include <FreeInkUI.h>

// Colemak letter rows for the on-screen keyboard. The SDK's builtin layouts have no Colemak, so
// these are app-defined tables over the same public structs, like the URL layers in
// KeyboardEntryActivity.cpp, which also supplies the number and bottom rows around them.
//
//   q w f p g j l u y ;
//   a r s t d h n e i o
//     z x c v b k m
//
// Key ids are the characters themselves, so long-press flips a letter's case the way it does on the
// SDK's Latin layouts. The top row keeps Colemak's ";" (":" when shifted, each the other's long-press).
namespace colemak_layout {

namespace fui = freeink::ui;

inline constexpr uint8_t KEY_WIDTH = 2;           // half-key units, as in the SDK tables
inline constexpr uint8_t WIDE_CONTROL_WIDTH = 3;  // Shift and Del: one and a half keys

#define CK(label, value) \
  fui::KeyboardKey { label, label, fui::KeyKind::Normal, fui::StateNormal, value, KEY_WIDTH, true, nullptr }
#define CKA(label, value, alt) \
  fui::KeyboardKey { label, label, fui::KeyKind::Normal, fui::StateNormal, value, KEY_WIDTH, true, alt }
#define CK15(label, kind, value) \
  fui::KeyboardKey { label, nullptr, kind, fui::StateNormal, value, WIDE_CONTROL_WIDTH, true, nullptr }

inline constexpr fui::KeyboardKey ROW1[] = {CK("q", 'q'), CK("w", 'w'), CK("f", 'f'), CK("p", 'p'), CK("g", 'g'),
                                            CK("j", 'j'), CK("l", 'l'), CK("u", 'u'), CK("y", 'y'), CKA(";", ';', ":")};
inline constexpr fui::KeyboardKey ROW2[] = {CK("a", 'a'), CK("r", 'r'), CK("s", 's'), CK("t", 't'), CK("d", 'd'),
                                            CK("h", 'h'), CK("n", 'n'), CK("e", 'e'), CK("i", 'i'), CK("o", 'o')};
inline constexpr fui::KeyboardKey ROW3[] = {CK15(nullptr, fui::KeyKind::Shift, fui::QWERTY_KEY_SHIFT),
                                            CK("z", 'z'),
                                            CK("x", 'x'),
                                            CK("c", 'c'),
                                            CK("v", 'v'),
                                            CK("b", 'b'),
                                            CK("k", 'k'),
                                            CK("m", 'm'),
                                            CK15("Del", fui::KeyKind::Delete, fui::QWERTY_KEY_BACKSPACE)};

inline constexpr fui::KeyboardKey SHIFT_ROW1[] = {CK("Q", 'Q'), CK("W", 'W'),      CK("F", 'F'), CK("P", 'P'),
                                                  CK("G", 'G'), CK("J", 'J'),      CK("L", 'L'), CK("U", 'U'),
                                                  CK("Y", 'Y'), CKA(":", ':', ";")};
// The URL keyboard has ":" on its bottom row. Keys are found by id, so a layer must not carry the
// same id twice: the shifted URL layer keeps ";" here instead of turning it into a second ":".
inline constexpr fui::KeyboardKey URL_SHIFT_ROW1[] = {CK("Q", 'Q'), CK("W", 'W'),      CK("F", 'F'), CK("P", 'P'),
                                                      CK("G", 'G'), CK("J", 'J'),      CK("L", 'L'), CK("U", 'U'),
                                                      CK("Y", 'Y'), CKA(";", ';', ":")};
inline constexpr fui::KeyboardKey SHIFT_ROW2[] = {CK("A", 'A'), CK("R", 'R'), CK("S", 'S'), CK("T", 'T'), CK("D", 'D'),
                                                  CK("H", 'H'), CK("N", 'N'), CK("E", 'E'), CK("I", 'I'), CK("O", 'O')};
inline constexpr fui::KeyboardKey SHIFT_ROW3[] = {CK15(nullptr, fui::KeyKind::Shift, fui::QWERTY_KEY_SHIFT),
                                                  CK("Z", 'Z'),
                                                  CK("X", 'X'),
                                                  CK("C", 'C'),
                                                  CK("V", 'V'),
                                                  CK("B", 'B'),
                                                  CK("K", 'K'),
                                                  CK("M", 'M'),
                                                  CK15("Del", fui::KeyKind::Delete, fui::QWERTY_KEY_BACKSPACE)};

#undef CK
#undef CKA
#undef CK15

inline constexpr uint8_t ROW1_KEYS = sizeof(ROW1) / sizeof(ROW1[0]);
inline constexpr uint8_t ROW2_KEYS = sizeof(ROW2) / sizeof(ROW2[0]);
inline constexpr uint8_t ROW3_KEYS = sizeof(ROW3) / sizeof(ROW3[0]);
static_assert(sizeof(SHIFT_ROW1) == sizeof(ROW1) && sizeof(URL_SHIFT_ROW1) == sizeof(ROW1) &&
                  sizeof(SHIFT_ROW2) == sizeof(ROW2) && sizeof(SHIFT_ROW3) == sizeof(ROW3),
              "the Colemak layers must have the same shape");

}  // namespace colemak_layout
