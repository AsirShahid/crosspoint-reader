#include "RssActivity.h"

#include <ESPmDNS.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>
#include <Utf8.h>
#include <WiFi.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <optional>

#include "../../DevMode.h"
#include "../../SilentRestart.h"
#include "../../activities/network/WifiSelectionActivity.h"
#include "../../components/UITheme.h"
#include "../../network/HttpDownloader.h"
#include "../../util/DeviceHostname.h"
#include "../../util/QrUtils.h"
#include "../ClockFloor.h"
#include "../Shelf.h"
#include "../ShelfScreen.h"
#include "../SleepRefreshCore.h"
#include "../../network/NetMeter.h"
#include "../hackernews/HackerNewsCore.h"
#include "../hackernews/HackerNewsRows.h"
#include "../hackernews/HackerNewsScreens.h"
#include "../ui/Toybox.h"
#include "../ui/ToyboxFonts.h"
#include "../ui/ToyboxIcons.h"
#include "../ui/ToyboxText.h"
#include "../ui/ToyboxTheme.h"
#include "RssFeed.h"
#include "RssFetch.h"
#include "RssMirror.h"
#include "RssServer.h"

namespace fui = freeink::ui;

namespace {

// Plain files in a folder of their own, the way Hacker News keeps its shelf:
// readable in an editor, recoverable by hand, still there if the app is not.
// The folder is the profile's (RssActivity::Profile::dir); under it:
//   feeds.tsv, posts.tsv, read.txt, posts/ (one file per post the feed carried
//   words for, named by the post's id) and saved/.

// Ceilings on what is read back off the card. Each is many times what the
// limits in RssCore.h can produce, so they only ever stop a damaged file.
// The posts file at its fullest is every feed's twenty posts with the longest
// headline and link each may carry; derived, so raising a limit raises this.
constexpr size_t kMaxIndexBytes =
    static_cast<size_t>(rss::kMaxFeeds) * rss::kPostsPerFeed * (rss::kMaxTitleBytes + rss::kMaxLinkBytes + 64) + 4096;
constexpr size_t kMaxBodyBytes = 256u * 1024u;

// What a refused feed says, on the device and on the phone alike.
constexpr const char* kNoFeedThere = "No feed at that address.";

// The line under a post shown from its feed's summary, because a summary that
// stops mid-thought otherwise reads as a page that failed to load.
constexpr const char* kNoteOffline = "That is all the feed carries. The rest of the post needs a connection.";
constexpr const char* kNoteNotText = "That is all the feed carries. The page itself would not come through as text.";
constexpr const char* kNoteNotAPage = "That is all the feed carries, and its link is not a page this reader can open.";

bool readText(const char* path, const size_t cap, std::string& out) {
  out.clear();
  if (Storage.exists(path)) return Storage.readFileToString("RSS", path, cap, out);
  // A write that lost its rename leaves the new copy under .tmp and nothing
  // under the real name; see writeText.
  const std::string tmp = std::string(path) + ".tmp";
  return Storage.exists(tmp.c_str()) && Storage.readFileToString("RSS", tmp, cap, out);
}

// Whether a file is on the card in either of the places readText looks.
bool onCard(const char* path) { return Storage.exists(path) || Storage.exists((std::string(path) + ".tmp").c_str()); }

// Beside itself, then moved over the old one: openFileForWrite truncates at
// open, so writing in place would leave an empty list behind a lost write.
// The file's own folder is made first; every path here is under a profile's.
bool writeText(const char* path, const std::string& text) {
  const std::string full(path);
  const size_t slash = full.rfind('/');
  if (slash != std::string::npos && slash > 0) Storage.ensureDirectoryExists(full.substr(0, slash).c_str());
  const std::string tmp = std::string(path) + ".tmp";
  {
    HalFile file;
    if (!Storage.openFileForWrite("RSS", tmp.c_str(), file)) return false;
    if (!text.empty() && file.write(text.data(), text.size()) != text.size()) {
      file.close();
      Storage.remove(tmp.c_str());
      return false;
    }
    file.flush();
  }
  if (!Storage.replaceFile(tmp.c_str(), path)) {
    // replaceFile removes the old file before it renames. If the rename is what
    // failed, the .tmp is the only copy left, and readText() looks for it.
    if (Storage.exists(path)) Storage.remove(tmp.c_str());
    return false;
  }
  return true;
}

// 0 for a clock earlier than this firmware's build, which settleDates() reads
// as "no clock": undated posts stay undated rather than taking a wrong date.
uint32_t nowOrZero() {
  const int64_t now = static_cast<int64_t>(std::time(nullptr));
  return clockfloor::trusted(now) ? static_cast<uint32_t>(now) : 0u;
}

}  // namespace

// --- Profiles ------------------------------------------------------------

const RssActivity::Profile RssActivity::kRssProfile = {"/.crosspoint/rss", "RSS", nullptr, 0};

// HOOPS: basketball worth reading, not a wire. Every address below was fetched
// with this firmware's User-Agent on 2026-12-08 and returned a live feed that
// is basketball only and posted inside the last month. Final addresses, not
// the ones that redirect to them, so no fetch spends a round trip on a 301.
// Picked for writing over news: analysis, essays, film, and Josh Lloyd, who
// writes Basketball Monster's projections and hosts Locked On Fantasy
// Basketball. Two Knicks sources because that is the team this reader follows.
//
// Left out on purpose, each checked the same day: Basketball Intelligence (its
// free edition is seven headlines whose links a post here cannot follow),
// Neil Paine (half NHL and college football, and Substack has no NBA-only
// feed), Cleaning the Glass and Defector's NBA tag (feeds dead since 2021 and
// 2025), House of Strauss and The Stein Line (paywalled previews, and news),
// hardwoodparoxysm.com (the domain now serves unrelated spam; the blog moved
// to Substack, which is the address used), Reddit (refuses this client), and
// Thinking Basketball (its feed marks a 28-word Patreon teaser as the full post,
// so the article is never fetched, and the site answers readers with a CAPTCHA).
//
// Each was also run through this app's own pipeline on the host (FeedParser,
// ingest, Keeper over the first megabyte, in 4 KB chunks): all nine parse and
// keep posts with their words, so the first open is a full list, not a fetch
// that comes back empty.
//
// FORK (ble.32): fetched through their crossplay.asir.dev mirrors, in the same
// order (RssMirror.h says why: the origins send 16 KB TLS records, which HOOPS
// has no memory to decrypt). The origins above are each mirror's `from`.
namespace {
constexpr RssActivity::DefaultFeed kHoopsFeeds[] = {
    {rss::kHoopsMoves[0].to, "The Ringer"},
    {rss::kHoopsMoves[1].to, "Tom Ziller"},
    {rss::kHoopsMoves[2].to, "Basketball Poetry"},
    {rss::kHoopsMoves[3].to, "Above The Rim"},
    {rss::kHoopsMoves[4].to, "Hardwood Paroxysm"},
    {rss::kHoopsMoves[5].to, "Josh Lloyd: Locked On"},
    {rss::kHoopsMoves[6].to, "Josh Lloyd: Bluesky"},
    {rss::kHoopsMoves[7].to, "Posting and Toasting"},
    {rss::kHoopsMoves[8].to, "Knicks Film School"},
};
static_assert(sizeof(kHoopsFeeds) / sizeof(kHoopsFeeds[0]) == static_cast<size_t>(rss::kHoopsMoveCount),
              "every seeded HOOPS feed has its mirror move, and no move is left without a seed");
static_assert(sizeof(kHoopsFeeds) / sizeof(kHoopsFeeds[0]) <= static_cast<size_t>(rss::kMaxFeeds),
              "the seeded list must fit under the feed limit, or the last ones are dropped silently");
}  // namespace

const RssActivity::Profile RssActivity::kHoopsProfile = {
    "/.crosspoint/hoops", "HOOPS", kHoopsFeeds, static_cast<int>(sizeof(kHoopsFeeds) / sizeof(kHoopsFeeds[0]))};

std::unique_ptr<Activity> RssActivity::create(GfxRenderer& renderer, MappedInputManager& mappedInput) {
  return makeUniqueNoThrow<RssActivity>(renderer, mappedInput, kRssProfile);
}

