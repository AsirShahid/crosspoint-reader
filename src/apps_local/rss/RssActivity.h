#pragma once

// RSS: the sites you read, newest first, as text.
//
// ---------------------------------------------------------------------------
// The shape of it, and the decisions worth knowing.
//
// 1. Feeds are read when the app opens, over Wi-Fi. FORK: and behind the
//    sleep screen when Refresh Apps On Sleep is on and the list is six hours
//    old (refreshOnSleep, SleepRefresh.h); never on a timer wake. What was read
//    last time is on the card, so the list opens with no radio at all and the
//    refresh only replaces it.
//
//    FORK, 2026-12-10: opening reads only the feeds not read in the last half
//    hour (rss::kFreshOnOpenSeconds), longest-unread first, so a refresh that
//    was stopped carries on where it stopped instead of starting over at the
//    top. The REFRESH chip on the band reads every feed (or the one feed the
//    list is narrowed to) on demand. Each feed gets rss::kFeedBudgetMs; one
//    still trickling in after that is cut, its posts so far kept, and SKIP on
//    the waiting screen does the same by hand. The waiting screen draws the
//    download meter (network/NetMeter.h).
//
// 2. A post the feed carried whole is read off the card. A post the feed only
//    linked to goes through the same text extractor Hacker News uses, and the
//    same readability gate decides whether what came back is an article. When
//    it is not, the feed's own summary is what there is.
//
// 3. Feeds are added from a phone, the way Notes takes its typing: the reader
//    joins Wi-Fi, serves one page, and shows a QR code. The phone page asks;
//    this activity answers from its own loop (RssDesk.h says why).
//
// 4. No server of ours and no account. The reader fetches each feed from its
//    own site, and nothing else is involved but the extractor in (2).
//
// The three-way split every app here uses: RssCore and RssFeed are the rules
// and the parsing (host-tests/rss), RssScreens lays out (host-tests/ui), and
// this file keeps what needs hardware: the radio, the card and the panel.
// ---------------------------------------------------------------------------

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "../../activities/Activity.h"
#include "../hackernews/HackerNewsLibrary.h"
#include "../ui/ToyboxFormat.h"
#include "../ui/ToyboxScreen.h"
#include "../ui/ToyboxWrappedText.h"
#include "RssCore.h"
#include "RssDesk.h"
#include "RssScreens.h"

class RssServer;

class RssActivity final : public Activity {
 public:
  // FORK: one engine, more than one shelf row. A profile is everything that
  // tells one reading list from another: its own folder on the card (feeds,
  // posts, read marks, saved shelf), the word in its band, and the feeds it
  // starts with. RSS starts empty and is filled from a phone; Hoops starts
  // with a curated basketball list, seeded once, the first time its folder has
  // no feed list. After that the list is the reader's own: removing a seeded
  // feed sticks, and nothing re-adds it.
  struct DefaultFeed {
    const char* url;
    const char* title;
  };
  struct Profile {
    const char* dir;    // "/.crosspoint/rss"; everything this list keeps is under it
    const char* title;  // the band on the posts list: "RSS", "HOOPS"
    const DefaultFeed* defaults;
    int defaultCount;
  };
  static const Profile kRssProfile;
  static const Profile kHoopsProfile;

