#include "SleepRefresh.h"

#include <Arduino.h>
#include <Logging.h>

#include "SleepRefreshCore.h"
#include "rss/RssActivity.h"
#include "weather/WeatherActivity.h"

namespace sleeprefresh {

bool anyDue(GfxRenderer& renderer, MappedInputManager& mappedInput) {
  return WeatherActivity::sleepRefreshDue(renderer, mappedInput) ||
         RssActivity::sleepRefreshDue(RssActivity::kHoopsProfile) ||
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
  int rss = -1;
  if (RssActivity::sleepRefreshDue(RssActivity::kRssProfile)) {
    rss = RssActivity::refreshOnSleep(renderer, mappedInput, RssActivity::kRssProfile, deadline);
  }
  // -1 is "not due", so the log tells a skipped app from one that read nothing.
  LOG_INF("SLP", "Refresh Apps On Sleep: weather %s, hoops %d feeds, rss %d feeds, %lu ms", weather, hoops, rss,
          static_cast<unsigned long>(millis() - started));
}

}  // namespace sleeprefresh