std::unique_ptr<Activity> RssActivity::createHoops(GfxRenderer& renderer, MappedInputManager& mappedInput) {
  return makeUniqueNoThrow<RssActivity>(renderer, mappedInput, kHoopsProfile);
}

RssActivity::RssActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const Profile& profile)
    : Activity("Rss", renderer, mappedInput),
      profile_(profile),
      feedsPath_(std::string(profile.dir) + "/feeds.tsv"),
      postsPath_(std::string(profile.dir) + "/posts.tsv"),
      readPath_(std::string(profile.dir) + "/read.txt"),
      bodiesDir_(std::string(profile.dir) + "/posts"),
      library_(std::string(profile.dir) + "/saved") {}

RssActivity::~RssActivity() = default;

// --- Lifecycle -----------------------------------------------------------

void RssActivity::onEnter() {
  Activity::onEnter();
  toybox::ensureFonts(renderer);
  loadAll();
  seedDefaultFeeds();
  library_.load();
  tab_ = rssui::Tab::All;
  feedFilter_ = -1;
  phase_ = Phase::List;
  viewStale_ = true;
  // The list goes up first, from the card, so there is something to read
  // whatever the radio says. With feeds to read, the first loop pass asks for
  // the radio and reads them; with none, nothing touches the radio at all.
  // FORK: only the feeds not read in the last half hour, so reopening after a
  // stopped refresh picks up the ones it never reached rather than reading the
  // first feed again; with none due, the radio is never touched.
  const size_t due = rss::refreshOrder(feeds_, nowOrZero(), rss::kFreshOnOpenSeconds).size();
  refreshScope_ = RefreshScope::Due;
  refreshOnFirstPass_ = due > 0;
  LOG_INF("RSS", "opened: %d feeds (%d due), %d posts, %d read, %d saved", static_cast<int>(feeds_.size()),
          static_cast<int>(due), static_cast<int>(posts_.size()), static_cast<int>(read_.ids().size()),
          static_cast<int>(library_.articles().size()));
  requestUpdate();
}

void RssActivity::onExit() {
  stopPhone();
  Activity::onExit();
  // The radio comes down with the app, unless Developer Mode raised it: see
  // HackerNewsActivity::onExit, whose teardown this is.
  if (WiFi.getMode() != WIFI_MODE_NULL && !devmode::holdsRadio()) {
    WiFi.disconnect(false);
    delay(30);
    silentRestart();
  }
}

// --- The card ------------------------------------------------------------

void RssActivity::loadAll() {
  std::string text;
  feeds_.clear();
  posts_.clear();
  read_.clear();
  // A file that is there and cannot be read -- too big, damaged, or from a
  // newer build -- is left exactly as it is: nothing is written over it this
  // session, so the list it holds is not replaced by an empty one.
  cardRefused_ = false;
  if (onCard(feedsPath_.c_str()) &&
      (!readText(feedsPath_.c_str(), kMaxIndexBytes, text) || !rss::parseFeeds(text, feeds_))) {
    LOG_ERR("RSS", "feeds.tsv is on the card and could not be read; leaving it alone");
    cardRefused_ = true;
  }
  if (onCard(postsPath_.c_str()) &&
      (!readText(postsPath_.c_str(), kMaxIndexBytes, text) || !rss::parsePosts(text, posts_))) {
    LOG_ERR("RSS", "posts.tsv is on the card and could not be read; leaving it alone");
    cardRefused_ = true;
  }
  if (readText(readPath_.c_str(), kMaxIndexBytes, text)) rss::parseRead(text, read_);
  // FORK: a list seeded before ble.32 names the HOOPS origins; point them at
  // their crossplay.asir.dev mirrors, posts and all (RssMirror.h). Once: the
  // saved list then names the mirrors.
  if (!cardRefused_) {
    const int moved = rss::moveFeeds(feeds_, posts_, rss::kHoopsMoves, rss::kHoopsMoveCount);
    if (moved > 0) {
      LOG_INF("RSS", "%s: %d feeds now read through crossplay.asir.dev", profile_.title, moved);
      saveFeeds();
      savePosts();
    }
  }
  // Posts of a feed that is no longer here are not shown, whatever the file
  // says: a feed removed while the card was elsewhere must not linger.
  posts_ = rss::combine(feeds_, posts_, {});
}

bool RssActivity::saveFeeds() {
  if (cardRefused_) return false;
  if (writeText(feedsPath_.c_str(), rss::serializeFeeds(feeds_))) return true;
  LOG_ERR("RSS", "could not write the feeds");
  return false;
}

bool RssActivity::savePosts() {
  if (cardRefused_) return false;
  if (writeText(postsPath_.c_str(), rss::serializePosts(posts_))) return true;
  LOG_ERR("RSS", "could not write the posts");
  return false;
}

void RssActivity::saveRead() {
  if (cardRefused_) return;
  if (!writeText(readPath_.c_str(), rss::serializeRead(read_))) LOG_ERR("RSS", "could not write the read marks");
}

std::string RssActivity::stampPath(const Profile& profile) { return std::string(profile.dir) + "/refreshed.txt"; }

uint32_t RssActivity::readStamp(const Profile& profile) {
  std::string text;
  if (!readText(stampPath(profile).c_str(), 64, text)) return 0;
  return static_cast<uint32_t>(std::strtoul(text.c_str(), nullptr, 10));
}

void RssActivity::writeStamp() {
  if (cardRefused_) return;
  if (!writeText(stampPath(profile_).c_str(), std::to_string(nowOrZero()) + "\n")) {
    LOG_ERR("RSS", "could not write %s", stampPath(profile_).c_str());
  }
}

bool RssActivity::sleepRefreshDue(const Profile& profile) {
  // A list that was never written means the app was never opened (HOOPS seeds
  // on its first open) or never given a feed (RSS): nothing to refresh, and no
  // reason to join anything.
  const std::string feeds = std::string(profile.dir) + "/feeds.tsv";
  if (!onCard(feeds.c_str())) return false;
  std::string text;
  std::vector<rss::Feed> list;
  if (!readText(feeds.c_str(), kMaxIndexBytes, text) || !rss::parseFeeds(text, list) || list.empty()) return false;
  return sleeprefresh::due(nowOrZero(), readStamp(profile));
}

int RssActivity::refreshOnSleep(GfxRenderer& renderer, MappedInputManager& mappedInput, const Profile& profile,
                                const uint32_t deadlineMs) {
  // An instance that is never entered: no onEnter, no render, no input. Only
  // the card and the radio, through the same fetch, parse, keep and write path
  // an opened refresh uses, so the list it leaves is the one the app reads.
  auto self = makeUniqueNoThrow<RssActivity>(renderer, mappedInput, profile);
  if (!self) return 0;
  self->headless_ = true;
  self->deadlineMs_ = deadlineMs;
  // Every feed, longest-unread first, so a deadline that cuts it short leaves
  // the next sleep to start where this one stopped.
  self->refreshScope_ = RefreshScope::All;
  self->loadAll();
  if (self->cardRefused_ || self->feeds_.empty()) return 0;
  return self->refreshAll();
}

void RssActivity::seedDefaultFeeds() {
  // Only a profile that has defaults, only when its folder holds no feed list
  // at all (not an empty one: a reader who removed every feed meant it), and
  // never over a list that is on the card and could not be read.
  if (profile_.defaults == nullptr || profile_.defaultCount <= 0) return;
  if (cardRefused_ || onCard(feedsPath_.c_str()) || !feeds_.empty()) return;
  for (int i = 0; i < profile_.defaultCount && static_cast<int>(feeds_.size()) < rss::kMaxFeeds; ++i) {
    rss::Feed feed;
    feed.url = profile_.defaults[i].url;
    feed.title = profile_.defaults[i].title;
    feeds_.push_back(std::move(feed));
  }
  if (saveFeeds()) {
    LOG_INF("RSS", "%s: seeded %d feeds", profile_.title, static_cast<int>(feeds_.size()));
  }
}