  // Out of line, both of them, because the server is only declared here.
  RssActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const Profile& profile = kRssProfile);
  ~RssActivity() override;

  static std::unique_ptr<Activity> create(GfxRenderer& renderer, MappedInputManager& mappedInput);
  static std::unique_ptr<Activity> createHoops(GfxRenderer& renderer, MappedInputManager& mappedInput);

  // FORK: Refresh Apps On Sleep (SleepRefreshCore.h). Whether this profile has
  // feeds on the card and its last refresh is old enough. Reads two small files
  // and touches no radio, so the sleep path can ask before joining anything.
  static bool sleepRefreshDue(const Profile& profile);
  // Every feed of `profile`, refreshed with no screen and no input: nothing is
  // drawn (the sleep screen is on the glass and must stay), and the only way it
  // stops early is `deadlineMs` (a millis() value). Returns the feeds read.
  static int refreshOnSleep(GfxRenderer& renderer, MappedInputManager& mappedInput, const Profile& profile,
                            uint32_t deadlineMs);

  void onEnter() override;
  void loop() override;
  void onExit() override;
  void render(RenderLock&&) override;
  // Not while a refresh or a fetch is under way, and not while a phone may be
  // talking to the page: a reader that sleeps mid-sentence looks broken.
  bool preventAutoSleep() override { return phase_ == Phase::Busy || phase_ == Phase::Phone; }
  bool skipLoopDelay() override { return phase_ == Phase::Phone; }
  // Every wait here is a download or the join before one.
  bool drawsNetMeter() const override { return phase_ == Phase::Busy; }

 private:
  enum class Phase : uint8_t {
    Busy,     // a refresh, an article, or adding a feed
    List,     // posts, feeds or saved, by tab_
    Reading,  // one post
    Notice,   // a refusal, with a way back
    Phone,    // the QR code and the page behind it
  };
  // What the next loop pass does. Set alongside a repaint so the work starts
  // after the screen announcing it is on the panel.
  enum class Pending : uint8_t { None, Refresh, Article, Phone, AddFeed };
  // FORK: which feeds the next refresh reads. Due: those not read in the last
  // half hour (opening the app). All: every feed (the REFRESH chip, and the
  // sleep refresh). One: refreshFeed_ only (the chip over a narrowed list).
  enum class RefreshScope : uint8_t { Due, All, One };

  // --- The radio -------------------------------------------------------
  // Runs `what` once the radio is up, raising the picker first when it is not.
  // Declining the picker leaves things as they were: the list still reads.
  void ensureConnected(Pending what);
  void request(Pending what);
  // FORK: a refresh of `scope`, joining Wi-Fi first when it is down.
  void startRefresh(RefreshScope scope, int feed);

  // --- Feeds -----------------------------------------------------------
  void loadAll();
  bool saveFeeds();
  bool savePosts();
  void saveRead();
  // Every feed, one after another, in this one loop pass, painting between
  // them. Back or STOP ends it after the feed in hand; what was read stands.
  // Headless (refreshOnSleep), it paints nothing, reads no input and stops at
  // the deadline instead. Returns the feeds read.
  int refreshAll();
  struct FetchResult {
    bool ok = false;
    int status = 0;
    std::string title;
    std::vector<rss::Post> posts;
  };
  // One feed read off the socket into posts and body files. `probe` reads an
  // address that may be a page instead, and fills `discovered` with the feeds
  // the page names.
  FetchResult fetchFeed(const std::string& url, bool probe, std::vector<std::string>* discovered);
  // Folds freshly read posts into the list (rss::combine), then writes the
  // feeds, the posts and the read marks, and drops bodies nothing points at.
  void adopt(const std::vector<rss::Post>& fresh);
  void pruneBodies();
  // While a feed downloads: pumps input for STOP during a refresh, serves the
  // phone page during an add. True abandons the download.
  bool pollDuringFetch();
  // A body this read wrote and a newer post has pushed out again.
  void dropBodyWrittenNow(const std::string& id, std::vector<std::string>& written);
  // Pumps input while a refresh holds the loop, and answers Back, Home and a
  // tap on STOP. See docs/apps/rss.md for why this one place may do that.
  void pumpRefreshInput();

  // --- Lists -----------------------------------------------------------
  void showTab(rssui::Tab tab);
  void openFeed(int feedIndex);
  // The rows of whatever the list is showing, as indices: into posts_ for a
  // posts list, into feeds_ for the feeds, into the saved shelf for saved.
  void rebuildView();
  void pageList(int delta);
  int feedIndexForKey(const std::string& key) const;
  std::string siteForSaved(const std::string& url) const;

  // --- Reading ---------------------------------------------------------
  // The row a tap named, as an index into posts_ or the saved shelf; -1 when it
  // names nothing.
  int viewAt(int viewIndex);
  void openPost(int viewIndex);
  bool fetchArticle();
  void showDocument(const rss::Post& post, const std::string& words, const char* note);
  // The post being opened, from its feed's summary, when the radio was
  // declined: what there is, said to be all there is.
  void showSummaryOffline();
  void openSaved(int viewIndex);
  void saveCurrent();
  void unsaveCurrent();
  void turnPage(int delta);
  void returnToList();
  void showNotice(const char* headline, const char* message, bool unreadable);
  std::string bodyPath(const std::string& id, rss::Body body) const;

  // --- The phone -------------------------------------------------------
  void startPhone();
  void stopPhone();
  void servePhone();
  void addFeed();
  void removeFeed(const rss::Request& request);
  void publishToDesk();
  // An address that would have the reader fetch from itself (see
  // rss::isLocalAddress), or its own address on the network.
  bool pointsAtThisReader(const std::string& url) const;
  std::string feedCountLine() const;

  // A profile with defaults and no feed list on the card: write the defaults
  // as the list. Once, because the list it writes is then on the card.
  void seedDefaultFeeds();

  // When this profile last read at least one feed, Unix seconds (0 = never or
  // no trusted clock then), in <dir>/refreshed.txt. Written by every refresh,
  // opened or asleep, so opening the app resets the sleep-refresh interval.
  static std::string stampPath(const Profile& profile);
  static uint32_t readStamp(const Profile& profile);
  void writeStamp();

  // Set only by refreshOnSleep, on an instance that is never entered.
  bool headless_ = false;
  uint32_t deadlineMs_ = 0;

  // --- State -----------------------------------------------------------
  const Profile& profile_;
  // The profile's files, made once from profile_.dir.
  const std::string feedsPath_;
  const std::string postsPath_;
  const std::string readPath_;
  const std::string bodiesDir_;
  std::vector<rss::Feed> feeds_;
  std::vector<rss::Post> posts_;
  rss::ReadSet read_;
  hn::Library library_;

  rssui::Tab tab_ = rssui::Tab::All;
  // The feed the posts list is narrowed to, or -1 for every feed.
  int feedFilter_ = -1;
  std::vector<int> view_;
  bool viewStale_ = true;
  int topIndex_ = 0;
  int visibleRows_ = 0;
  // The row last opened in the list on screen, drawn inverted, or -1.
  int selected_ = -1;
  // The strings the list window draws, owned here because fui::ListItem holds
  // pointers. Rebuilt every paint for the rows on the page and no others.
  std::vector<std::string> labels_;
  std::vector<std::string> values_;
  std::vector<freeink::ui::ListItem> items_;
  std::string bandTitle_;

  // The post being read.
  int openPostIndex_ = -1;
  std::string document_;
  toybox::WrappedText wrap_;
  std::string readerTitle_;
  // The saved shelf's key for what is on screen: the post's link, or an
  // address made from its id when the feed gave it none.
  std::string readerKey_;
  bool readingSaved_ = false;
  bool saveFailedNotice_ = false;
  uint32_t topLine_ = 0;
  uint32_t lineCount_ = 0;
  uint16_t visibleLines_ = 0;
  static constexpr int kPageLabelCap = 2 * toybox::kULongChars + toybox::literalChars("/") + 1;
  char pageLabel_[kPageLabelCap] = "";

  std::string noticeHeadline_;
  std::string noticeMessage_;
  bool noticeUnreadable_ = false;

  std::string busyHeadline_;
  std::string busyMessage_;
  bool busyStoppable_ = false;
  bool stopRefresh_ = false;
  // FORK: the refresh's scope, and the feed in hand's share of it. A cut is a
  // fetch ended by SKIP (by hand) or by the budget; either way the posts read
  // so far are kept and the refresh goes on to the next feed, which a STOP
  // does not.
  RefreshScope refreshScope_ = RefreshScope::Due;
  int refreshFeed_ = -1;
  bool busyCanSkip_ = false;
  bool skipFeed_ = false;
  bool feedCut_ = false;
  bool feedCutByHand_ = false;
  uint32_t feedStartedMs_ = 0;
  uint32_t feedBudgetMs_ = 0;  // 0: none (adding a feed is not a refresh)

  Phase phase_ = Phase::List;
  Pending pending_ = Pending::None;
  Pending afterConnect_ = Pending::None;
  // Opening on a refresh is asked for in the first loop pass, not in onEnter,
  // because the picker is an activity and onEnter is too early to start one.
  bool refreshOnFirstPass_ = false;
  // See HackerNewsActivity: a Back RELEASE only means "go back" when this
  // activity also saw the press, because the picker acts on the press.
  bool backPressSeen_ = false;

  // A list on the card that is there and could not be read. Nothing is written
  // over it for as long as this app is open.
  bool cardRefused_ = false;

  rss::Desk desk_;
  std::unique_ptr<RssServer> server_;
  bool devPaused_ = false;
  std::string phoneUrl_;
  std::string phoneReadable_;
  std::string phoneStatus_;
  rss::Request addRequest_;

  toybox::Interactions interactions_;
  bool interactionsReady_ = false;
};
