#pragma once

// The download meter as drawn: one line saying how much has come and how fast
// (or that nothing is arriving), and under it a bar when the server gave the
// size. Every app that waits on a download draws this same pair, so a slow
// link reads the same way in HOOPS, Hacker News, xkcd and the rest.
//
// The numbers come from network/NetMeter.h (snapshot()), the words from
// NetMeterCore.h (describe()); this is only the ink. Header-only, so a screen
// builder can use it without a new source in every host-test build.

#include <cstdint>
#include <string>

#include "../../network/NetMeterCore.h"
#include "ToyboxScreen.h"
#include "ToyboxText.h"

namespace toybox {

constexpr int16_t kMeterBarHeight = 12;

// The room the meter takes: reserve it whether or not a transfer is running,
// so the screen does not move when the first byte arrives.
inline int16_t meterHeight(const freeink::ui::DrawTarget& target, const freeink::ui::ThemeTokens& tokens) {
  return static_cast<int16_t>(target.lineHeight(tokens.smallText.font) + kGutter + kMeterBarHeight);
}

// Draws into `rect` (meterHeight() tall). Nothing when no transfer is running.
inline void drawMeter(Screen& screen, const freeink::ui::Rect& rect, const netmeter::View& view) {
  namespace fui = freeink::ui;
  if (!view.active) return;
  fui::TextStyle line = screen.theme().smallText;
  line.color = fui::Color::Black;  // off the band, so ink
  line.align = fui::TextAlign::Left;
  line.maxLines = 1;
  char text[72];
  netmeter::describe(view, text, sizeof(text));
  const int16_t lineH = screen.target().lineHeight(line.font);
  const std::string fit = fitLines(screen.target(), text, rect.width, 1, line);
  screen.target().text(fui::makeRect(rect.x, rect.y, rect.width, lineH), fit.c_str(), line);
  const int pct = netmeter::percent(view);
  // No size, no bar: an outline that never fills reads as a download stuck at
  // nothing, which is the one thing this is here to stop saying wrongly.
  if (pct < 0) return;
  // Notes' bar: an outline, the done part filled solid, no numerals in it.
  const fui::Rect box = fui::makeRect(rect.x, static_cast<int16_t>(rect.y + lineH + kGutter), rect.width, kMeterBarHeight);
  screen.target().stroke(box, fui::Paint::solid(fui::Color::Black), kHairline, 0);
  if (pct <= 0) return;
  int16_t filled = static_cast<int16_t>(static_cast<long>(box.width) * pct / 100);
  if (filled < kRule) filled = kRule;
  if (filled > box.width) filled = box.width;
  screen.target().fill(fui::makeRect(box.x, box.y, filled, box.height), fui::Paint::solid(fui::Color::Black), 0);
}

}  // namespace toybox