std::string RssActivity::bodyPath(const std::string& id, const rss::Body body) const {
  // The kind is in the name, so a post whose feed starts carrying its whole
  // text is written again rather than read back as the summary it once was.
  return bodiesDir_ + "/" + id + (body == rss::Body::Full ? ".txt" : ".sum");
}

void RssActivity::pruneBodies() {
  // With the lists unreadable, nothing can say which bodies are wanted.
  if (cardRefused_) return;
  // Every body no post points at any more: posts that scrolled out of their
  // feed, feeds that were removed. Listed rather than tracked, so a file left
  // by an interrupted refresh goes too.
  std::vector<std::string> wanted;
  wanted.reserve(posts_.size());
  for (const rss::Post& post : posts_) {
    if (post.body == rss::Body::None) continue;
    const std::string path = bodyPath(post.id, post.body);
    wanted.push_back(path.substr(path.rfind('/') + 1));
  }
  std::sort(wanted.begin(), wanted.end());
  const std::vector<String> files = Storage.listFiles(bodiesDir_.c_str(), rss::kMaxFeeds * rss::kPostsPerFeed * 2 + 64);
  int removed = 0;
  for (const String& name : files) {
    const std::string file(name.c_str());
    if (std::binary_search(wanted.begin(), wanted.end(), file)) continue;
    Storage.remove((bodiesDir_ + "/" + file).c_str());
    ++removed;
  }
  if (removed > 0) LOG_INF("RSS", "pruned %d post files", removed);
}

// --- The radio -----------------------------------------------------------

void RssActivity::ensureConnected(const Pending what) {
  // Asked of the radio every time rather than latched; see HackerNewsActivity.
  if (WiFi.status() == WL_CONNECTED) {
    request(what);
    return;
  }
  afterConnect_ = what;
  // The press that may have been seen this frame belongs to the screen that is
  // about to stop being on top. See HackerNewsActivity::ensureConnected.
  backPressSeen_ = false;
  WiFi.mode(WIFI_STA);
  startActivityForResult(std::make_unique<WifiSelectionActivity>(renderer, mappedInput),
                         [this](const ActivityResult& result) {
                           const Pending what = afterConnect_;
                           afterConnect_ = Pending::None;
                           if (result.isCancelled) {
                             // Declining is not wanting out. The list is still
                             // the one read last time, and it still reads -- and
                             // a post whose feed carried a summary still has
                             // that much to show.
                             LOG_INF("RSS", "no Wi-Fi; showing what is on the card");
                             if (what == Pending::Article) showSummaryOffline();
                             requestUpdate();
                             return;
                           }
                           request(what);
                         });
}

void RssActivity::startRefresh(const RefreshScope scope, const int feed) {
  if (feeds_.empty()) return;
  refreshScope_ = scope;
  refreshFeed_ = feed;
  ensureConnected(Pending::Refresh);
}

void RssActivity::request(const Pending what) {
  if (what == Pending::None) return;
  if (what == Pending::Phone) {
    // Nothing slow: the screen it opens is its own announcement.
    pending_ = what;
    requestUpdate();
    return;
  }
  {
    RenderLock lock(*this);
    pending_ = what;
    phase_ = Phase::Busy;
    busyStoppable_ = false;
    busyMessage_.clear();
    switch (what) {
      case Pending::Refresh:
        busyHeadline_ = "REFRESHING";
        break;
      case Pending::Article:
        busyHeadline_ = "OPENING";
        break;
      default:
        busyHeadline_ = "JOINING";
        break;
    }
  }
  requestUpdate();
}

// --- Refreshing ----------------------------------------------------------

void RssActivity::pumpRefreshInput() {
  // The refresh holds the loop for as long as it runs, so nothing else is
  // sampling input: this is the one place in the app that pumps it, and only
  // while a refresh is in hand (docs/apps/rss.md, input-pump rule).
  mappedInput.update();
  if (mappedInput.wasReleased(MappedInputManager::Button::Back) || mappedInput.wasHomeGesture()) {
    stopRefresh_ = true;
    return;
  }
  int x = 0;
  int y = 0;
  if (!interactionsReady_ || !mappedInput.wasScreenTapped(x, y)) return;
  fui::InputSnapshot input;
  input.touchReleased = true;
  input.touchX = static_cast<int16_t>(x);
  input.touchY = static_cast<int16_t>(y);
  const fui::ActionId action = interactions_.route(input).action;
  if (action == rssui::ActionStopRefresh) stopRefresh_ = true;
  if (action == rssui::ActionSkipFeed && busyCanSkip_) skipFeed_ = true;
}

RssActivity::FetchResult RssActivity::fetchFeed(const std::string& url, const bool probe,
                                                std::vector<std::string>* discovered) {
  // Each post is decided the moment its closing tag arrives: kept or not, and
  // if kept, its words go to the card there and then. Nothing holds the feed.
  struct Sink final : rss::ItemSink {
    RssActivity* self = nullptr;
    std::string url;
    std::string key;
    rss::Keeper keeper;
    // Bodies this read wrote, so one pushed out again by a newer post can go at
    // once. An oldest-first feed keeps every post it reads until the last
    // twenty, and without this each refresh wrote all of them and pruned them.
    std::vector<std::string> written;
    bool onItem(rss::Item& item) override {
      rss::Post post;
      std::string text;
      if (!rss::ingest(item, url, key, post, text)) return !keeper.saturated();
      const std::string id = post.id;
      const rss::Body body = post.body;
      std::string evicted;
      const bool kept = keeper.offer(std::move(post), evicted);
      if (!evicted.empty()) self->dropBodyWrittenNow(evicted, written);
      if (kept && !text.empty()) {
        const std::string path = self->bodyPath(id, body);
        if (Storage.exists(path.c_str())) return !keeper.saturated();
        if (writeText(path.c_str(), text)) {
          written.push_back(id);
        } else {
          LOG_ERR("RSS", "could not keep the words of %s", id.c_str());
        }
      }
      return !keeper.saturated();
    }
  };

  FetchResult result;
  Sink sink;
  sink.self = this;
  sink.url = url;
  sink.key = rss::keyFor(url);
  Storage.ensureDirectoryExists(bodiesDir_.c_str());

  // One reader or the other, never both: each holds an expat parser.
  std::optional<rss::Probe> prober;
  std::optional<rss::FeedParser> parser;
  if (probe) {
    prober.emplace(&sink);
  } else {
    parser.emplace(&sink);
  }
  size_t total = 0;
  bool overLimit = false;
  const uint32_t started = millis();
  const rss::FetchOutcome fetched = rss::fetchStreaming(
      url,
      [&](const uint8_t* data, const size_t length) {
        total += length;
        const bool isFeed = probe ? prober->isFeed() : true;
        if (total > (isFeed ? rss::kMaxFeedBytes : rss::kMaxPageBytes)) {
          overLimit = true;
          return false;
        }
        const char* bytes = reinterpret_cast<const char*>(data);
        return probe ? prober->feed(bytes, length) : parser->feed(bytes, length);
      },
      // Runs while the request connects and waits as well as while it reads,
      // so STOP answers a host that never does.
      [this] { return pollDuringFetch(); });
  if (probe) {
    prober->finish();
  } else {
    parser->finish();
  }
  const rss::FeedParser& read = probe ? prober->parser() : *parser;

  // A feed counts as read when it was one and anything usable came of it: the
  // whole of it, the part before the size limit or a broken tag, or the part
  // before the newest twenty were certain. A refresh stopped by hand mid-feed
  // does not count, so that feed keeps the posts it had and is not marked.
  const bool usable = fetched.complete || overLimit || read.stoppedBySink() || read.items() > 0;
  // FORK: a feed cut by SKIP or its budget is read as far as it came, the way a
  // feed over the size limit is; only a STOP throws the part away.
  result.ok = read.isFeed() && usable && (!fetched.aborted || feedCut_);
  result.status = fetched.status;
  result.title = read.title();
  result.posts = sink.keeper.take();
  if (probe && discovered != nullptr && !prober->isFeed()) {
    for (const std::string& href : prober->links().feeds()) discovered->push_back(rss::resolveUrl(url, href));
  }
  LOG_INF("RSS", "%s: %s, %d items, %d kept, %u bytes, %ums, status %d%s%s%s", url.c_str(),
          read.isFeed() ? "feed" : (probe ? "page" : "not a feed"), read.items(), static_cast<int>(result.posts.size()),
          static_cast<unsigned>(total), static_cast<unsigned>(millis() - started), fetched.status,
          read.malformed() ? ", malformed" : "", overLimit ? ", over the limit" : "",
          !fetched.aborted ? "" : !feedCut_ ? ", stopped" : feedCutByHand_ ? ", skipped" : ", cut at the budget");
  return result;
}

