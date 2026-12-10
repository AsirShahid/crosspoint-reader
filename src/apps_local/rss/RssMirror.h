#pragma once

// FORK (2.1.0-ble.32): HOOPS reads its feeds through crossplay.asir.dev.
//
// The X4 Pro asks every server for 2 KB TLS records (max_fragment_length,
// SecureClient.cpp). None of the HOOPS origins agree, so each sends 16 KB
// records, and decrypting one needs a ~17 KB contiguous buffer. Inside HOOPS
// the largest free block is 2 to 6 KB (device log, 2026-12-10: "block 6/3/2 KB,
// free 9 KB", "16 KB records"), so every feed stalled after its first few KB
// and later connections timed out with the radio still associated. GitHub and
// crosspoint.asir.dev agree to 2 KB records, which is why Check for Updates and
// Sync Books were fast from the same spot. crossplay.asir.dev agrees too.
//
// The server (hoops-feed-enrichment/mirror_feeds.py, every 20 minutes) fetches
// each origin, keeps its newest 20 items byte for byte (guids, links and
// content:encoded unchanged, so post ids and read marks carry over) and serves
// it with a Content-Length. The Bluesky feed was already served there, with the
// text of its images, as /feeds/lloyd.xml.
//
// A list seeded before ble.32 names the origins. moveFeeds() points those rows
// at their mirrors once, when the list is loaded, and takes their posts along.

#include <algorithm>
#include <string>
#include <vector>

#include "RssCore.h"

namespace rss {

struct FeedMove {
  const char* from;  // the origin a list may still name
  const char* to;    // its mirror
};

// The slugs are the server's FEEDS keys in mirror_feeds.py; change both together.
inline constexpr FeedMove kHoopsMoves[] = {
    {"https://wp.theringer.com/topic/nba/feed/", "https://crossplay.asir.dev/feeds/hoops/ringer.xml"},
    {"https://www.teamziller.com/rss/", "https://crossplay.asir.dev/feeds/hoops/ziller.xml"},
    {"https://www.basketballpoetry.com/feed", "https://crossplay.asir.dev/feeds/hoops/basketballpoetry.xml"},
    {"https://abovetherim1.substack.com/feed", "https://crossplay.asir.dev/feeds/hoops/abovetherim.xml"},
    {"https://hardwoodparoxysm.substack.com/feed", "https://crossplay.asir.dev/feeds/hoops/hardwoodparoxysm.xml"},
    {"https://feeds.simplecast.com/vaGXFJKO", "https://crossplay.asir.dev/feeds/hoops/lockedon.xml"},
    {"https://bsky.app/profile/did:plc:v6dbf7zrv2iauhimhtyzkbtc/rss", "https://crossplay.asir.dev/feeds/lloyd.xml"},
    {"https://www.postingandtoasting.com/rss/index.xml",
     "https://crossplay.asir.dev/feeds/hoops/postingandtoasting.xml"},
    {"https://knicksfilmschool.substack.com/feed", "https://crossplay.asir.dev/feeds/hoops/knicksfilmschool.xml"},
};
inline constexpr int kHoopsMoveCount = static_cast<int>(sizeof(kHoopsMoves) / sizeof(kHoopsMoves[0]));

// Points every feed whose url is a `from` in `moves` at its `to`, and its posts
// with it (Post::feed is keyFor(url)). Title and failed stay; checked goes to 0
// so the first refresh after the move reads it, whatever the origin last did.
// When the mirror is already in the list, the origin's row goes and its posts
// join the mirror's. Returns how many feeds moved.
inline int moveFeeds(std::vector<Feed>& feeds, std::vector<Post>& posts, const FeedMove* moves, const int count) {
  int moved = 0;
  for (int m = 0; m < count; ++m) {
    const std::string from = moves[m].from;
    const std::string to = moves[m].to;
    auto origin = std::find_if(feeds.begin(), feeds.end(), [&](const Feed& f) { return f.url == from; });
    if (origin == feeds.end()) continue;
    const std::string oldKey = keyFor(from);
    const std::string newKey = keyFor(to);
    for (Post& post : posts) {
      if (post.feed == oldKey) post.feed = newKey;
    }
    const bool mirrorListed =
        std::any_of(feeds.begin(), feeds.end(), [&](const Feed& f) { return f.url == to; });
    if (mirrorListed) {
      feeds.erase(origin);
    } else {
      origin->url = to;
      origin->checked = 0;
    }
    ++moved;
  }
  return moved;
}

}  // namespace rss
