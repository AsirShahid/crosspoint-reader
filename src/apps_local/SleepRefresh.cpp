#include "SleepRefresh.h"

#include <Arduino.h>
#include <Logging.h>

#include "SleepRefreshCore.h"
#include "hackernews/HackerNewsActivity.h"
#include "rss/RssActivity.h"
#include "weather/WeatherActivity.h"

namespace sleeprefresh {

bool anyDue(GfxRenderer& renderer, MappedInputManager& mappedInput) {
  return WeatherActivity::sleepRefreshDue(renderer, mappedInput) ||
         RssActivity::sleepRefreshDue(RssActivity::kHoopsProfile) || HackerNewsActivity::sleepRefreshDue() ||
         RssActivity::sleepRefreshDue(RssActivity::kRssProfile);
}

void run(GfxRenderer& renderer, MappedInputManager& mappedInput) {
  const uint32_t started = millis();
  const uint32_t deadline = started + kBudgetMs;
  // Each is asked again here rather than trusting anyDue(): only the ones due
  // spend the radio, and one that is not due is skipped in a file read.
  const char* weather = "not due";
  if (WeatherActivity::sleepRefreshDue(renderer, mappedInput)) {
    weather = WeatherActivity::refreshOnSleep(renderer, mappedInput, deadline) ? "updated" : "not updated";
  }
  int hoops = -1;
  if (RssActivity::sleepRefreshDue(RssActivity::kHoopsProfile)) {
    hoops = RssActivity::refreshOnSleep(renderer, mappedInput, RssActivity::kHoopsProfile, deadline);
  }
  // Hacker News before RSS and after HOOPS: its read ahead is the slow part of
  // the whole refresh (about 8 s an article through the extractor), so it takes
  // what the feeds leave and stops at the deadline with what it has.
  int hn = -2;
  if (HackerNewsActivity::sleepRefreshDue()) {
    hn = HackerNewsActivity::refreshOnSleep(renderer, mappedInput, deadline);
  }
  int rss = -1;
  if (RssActivity::sleepRefreshDue(RssActivity::kRssProfile)) {
    rss = RssActivity::refreshOnSleep(renderer, mappedInput, RssActivity::kRssProfile, deadline);
  }
  // -1 is "not due" for the feeds and -2 for Hacker News (whose -1 is a front
  // page that did not arrive), so the log tells a skipped app from one that
  // read nothing.
  LOG_INF("SLP", "Refresh Apps On Sleep: weather %s, hoops %d feeds, hn %d articles, rss %d feeds, %lu ms", weather,
          hoops, hn, rss, static_cast<unsigned long>(millis() - started));
}

}  // namespace sleeprefresh