bool RssActivity::pollDuringFetch() {
  // FORK: the feed in hand has had its share. Cut, not stopped: what it sent is
  // kept and the refresh goes on.
  if (feedBudgetMs_ > 0 && millis() - feedStartedMs_ >= feedBudgetMs_) {
    feedCut_ = true;
    feedCutByHand_ = false;
    return true;
  }
  // Asleep: no input to read and nobody to answer. The deadline is the only
  // way out, and it counts as a stop by hand, so the feed in hand keeps the
  // posts it had and is not marked failed.
  if (headless_) {
    if (static_cast<int32_t>(millis() - deadlineMs_) >= 0) stopRefresh_ = true;
    return stopRefresh_;
  }
  if (busyStoppable_) {
    pumpRefreshInput();
    if (skipFeed_ && !stopRefresh_) {
      feedCut_ = true;
      feedCutByHand_ = true;
      return true;
    }
    return stopRefresh_;
  }
  // Adding from the phone: the page keeps being answered, so it can see the
  // reader working rather than a request that hangs.
  if (phase_ == Phase::Phone && server_) server_->handleClient();
  return false;
}

void RssActivity::dropBodyWrittenNow(const std::string& id, std::vector<std::string>& written) {
  const auto at = std::find(written.begin(), written.end(), id);
  if (at == written.end()) return;
  written.erase(at);
  // Written by this read and pointed at by nothing from before it.
  const bool known = std::any_of(posts_.begin(), posts_.end(), [&id](const rss::Post& post) { return post.id == id; });
  if (known) return;
  Storage.remove(bodyPath(id, rss::Body::Full).c_str());
  Storage.remove(bodyPath(id, rss::Body::Summary).c_str());
}

void RssActivity::adopt(const std::vector<rss::Post>& fresh) {
  {
    RenderLock lock(*this);
    posts_ = rss::combine(feeds_, posts_, fresh);
    read_.retainOnly(posts_);
    viewStale_ = true;
    // The row it named has moved.
    selected_ = -1;
  }
  saveFeeds();
  savePosts();
  saveRead();
  pruneBodies();
}

int RssActivity::refreshAll() {
  stopRefresh_ = false;
  const uint32_t now = nowOrZero();
  // FORK: which feeds, in which order (RefreshScope, rss::refreshOrder). The
  // order is longest-unread first, so a refresh cut short by STOP, Back or the
  // sleep deadline is finished by the next one rather than redone from the top.
  std::vector<int> order;
  if (refreshScope_ == RefreshScope::One) {
    if (refreshFeed_ >= 0 && refreshFeed_ < static_cast<int>(feeds_.size())) order.push_back(refreshFeed_);
  } else {
    order = rss::refreshOrder(feeds_, now, refreshScope_ == RefreshScope::Due ? rss::kFreshOnOpenSeconds : 0);
  }
  std::vector<rss::Post> fresh;
  fresh.reserve(order.size() * rss::kPostsPerFeed);
  int answered = 0;
  const int count = static_cast<int>(order.size());
  int failed = 0;
  int cut = 0;
  int skipped = 0;
  // The first few failures, with why, for the notice a refresh that read
  // nothing ends on. A list that only said "NOTHING YET" hid a refresh that
  // had failed nine times.
  std::vector<std::string> why;
  busyCanSkip_ = count > 1;
  for (int i = 0; i < count && !stopRefresh_; ++i) {
    const int index = order[static_cast<size_t>(i)];
    if (headless_) {
      // Nothing is painted: the sleep screen is on the glass and stays there.
      if (static_cast<int32_t>(millis() - deadlineMs_) >= 0) {
        stopRefresh_ = true;
        break;
      }
    } else {
      {
        RenderLock lock(*this);
        phase_ = Phase::Busy;
        busyHeadline_ = "REFRESHING";
        char progress[32];
        std::snprintf(progress, sizeof(progress), "%d of %d", i + 1, count);
        busyMessage_ = feeds_[static_cast<size_t>(index)].title + "\n" + progress;
        busyStoppable_ = true;
      }
      requestUpdateAndWait();
      pumpRefreshInput();
      if (stopRefresh_) break;
    }

    rss::Feed& feed = feeds_[static_cast<size_t>(index)];
    feedStartedMs_ = millis();
    feedBudgetMs_ = rss::kFeedBudgetMs;
    skipFeed_ = false;
    feedCut_ = false;
    feedCutByHand_ = false;
    FetchResult result = fetchFeed(feed.url, false, nullptr);
    const bool wasCut = feedCut_;
    const bool byHand = feedCutByHand_;
    feedBudgetMs_ = 0;
    skipFeed_ = false;
    feedCut_ = false;
    if (stopRefresh_ && !wasCut) {
      // STOP or Back mid-feed: this feed is left exactly as it was, unread and
      // unmarked, so the next refresh starts with it.
      break;
    }
    // Read, failed, cut or skipped: finished with for now, which moves it to
    // the back of the next refresh's order.
    feed.checked = now;
    if (!result.ok) {
      if (wasCut && byHand) {
        // Skipped before anything usable came: not a failure the list should
        // shout about, and its old posts stand.
        ++skipped;
        continue;
      }
      // Not read: a feed that did not answer, or sent nothing usable inside its
      // share, is marked so the feeds list can say so.
      feed.failed = true;
      ++failed;
      if (why.size() < 3) {
        why.push_back(feed.title + ": " +
                      (wasCut ? std::string("nothing usable in ") + std::to_string(rss::kFeedBudgetMs / 1000) + " s"
                              : rss::describeFailure(result.status,
                                                     static_cast<int>((millis() - feedStartedMs_) / 1000))));
      }
      continue;
    }
    if (wasCut) ++cut;
    feed.failed = false;
    // A feed added before it had a name -- its host stands in -- takes the
    // name it gives itself.
    if (!result.title.empty() && feed.title == rss::hostOf(feed.url)) feed.title = result.title;
    rss::settleDates(result.posts, posts_, now);
    ++answered;
    for (rss::Post& post : result.posts) fresh.push_back(std::move(post));
  }
  busyStoppable_ = false;
  busyCanSkip_ = false;
  LOG_INF("RSS", "%s refresh%s (%s): %d of %d feeds read, %d cut short, %d skipped, %d failed%s", profile_.title,
          headless_ ? " on sleep" : "",
          refreshScope_ == RefreshScope::Due ? "due" : refreshScope_ == RefreshScope::All ? "all" : "one", answered,
          count, cut, skipped, failed, stopRefresh_ ? ", stopped" : "");
  // Written even when nothing was read: the checked stamps are the order the
  // next refresh follows.
  adopt(fresh);
  if (answered > 0) writeStamp();
  const bool stoppedByHand = stopRefresh_;
  stopRefresh_ = false;
  refreshScope_ = RefreshScope::Due;
  refreshFeed_ = -1;
  // Asleep there is nobody to tell; a stop by hand is not a failure.
  if (!headless_ && !stoppedByHand && answered == 0 && failed > 0) {
    std::string message = rss::refreshFailureMessage(count, why, failed);
#ifndef SIMULATOR
    // A TLS read that cannot get memory looks like "no answer", so say how much
    // the largest free block was when the refresh ended.
    message += " Largest free block: " + std::to_string(static_cast<unsigned>(ESP.getMaxAllocHeap() / 1024)) + " KB.";
#endif
    showNotice("NO FEEDS READ", message.c_str(), true);
    return answered;
  }
  {
    RenderLock lock(*this);
    phase_ = Phase::List;
  }
  return answered;
}

// --- Input ---------------------------------------------------------------

void RssActivity::loop() {
  if (mappedInput.wasPressed(MappedInputManager::Button::Back)) backPressSeen_ = true;

  if (refreshOnFirstPass_) {
    refreshOnFirstPass_ = false;
    ensureConnected(Pending::Refresh);
    return;
  }

  if (pending_ != Pending::None) {
    const Pending what = pending_;
    pending_ = Pending::None;
    switch (what) {
      case Pending::Refresh:
        refreshAll();
        break;
      case Pending::Article:
        if (!fetchArticle()) {
          showNotice(hn::kUnreachableHeadline, "Could not reach the site. Saved posts still work.", false);
        }
        break;
      case Pending::Phone:
        startPhone();
        break;
      case Pending::AddFeed:
        addFeed();
        break;
      case Pending::None:
        break;
    }
    requestUpdate();
    return;
  }

  if (phase_ == Phase::Phone) servePhone();

  if (backPressSeen_ && mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    backPressSeen_ = false;
    switch (phase_) {
      case Phase::Reading:
      case Phase::Notice:
      case Phase::Busy:
        returnToList();
        return;
      case Phase::Phone:
        stopPhone();
        returnToList();
        return;
      case Phase::List:
        // Back walks out one layer at a time: a narrowed list to the feeds, any
        // other tab to every post, every post out of the app.
        if (feedFilter_ >= 0) {
          showTab(rssui::Tab::Feeds);
        } else if (tab_ != rssui::Tab::All) {
          showTab(rssui::Tab::All);
        } else {
          shelf::leave(renderer, mappedInput);
        }
        return;
    }
  }

  // A vertical swipe pages, the same way round as in Hacker News.
  const MappedInputManager::SwipeDir swipe = mappedInput.wasSwipe();
  const bool next = mappedInput.wasReleased(MappedInputManager::Button::Down) ||
                    mappedInput.wasReleased(MappedInputManager::Button::PageForward) ||
                    swipe == MappedInputManager::SwipeDir::Up;
  const bool prev = mappedInput.wasReleased(MappedInputManager::Button::Up) ||
                    mappedInput.wasReleased(MappedInputManager::Button::PageBack) ||
                    swipe == MappedInputManager::SwipeDir::Down;
  if (next || prev) {
    if (phase_ == Phase::Reading) {
      turnPage(next ? 1 : -1);
      return;
    }
    if (phase_ == Phase::List) {
      pageList(next ? 1 : -1);
      return;
    }
  }

  int tapX = 0;
  int tapY = 0;
  if (!mappedInput.wasScreenTapped(tapX, tapY) || !interactionsReady_) return;
  fui::InputSnapshot input;
  input.touchReleased = true;
  input.touchX = static_cast<int16_t>(tapX);
  input.touchY = static_cast<int16_t>(tapY);
  const fui::ActionEvent event = interactions_.route(input);

  switch (event.action) {
    case rssui::ActionOpenPost:
      if (tab_ == rssui::Tab::Saved) {
        openSaved(event.value);
      } else {
        openPost(event.value);
      }
      break;
    case rssui::ActionOpenFeed:
      openFeed(event.value);
      break;
    case rssui::ActionShowAll:
      showTab(rssui::Tab::All);
      break;
    case rssui::ActionShowFeeds:
      showTab(rssui::Tab::Feeds);
      break;
    case rssui::ActionShowSaved:
      showTab(rssui::Tab::Saved);
      break;
    case rssui::ActionAddFeeds:
      // The phone screen needs the radio, so the picker comes first when it is
      // down; the screen is drawn once there is an address to put in the code.
      ensureConnected(Pending::Phone);
      break;
    case rssui::ActionRefresh:
      // FORK: what the list shows, read again now, fresh or not.
      if (feedFilter_ >= 0) {
        startRefresh(RefreshScope::One, feedFilter_);
      } else {
        startRefresh(RefreshScope::All, -1);
      }
      break;
    case rssui::ActionPhoneDone:
      stopPhone();
      returnToList();
      break;
    case hnui::ActionPagePrev:
      turnPage(-1);
      break;
    case hnui::ActionPageNext:
      turnPage(1);
      break;
    case hnui::ActionSave:
      saveCurrent();
      break;
    case hnui::ActionUnsave:
      unsaveCurrent();
      break;
    case hnui::ActionNoticeBack:
      returnToList();
      break;
    default:
      break;
  }
}

// --- Lists ---------------------------------------------------------------

void RssActivity::showTab(const rssui::Tab tab) {
  {
    RenderLock lock(*this);
    tab_ = tab;
    feedFilter_ = -1;
    topIndex_ = 0;
    selected_ = -1;
    phase_ = Phase::List;
    viewStale_ = true;
  }
  requestUpdate();
}

void RssActivity::openFeed(const int feedIndex) {
  if (feedIndex < 0 || feedIndex >= static_cast<int>(feeds_.size())) return;
  {
    RenderLock lock(*this);
    tab_ = rssui::Tab::Feeds;
    feedFilter_ = feedIndex;
    topIndex_ = 0;
    selected_ = -1;
    viewStale_ = true;
  }
  requestUpdate();
}

int RssActivity::feedIndexForKey(const std::string& key) const {
  for (size_t i = 0; i < feeds_.size(); ++i) {
    if (rss::keyFor(feeds_[i].url) == key) return static_cast<int>(i);
  }
  return -1;
}

std::string RssActivity::siteForSaved(const std::string& url) const {
  // The feed's own name when the post is still in one, which is what the list
  // of every post calls it; the host otherwise.
  for (const rss::Post& post : posts_) {
    if (post.link != url) continue;
    const int feed = feedIndexForKey(post.feed);
    if (feed >= 0) return rss::shortName(feeds_[static_cast<size_t>(feed)].title);
  }
  return url.rfind("rss:", 0) == 0 ? std::string() : rss::hostOf(url);
}

void RssActivity::rebuildView() {
  view_.clear();
  if (tab_ == rssui::Tab::Saved) {
    const int count = static_cast<int>(library_.articles().size());
    view_.reserve(static_cast<size_t>(count));
    // Newest kept first.
    for (int i = count - 1; i >= 0; --i) view_.push_back(i);
  } else if (tab_ == rssui::Tab::Feeds && feedFilter_ < 0) {
    view_.reserve(feeds_.size());
    for (size_t i = 0; i < feeds_.size(); ++i) view_.push_back(static_cast<int>(i));
  } else {
    const std::string key = feedFilter_ >= 0 ? rss::keyFor(feeds_[static_cast<size_t>(feedFilter_)].url) : "";
    view_.reserve(posts_.size());
    for (size_t i = 0; i < posts_.size(); ++i) {
      if (key.empty() || posts_[i].feed == key) view_.push_back(static_cast<int>(i));
    }
  }
  viewStale_ = false;
}

void RssActivity::pageList(const int delta) {
  const int count = static_cast<int>(view_.size());
  if (count <= 0 || visibleRows_ <= 0) return;
  const int pages = shelfui::pageCountFor(count, visibleRows_);
  if (pages <= 1) return;
  topIndex_ = shelfui::pageStep(shelfui::pageFor(topIndex_, visibleRows_), pages, delta) * visibleRows_;
  requestUpdate();
}

// --- Reading -------------------------------------------------------------

int RssActivity::viewAt(const int viewIndex) {
  // render() rebuilds view_ when it is stale, on the render task, so it is read
  // here under the same lock rather than mid-rebuild.
  RenderLock lock(*this);
  if (viewIndex < 0 || viewIndex >= static_cast<int>(view_.size())) return -1;
  return view_[static_cast<size_t>(viewIndex)];
}

void RssActivity::openPost(const int viewIndex) {
  const int index = viewAt(viewIndex);
  if (index < 0 || index >= static_cast<int>(posts_.size())) return;
  const rss::Post& post = posts_[static_cast<size_t>(index)];
  selected_ = viewIndex;
  openPostIndex_ = index;
  readingSaved_ = false;
  // Opened is read, whether or not the words then arrive: the dot answers
  // "have I looked at this", and a page that would not load has been looked at.
  if (read_.add(post.id)) saveRead();
  // The shelf's key: the post's own link, or one made from its id when the
  // feed gave none, so a post with no link can still be kept.
  readerKey_ = post.link.empty() ? "rss:" + post.id : post.link;

  if (post.body == rss::Body::Full) {
    std::string words;
    if (readText(bodyPath(post.id, post.body).c_str(), kMaxBodyBytes, words)) {
      showDocument(post, words, nullptr);
      return;
    }
    LOG_ERR("RSS", "the words of %s are missing from the card", post.id.c_str());
  }
  // The free half of Hacker News's gate: a link that cannot be an article is
  // not fetched.
  if (post.link.empty() || !hn::urlCanBeArticle(post.link)) {
    std::string summary;
    if (post.body == rss::Body::Summary && readText(bodyPath(post.id, post.body).c_str(), kMaxBodyBytes, summary)) {
      showDocument(post, summary, kNoteNotAPage);
      return;
    }
    showNotice("NOT READABLE HERE", "That post is a link to something only a browser can open.", true);
    return;
  }
  ensureConnected(Pending::Article);
}

bool RssActivity::fetchArticle() {
  if (openPostIndex_ < 0 || openPostIndex_ >= static_cast<int>(posts_.size())) return false;
  const rss::Post post = posts_[static_cast<size_t>(openPostIndex_)];
  std::string summary;
  const bool haveSummary =
      post.body == rss::Body::Summary && readText(bodyPath(post.id, post.body).c_str(), kMaxBodyBytes, summary);

  std::string response;
  bool overLimit = false;
  const bool ok = HttpDownloader::fetchUrl(hn::kExtractorPrefix + post.link,
                                           [&response, &overLimit](const uint8_t* data, const size_t len) {
                                             if (response.size() + len > hn::kMaxArticleBytes) {
                                               overLimit = true;
                                               return false;
                                             }
                                             response.append(reinterpret_cast<const char*>(data), len);
                                             return true;
                                           });
  if (!ok && !overLimit) {
    LOG_ERR("RSS", "article fetch failed for %s", post.link.c_str());
    if (haveSummary) {
      showDocument(post, summary, kNoteOffline);
      return true;
    }
    return false;
  }
  const hn::Extracted extracted = hn::splitExtractorResponse(response);
  // The paid half of the gate, Hacker News's own: only counting the prose tells
  // a page from the error sentence a browser-only site answers with.
  if (!hn::readsAsProse(extracted.body)) {
    LOG_INF("RSS", "gate rejected %s (%d prose chars)", post.link.c_str(), hn::proseChars(extracted.body));
    if (haveSummary) {
      showDocument(post, summary, kNoteNotText);
      return true;
    }
    showNotice("NOT READABLE HERE",
               "That page came back with no article in it. Whatever is there needs a browser to see.", true);
    return true;
  }
  std::string words;
  for (const std::string& paragraph : hn::paragraphsFromMarkdown(extracted.body)) {
    if (!words.empty()) words += "\n\n";
    words += paragraph;
  }
  showDocument(post, words, nullptr);
  return true;
}

void RssActivity::showSummaryOffline() {
  if (openPostIndex_ < 0 || openPostIndex_ >= static_cast<int>(posts_.size())) return;
  const rss::Post post = posts_[static_cast<size_t>(openPostIndex_)];
  std::string summary;
  if (post.body != rss::Body::Summary || !readText(bodyPath(post.id, post.body).c_str(), kMaxBodyBytes, summary)) {
    return;
  }
  showDocument(post, summary, kNoteOffline);
}

void RssActivity::showDocument(const rss::Post& post, const std::string& words, const char* note) {
  {
    RenderLock lock(*this);
    // The headline again, because the band cuts a long one; then whose it is and
    // when, which nothing else on the reader says.
    document_ = post.title;
    document_ += "\n\n";
    const int feed = feedIndexForKey(post.feed);
    std::string byline = feed >= 0 ? feeds_[static_cast<size_t>(feed)].title : rss::hostOf(post.link);
    const std::string date = rss::formatDate(post.date);
    if (!date.empty()) byline += byline.empty() ? date : ", " + date;
    if (!byline.empty()) {
      document_ += byline;
      document_ += "\n\n";
    }
    document_ += words;
    if (note != nullptr) {
      document_ += "\n\n";
      document_ += note;
    }
    readerTitle_ = post.title;
    topLine_ = 0;
    lineCount_ = 0;
    visibleLines_ = 0;
    saveFailedNotice_ = false;
    phase_ = Phase::Reading;
  }
  // Every way into the reader paints from here; a path that set the phase
  // and asked for nothing left the list on the panel, taking the next tap.
  requestUpdate();
}

void RssActivity::openSaved(const int viewIndex) {
  const auto& saved = library_.articles();
  const int index = viewAt(viewIndex);
  if (index < 0 || index >= static_cast<int>(saved.size())) return;
  const hn::SavedArticle& article = saved[static_cast<size_t>(index)];
  std::string text;
  if (!library_.readArticle(article, text)) {
    showNotice("NOT THERE", "That post is in the list but its words are missing from the card.", false);
    return;
  }
  {
    RenderLock lock(*this);
    selected_ = viewIndex;
    // Saved exactly as it was shown -- headline, byline and all -- so it is
    // shown again as it is.
    document_ = utf8FoldTypography(text);
    readerTitle_ = article.title;
    readerKey_ = article.url;
    readingSaved_ = true;
    topLine_ = 0;
    lineCount_ = 0;
    visibleLines_ = 0;
    saveFailedNotice_ = false;
    phase_ = Phase::Reading;
  }
  requestUpdate();
}

void RssActivity::saveCurrent() {
  if (readerKey_.empty() || document_.empty()) return;
  bool saved = false;
  {
    // render() asks the library whether this post is kept.
    RenderLock lock(*this);
    saved = library_.save(readerKey_, readerTitle_, document_);
  }
  if (!saved) {
    // Said over the page rather than instead of it; see Hacker News's card #40.
    saveFailedNotice_ = true;
    requestUpdate();
    return;
  }
  saveFailedNotice_ = false;
  viewStale_ = true;
  requestUpdate();
}

void RssActivity::unsaveCurrent() {
  if (readerKey_.empty()) return;
  {
    RenderLock lock(*this);
    saveFailedNotice_ = false;
    library_.remove(readerKey_);
    viewStale_ = true;
    // Removing what you are reading out of the shelf leaves nothing to read.
    if (readingSaved_) {
      readingSaved_ = false;
      phase_ = Phase::List;
      selected_ = -1;
    }
  }
  requestUpdate();
}

void RssActivity::turnPage(const int delta) {
  if (phase_ != Phase::Reading || visibleLines_ == 0) return;
  saveFailedNotice_ = false;
  const uint32_t span = visibleLines_;
  const uint32_t maxTop = lineCount_ > span ? lineCount_ - span : 0;
  if (delta > 0) {
    topLine_ = topLine_ + span > maxTop ? maxTop : topLine_ + span;
  } else {
    topLine_ = topLine_ > span ? topLine_ - span : 0;
  }
  requestUpdate();
}

void RssActivity::returnToList() {
  {
    RenderLock lock(*this);
    phase_ = Phase::List;
    readingSaved_ = false;
    saveFailedNotice_ = false;
    // The dot that went out when the post was opened, and a save or a removal
    // made while reading, both change the rows.
    viewStale_ = true;
  }
  requestUpdate();
}

void RssActivity::showNotice(const char* headline, const char* message, const bool unreadable) {
  {
    RenderLock lock(*this);
    noticeHeadline_ = headline;
    noticeMessage_ = message;
    noticeUnreadable_ = unreadable;
    phase_ = Phase::Notice;
  }
  requestUpdate();
}

// --- The phone -----------------------------------------------------------

void RssActivity::publishToDesk() { desk_.publish(feeds_, posts_); }

bool RssActivity::pointsAtThisReader(const std::string& url) const {
#ifdef SIMULATOR
  // The simulator's address is the host's loopback, which is also where a test
  // server for its feeds runs; nothing there can deadlock on itself.
  (void)url;
  return false;
#else
  if (rss::isLocalAddress(url)) return true;
  const std::string own = std::string(WiFi.localIP().toString().c_str());
  return !own.empty() && rss::hostOf(url) == own;
#endif
}

std::string RssActivity::feedCountLine() const {
  if (feeds_.empty()) return "No feeds yet.";
  char line[24];
  std::snprintf(line, sizeof(line), feeds_.size() == 1 ? "%d feed." : "%d feeds.", static_cast<int>(feeds_.size()));
  return line;
}

void RssActivity::startPhone() {
  // Developer Mode holds port 80 for as long as its toggle is on. Two binds on
  // one port fail in a way that reads as a broken screen, so it yields while
  // this screen is up; every way off this screen goes through stopPhone().
  devmode::pause();
  devPaused_ = true;
  desk_.clear();
  publishToDesk();
  server_ = makeUniqueNoThrow<RssServer>(desk_);
  if (!server_ || !server_->begin()) {
    stopPhone();
    showNotice("NO LUCK", "The reader could not open its web server. Try again in a moment.", false);
    return;
  }
#ifdef SIMULATOR
  // No radio here, so no name and no address to read off one. The page itself
  // really is served, on the host's own port.
  const bool mdnsUp = false;
  const std::string dotted = "127.0.0.1";
#else
  MDNS.end();
  const bool mdnsUp = MDNS.begin(devicehost::mdnsName());
  const std::string dotted = std::string(WiFi.localIP().toString().c_str());
#endif
  // The code carries the address, always; the name depends on a responder
  // that can fail to start. See NotesActivity::startPhone.
  phoneUrl_ = "http://" + dotted + "/r";
  phoneReadable_ = mdnsUp ? std::string("http://") + devicehost::mdnsName() + ".local/r" : phoneUrl_;
  phoneStatus_ = feedCountLine();
  RenderLock lock(*this);
  phase_ = Phase::Phone;
  interactionsReady_ = false;
  requestUpdate();
}

void RssActivity::stopPhone() {
  // An add taken off the page in the same pass as Back or DONE goes with the
  // page, rather than fetching for a screen nobody is on any more.
  if (pending_ == Pending::AddFeed) {
    pending_ = Pending::None;
    desk_.finish(addRequest_.job, false, "The reader left this page.");
  }
  if (server_) {
    server_->stop();
    server_.reset();
#ifndef SIMULATOR
    MDNS.end();
#endif
  }
  desk_.clear();
  if (devPaused_) {
    devPaused_ = false;
    devmode::resume();
  }
}

void RssActivity::servePhone() {
  if (!server_) return;
  for (int i = 0; i < 8 && server_; ++i) server_->handleClient();
  rss::Request next;
  if (!desk_.take(next)) return;
  if (next.kind == rss::Request::Kind::Remove) {
    removeFeed(next);
    return;
  }
  // Adding fetches the feed, which takes seconds, so the screen says so first
  // and the fetch happens on the next pass.
  addRequest_ = next;
  {
    RenderLock lock(*this);
    const std::string host = rss::hostOf(rss::normalizeAddress(next.text));
    phoneStatus_ = "Adding " + (host.empty() ? next.text : host) + "...";
  }
  pending_ = Pending::AddFeed;
  requestUpdate();
}

void RssActivity::removeFeed(const rss::Request& request) {
  const auto at = std::find_if(feeds_.begin(), feeds_.end(),
                               [&request](const rss::Feed& feed) { return feed.url == request.text; });
  if (at == feeds_.end()) {
    desk_.finish(request.job, false, "That feed is not on the reader.");
    return;
  }
  const std::string title = at->title;
  {
    RenderLock lock(*this);
    feeds_.erase(at);
    feedFilter_ = -1;
    if (tab_ == rssui::Tab::Feeds) topIndex_ = 0;
    phoneStatus_ = "Removed " + title + ".";
  }
  // Its posts go with it; adopt() drops the posts of a feed no longer here.
  adopt({});
  publishToDesk();
  desk_.finish(request.job, true, "Removed " + title + ".");
  LOG_INF("RSS", "removed %s", request.text.c_str());
  requestUpdate();
}

void RssActivity::addFeed() {
  const rss::Request job = addRequest_;
  if (!server_) return;
  // The phone is told why in a sentence; the panel says the same sentence,
  // because the person may be looking at either.
  const auto refuse = [this, &job](const std::string& message) {
    desk_.finish(job.job, false, message);
    RenderLock lock(*this);
    phoneStatus_ = message;
  };

  const std::string address = rss::normalizeAddress(job.text);
  if (address.empty()) return refuse("That is not a web address.");
  if (pointsAtThisReader(address)) return refuse("That address is this reader, not a site.");
  if (cardRefused_) return refuse("The feed list on the card could not be read, so nothing was changed.");
  if (static_cast<int>(feeds_.size()) >= rss::kMaxFeeds) {
    return refuse("That is thirty feeds already. Remove one first.");
  }
  const auto known = [this](const std::string& url) {
    return std::any_of(feeds_.begin(), feeds_.end(), [&url](const rss::Feed& feed) { return feed.url == url; });
  };
  if (known(address)) return refuse("That feed is already here.");

  // One request for either kind of address: a feed is read on the spot, a page
  // is read as far as the feed it names.
  std::vector<std::string> discovered;
  std::string feedUrl = address;
  FetchResult result = fetchFeed(address, true, &discovered);
  if (!result.ok && !discovered.empty()) {
    feedUrl = discovered.front();
    if (known(feedUrl)) return refuse("That site's feed is already here.");
    result = fetchFeed(feedUrl, false, nullptr);
  }
  if (!result.ok) {
    const bool answered = result.status >= 200 && result.status < 300;
    return refuse(answered ? kNoFeedThere : "The site did not answer.");
  }

  rss::Feed feed;
  feed.url = feedUrl;
  feed.title = result.title.empty() ? rss::hostOf(feedUrl) : result.title;
  {
    RenderLock lock(*this);
    feeds_.push_back(feed);
  }
  rss::settleDates(result.posts, posts_, nowOrZero());
  adopt(result.posts);
  publishToDesk();
  desk_.finish(job.job, true, "Added " + feed.title + ".");
  LOG_INF("RSS", "added %s as %s with %d posts", job.text.c_str(), feedUrl.c_str(),
          static_cast<int>(result.posts.size()));
  RenderLock lock(*this);
  phoneStatus_ = "Added " + feed.title + ".";
}

// --- Drawing -------------------------------------------------------------

void RssActivity::render(RenderLock&&) {
  renderer.clearScreen();
  const toybox::Faces faces = phase_ == Phase::Reading ? toybox::readerFaces() : toybox::readingFaces();
  fui::GfxRendererTarget target = toybox::makeTarget(renderer, faces);
  const fui::DeviceContext device = target.deviceContext();
  const fui::ThemeTokens& tokens = toybox::themeTokens();
  const fui::InputSnapshot noInput{};
  interactionsReady_ = false;
  toybox::Frame frame(target, device, noInput, interactions_);
  toybox::Screen screen(frame);
  const char* what = "RSS";

  switch (phase_) {
    case Phase::Busy: {
      hnui::NoticeModel model;
      model.band = profile_.title;
      model.headline = busyHeadline_.c_str();
      model.message = busyMessage_.c_str();
      // A refresh can take a while across many feeds, and the left-edge swipe
      // that is Back is not written anywhere, so the screen carries the way
      // out. A single fetch is over before a finger could reach it.
      if (busyStoppable_) {
        model.actionLabel = "STOP";
        model.action = rssui::ActionStopRefresh;
        // FORK: one slow feed no longer holds the rest: SKIP keeps what it
        // sent and goes on.
        if (busyCanSkip_) {
          model.secondaryLabel = "SKIP";
          model.secondaryAction = rssui::ActionSkipFeed;
        }
      }
      // FORK: how much has come and how fast, repainted while it comes.
      const netmeter::View meter = netmeter::snapshot();
      model.meter = &meter;
      hnui::buildNotice(screen, model);
      what = "RSS busy";
      break;
    }

    case Phase::List: {
      if (viewStale_) rebuildView();
      const bool feedsList = tab_ == rssui::Tab::Feeds && feedFilter_ < 0;
      const bool saved = tab_ == rssui::Tab::Saved;
      const int16_t rowHeight = feedsList ? rssui::feedRowHeight(target, tokens) : rssui::postRowHeight(target, tokens);
      const fui::Rect band = feedsList ? rssui::feedsBand(device) : rssui::postsBand(device);
      visibleRows_ = fui::listVisibleRows(band, rowHeight, tokens.listRowGap);
      const int count = static_cast<int>(view_.size());
      if (visibleRows_ > 0) {
        // Onto a page boundary, never onto "the last screenful"; see the
        // same clamp in HackerNewsActivity::render for the bug that cost.
        const int pages = shelfui::pageCountFor(count, visibleRows_);
        const int maxTop = pages > 0 ? (pages - 1) * visibleRows_ : 0;
        topIndex_ = std::min(std::max(topIndex_, 0), maxTop);
      }

      // Only the rows this page shows are built, fitted and handed over.
      const rssui::PageWindow page = rssui::pageWindow(count, visibleRows_, topIndex_);
      const int first = page.first;
      const int window = page.count;
      labels_.assign(static_cast<size_t>(window), std::string());
      values_.assign(static_cast<size_t>(window), std::string());
      items_.assign(static_cast<size_t>(window), fui::ListItem{});
      fui::TextStyle titleStyle = tokens.bodyText;
      titleStyle.maxLines = feedsList ? 1 : 2;
      const fui::TextStyle footnote = rssui::footnoteStyle(tokens);
      const int16_t feedTitleWidth = rssui::feedTitleWidth(target, device, tokens);
      // A post's headline gets whatever its own site name leaves.
      const auto fitPost = [&](const char* title, const std::string& site, const size_t slot) {
        values_[slot] =
            site.empty() ? std::string() : toybox::fitLines(target, site.c_str(), rssui::postSiteWidth(), 1, footnote);
        const int16_t siteWidth =
            values_[slot].empty() ? 0 : target.measureText(footnote.font, values_[slot].c_str(), footnote).width;
        labels_[slot] =
            toybox::fitLines(target, title, rssui::postTitleWidth(device, tokens, siteWidth), 2, titleStyle);
      };
      for (int i = 0; i < window; ++i) {
        const size_t slot = static_cast<size_t>(i);
        const int index = view_[static_cast<size_t>(first + i)];
        fui::ListItem& item = items_[slot];
        item.actionValue = static_cast<int16_t>(first + i);
        if (feedsList) {
          const rss::Feed& feed = feeds_[static_cast<size_t>(index)];
          labels_[slot] = toybox::fitLines(target, feed.title.c_str(), feedTitleWidth, 1, titleStyle);
          const int unread = rss::unreadCount(posts_, read_, rss::keyFor(feed.url));
          if (feed.failed) {
            values_[slot] = "FAILED";
          } else if (unread > 0) {
            values_[slot] = std::to_string(unread);
          }
        } else if (saved) {
          const hn::SavedArticle& article = library_.articles()[static_cast<size_t>(index)];
          fitPost(article.title.c_str(), siteForSaved(article.url), slot);
          item.icon = rssui::readMark();
        } else {
          const rss::Post& post = posts_[static_cast<size_t>(index)];
          // Narrowed to one feed, the band already names the site, so its
          // rows give that room to the headline.
          const int feed = feedFilter_ >= 0 ? -1 : feedIndexForKey(post.feed);
          fitPost(post.title.c_str(),
                  feed >= 0 ? rss::shortName(feeds_[static_cast<size_t>(feed)].title) : std::string(), slot);
          item.icon = read_.contains(post.id) ? rssui::readMark() : rssui::unreadMark();
        }
      }
      // A second pass, because the strings above must stop moving before a
      // ListItem points at them.
      for (int i = 0; i < window; ++i) {
        items_[static_cast<size_t>(i)].label = labels_[static_cast<size_t>(i)].c_str();
        items_[static_cast<size_t>(i)].value = values_[static_cast<size_t>(i)].c_str();
      }

      rssui::ListModel model;
      model.tab = tab_;
      if (feedFilter_ >= 0) {
        bandTitle_ = feeds_[static_cast<size_t>(feedFilter_)].title;
        model.title = bandTitle_.c_str();
        model.narrowed = true;
      } else {
        model.title = feedsList ? "FEEDS" : (saved ? "SAVED" : profile_.title);
      }
      model.items = items_.empty() ? nullptr : items_.data();
      model.count = count;
      model.windowFirst = first;
      model.windowCount = window;
      model.topIndex = topIndex_;
      model.selected = selected_;
      // FORK: the way to read again, on every list that is read from the
      // network. Over one feed it reads that feed; anywhere else, all of them.
      if (!saved && !feeds_.empty()) {
        model.bandActionLabel = "REFRESH";
        model.bandAction = rssui::ActionRefresh;
      }
      if (count == 0) {
        const rssui::Empty empty = rssui::emptyFor(tab_, !feeds_.empty(), feedFilter_ >= 0);
        model.emptyHeadline = empty.headline;
        model.emptyMessage = empty.message;
        model.emptyActionLabel = empty.actionLabel;
        model.emptyAction = empty.action;
      }
      if (feedsList) {
        rssui::buildFeeds(screen, model);
        what = "RSS feeds";
      } else {
        rssui::buildPosts(screen, model);
        what = saved ? "RSS saved" : "RSS posts";
      }
      break;
    }

    case Phase::Reading: {
      const fui::Rect body = hnui::readerBody(device);
      const int16_t lineHeight = target.lineHeight(tokens.bodyText.font);
      visibleLines_ = fui::textAreaVisibleLines(body, lineHeight);
      hnui::ReaderBody bodyText;
      bodyText.text = document_.c_str();
      bodyText.style = tokens.bodyText;
      bodyText.wrap = &wrap_;
      lineCount_ = hnui::readerLineCount(target, device, bodyText);
      const uint32_t measured = lineCount_;
      const uint32_t pages = visibleLines_ > 0 ? (lineCount_ + visibleLines_ - 1) / visibleLines_ : 1;
      const uint32_t page = visibleLines_ > 0 ? topLine_ / visibleLines_ + 1 : 1;
      std::snprintf(pageLabel_, sizeof(pageLabel_), "%lu/%lu", static_cast<unsigned long>(page),
                    static_cast<unsigned long>(pages < 1 ? 1 : pages));

      hnui::ReaderModel model;
      model.title = readerTitle_.c_str();
      model.topLine = topLine_;
      model.pageLabel = pageLabel_;
      model.hasSwap = false;
      model.canPagePrev = topLine_ > 0;
      model.canPageNext = lineCount_ > topLine_ + visibleLines_;
      model.canSave = !readerKey_.empty();
      model.saved = model.canSave && library_.contains(readerKey_);
      model.saveNotice = saveFailedNotice_ ? "Not saved: the card is full." : nullptr;
      lineCount_ = hnui::buildReader(screen, model, bodyText);
      if (lineCount_ != measured) requestUpdate();
      what = "RSS reader";
      break;
    }

    case Phase::Notice: {
      hnui::NoticeModel model;
      model.band = profile_.title;
      model.headline = noticeHeadline_.c_str();
      model.message = noticeMessage_.c_str();
      model.mark = noticeUnreadable_ ? &icon_unreadable_32 : nullptr;
      // Every notice here goes back to the list: there are no comments to
      // offer the way Hacker News's unreadable notice does.
      const hnui::NoticeControl control = hnui::noticeControl(false);
      model.actionLabel = control.label;
      model.action = control.action;
      hnui::buildNotice(screen, model);
      what = "RSS notice";
      break;
    }

    case Phase::Phone: {
      rssui::PhoneModel model;
      model.url = phoneUrl_.c_str();
      model.readable = phoneReadable_.c_str();
      model.status = phoneStatus_.c_str();
      const fui::Rect qr = rssui::buildPhone(screen, model);
      QrUtils::drawQrCode(renderer, Rect{qr.x, qr.y, qr.width, qr.height}, phoneUrl_);
      what = "RSS phone";
      break;
    }
  }

  interactionsReady_ = true;
  toybox::reportOverflow(interactions_, what);
  const auto labels = mappedInput.mapLabels("Back", "", "Up", "Down");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer();
}
