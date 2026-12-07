#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "BookSyncManifest.h"

namespace {

using booksync::Manifest;
using booksync::ParseError;

TEST(BookSyncManifest, ParsesAWellFormedManifest) {
  const char* json = R"({"v":1,"books":[
    {"id":"a1","path":"Sanderson/Wind and Truth.epub","title":"Wind and Truth","author":"Brandon Sanderson",
     "url":"https://example.test/a1.epub","bytes":44300000},
    {"id":"b2","path":"Habits/Atomic Habits.epub"}
  ]})";
  Manifest m;
  ASSERT_EQ(booksync::parseManifest(json, m), ParseError::Ok);
  ASSERT_EQ(m.books.size(), 2u);
  EXPECT_EQ(m.version, 1);
  EXPECT_EQ(m.books[0].id, "a1");
  EXPECT_EQ(m.books[0].path, "Sanderson/Wind and Truth.epub");
  EXPECT_EQ(m.books[0].title, "Wind and Truth");
  EXPECT_EQ(m.books[0].author, "Brandon Sanderson");
  EXPECT_EQ(m.books[0].url, "https://example.test/a1.epub");
  EXPECT_EQ(m.books[0].bytes, 44300000u);
  // Optional fields default rather than failing the entry.
  EXPECT_EQ(m.books[1].url, "");
  EXPECT_EQ(m.books[1].bytes, 0u);
}

TEST(BookSyncManifest, RejectsUnparsableAndWrongShape) {
  Manifest m;
  EXPECT_EQ(booksync::parseManifest("not json", m), ParseError::NotJson);
  EXPECT_EQ(booksync::parseManifest("[]", m), ParseError::NotJson);
  // Missing "v" is not a version this firmware can trust.
  EXPECT_EQ(booksync::parseManifest(R"({"books":[]})", m), ParseError::NotJson);
  // Present but empty books is fine: a server with nothing to offer.
  EXPECT_EQ(booksync::parseManifest(R"({"v":1,"books":[]})", m), ParseError::Ok);
  EXPECT_TRUE(m.books.empty());
}

TEST(BookSyncManifest, RejectsAnUnknownVersion) {
  Manifest m;
  EXPECT_EQ(booksync::parseManifest(R"({"v":2,"books":[]})", m), ParseError::BadVersion);
}

TEST(BookSyncManifest, SkipsUnusableEntriesInsteadOfFailing) {
  const char* json = R"({"v":1,"books":[
    {"path":"no-id.epub"},
    {"id":"no-path"},
    {"id":"escape","path":"../../etc/passwd"},
    {"id":"good","path":"A/B.epub"}
  ]})";
  Manifest m;
  ASSERT_EQ(booksync::parseManifest(json, m), ParseError::Ok);
  ASSERT_EQ(m.books.size(), 1u);
  EXPECT_EQ(m.books[0].id, "good");
}

TEST(BookSyncManifest, RejectsTooManyBooks) {
  std::string json = R"({"v":1,"books":[)";
  for (size_t i = 0; i < booksync::MAX_MANIFEST_BOOKS + 1; i++) {
    if (i) json += ',';
    json += R"({"id":"x","path":"a.epub"})";
  }
  json += "]}";
  Manifest m;
  EXPECT_EQ(booksync::parseManifest(json, m), ParseError::TooLarge);
}

TEST(BookSyncNormalizePath, StripsLeadingAndRepeatedSlashes) {
  std::string out;
  ASSERT_TRUE(booksync::normalizeBookPath("/A//B.epub", out));
  EXPECT_EQ(out, "A/B.epub");
  ASSERT_TRUE(booksync::normalizeBookPath("./A/./B.epub", out));
  EXPECT_EQ(out, "A/B.epub");
}

TEST(BookSyncNormalizePath, RefusesToClimbOutOfTheTree) {
  std::string out;
  EXPECT_FALSE(booksync::normalizeBookPath("A/../../etc/passwd", out));
  EXPECT_FALSE(booksync::normalizeBookPath("..", out));
  EXPECT_FALSE(booksync::normalizeBookPath("", out));
  EXPECT_FALSE(booksync::normalizeBookPath("/", out));
}

TEST(BookSyncPending, OnlyMissingBooksArePending) {
  const char* json = R"({"v":1,"books":[
    {"id":"a","path":"A.epub"},{"id":"b","path":"dir/B.epub"},{"id":"c","path":"C.epub"}
  ]})";
  Manifest m;
  ASSERT_EQ(booksync::parseManifest(json, m), ParseError::Ok);

  const std::vector<std::string> present = {"A.epub", "C.epub"};
  const auto pending = booksync::pendingBooks(m, present, "/Books", false, 0);
  ASSERT_EQ(pending.size(), 1u);
  EXPECT_EQ(pending[0].book->id, "b");
  EXPECT_EQ(pending[0].destPath, "/Books/dir/B.epub");
}

TEST(BookSyncPending, ForceReturnsEverythingAndRespectsTheCap) {
  const char* json = R"({"v":1,"books":[
    {"id":"a","path":"A.epub"},{"id":"b","path":"B.epub"},{"id":"c","path":"C.epub"}
  ]})";
  Manifest m;
  ASSERT_EQ(booksync::parseManifest(json, m), ParseError::Ok);

  const std::vector<std::string> present = {"A.epub", "B.epub", "C.epub"};
  EXPECT_TRUE(booksync::pendingBooks(m, present, "/Books", false, 0).empty());

  const auto forced = booksync::pendingBooks(m, present, "/Books", true, 0);
  ASSERT_EQ(forced.size(), 3u);

  const auto capped = booksync::pendingBooks(m, present, "/Books", true, 2);
  ASSERT_EQ(capped.size(), 2u);
  EXPECT_EQ(capped[0].book->id, "a");
  EXPECT_EQ(capped[1].book->id, "b");
}

TEST(BookSyncPending, RootWithoutTrailingSlashGetsOne) {
  const char* json = R"({"v":1,"books":[{"id":"a","path":"A.epub"}]})";
  Manifest m;
  ASSERT_EQ(booksync::parseManifest(json, m), ParseError::Ok);
  const auto pending = booksync::pendingBooks(m, {}, "/Books", false, 0);
  ASSERT_EQ(pending.size(), 1u);
  EXPECT_EQ(pending[0].destPath, "/Books/A.epub");
}

TEST(BookSyncPending, NestedPathUnderRootKeepsItsFolders) {
  const char* json = R"({"v":1,"books":[{"id":"a","path":"Author/Title.epub"}]})";
  Manifest m;
  ASSERT_EQ(booksync::parseManifest(json, m), ParseError::Ok);

  // SD root: exactly one leading slash, never a doubled one.
  const auto root = booksync::pendingBooks(m, {}, "/", false, 0);
  ASSERT_EQ(root.size(), 1u);
  EXPECT_EQ(root[0].destPath, "/Author/Title.epub");

  // A named folder: the folder, then the manifest's own subfolders.
  const auto named = booksync::pendingBooks(m, {}, "/Books", false, 0);
  ASSERT_EQ(named.size(), 1u);
  EXPECT_EQ(named[0].destPath, "/Books/Author/Title.epub");
}

TEST(BookSyncSummary, CountsMissingAndPresent) {
  const char* json = R"({"v":1,"books":[
    {"id":"a","path":"A.epub"},{"id":"b","path":"B.epub"},{"id":"c","path":"C.epub"}
  ]})";
  Manifest m;
  ASSERT_EQ(booksync::parseManifest(json, m), ParseError::Ok);
  const auto s = booksync::summarize(m, {"A.epub"});
  EXPECT_EQ(s.total, 3u);
  EXPECT_EQ(s.present, 1u);
  EXPECT_EQ(s.missing, 2u);
}

// What crosspoint.asir.dev really sends: a server-relative url with a percent-encoded id. Over
// Wi-Fi this used to reach the HTTP client as written, with no host, and every download failed.
TEST(BookSyncManifest, DownloadUrlPutsAServerRelativeUrlOnTheManifestHost) {
  booksync::ManifestBook b;
  b.id = "Adrian Tchaikovsky|Children of Memory|Children of Memory - Adrian Tchaikovsky.epub";
  b.path = "Adrian Tchaikovsky/Children of Memory/Children of Memory - Adrian Tchaikovsky.epub";
  b.url = "/inbox/book/Adrian%20Tchaikovsky%7CChildren%20of%20Memory%7CChildren%20of%20Memory%20-%20Adrian%20Tchaikovsky.epub";
  EXPECT_EQ(booksync::downloadUrl(b, "https://crosspoint.asir.dev/inbox/manifest"),
            "https://crosspoint.asir.dev/inbox/book/Adrian%20Tchaikovsky%7CChildren%20of%20Memory%7CChildren%20of%20Memory%20-%20Adrian%20Tchaikovsky.epub");
}

TEST(BookSyncManifest, DownloadUrlKeepsAnAbsoluteUrlAndItsEscapes) {
  booksync::ManifestBook b;
  b.id = "x";
  b.path = "A/x.epub";
  b.url = "https://crosspoint.asir.dev/inbox/book/A%7Cx.epub";
  EXPECT_EQ(booksync::downloadUrl(b, "https://other.example/inbox/manifest"),
            "https://crosspoint.asir.dev/inbox/book/A%7Cx.epub");
}

TEST(BookSyncManifest, DownloadUrlIsAlwaysAbsoluteOrEmpty) {
  booksync::ManifestBook b;
  b.id = "x";
  b.path = "Author/Some Title.epub";
  // No url: the path hangs off the manifest URL, spaces escaped.
  const std::string fromPath = booksync::downloadUrl(b, "https://host.example/inbox/manifest");
  EXPECT_EQ(fromPath.rfind("https://host.example/", 0), 0u);
  EXPECT_EQ(fromPath.find(' '), std::string::npos);
  // Without a manifest URL there is nothing to resolve against.
  b.url = "/inbox/book/x";
  EXPECT_EQ(booksync::downloadUrl(b, ""), "");
}

TEST(BookSyncManifest, TransferPathIsServerRelativeUnderInbox) {
  booksync::ManifestBook b;
  b.id = "x";
  b.path = "A/x.epub";
  b.url = "/inbox/book/A%7Cx.epub";
  EXPECT_EQ(booksync::transferPath(b), "/inbox/book/A%7Cx.epub");
  // An absolute url is cut down to the path the relay accepts.
  b.url = "https://crosspoint.asir.dev/inbox/book/A%7Cx.epub";
  EXPECT_EQ(booksync::transferPath(b), "/inbox/book/A%7Cx.epub");
  // Anything the relay would refuse is not asked for.
  b.url = "https://crosspoint.asir.dev/other/x.epub";
  EXPECT_EQ(booksync::transferPath(b), "");
  b.url = "/inbox/../secret";
  EXPECT_EQ(booksync::transferPath(b), "");
  b.url = "https://crosspoint.asir.dev";
  EXPECT_EQ(booksync::transferPath(b), "");
  b.url = "";
  EXPECT_EQ(booksync::transferPath(b), "");
}

// The live manifest shape end to end: parse, then every book has a URL a client can open.
TEST(BookSyncManifest, EveryParsedBookGetsAnOpenableUrlAndARelayPath) {
  const char* json = R"({"v":1,"books":[
    {"id":"A|T|T - A.epub","path":"A/T/T - A.epub","source":"mirror","title":"T",
     "url":"/inbox/book/A%7CT%7CT%20-%20A.epub","bytes":930581},
    {"id":"B|U|U - B.epub","path":"B/U/U - B.epub","source":"edition","title":"U",
     "url":"https://crosspoint.asir.dev/inbox/book/B%7CU%7CU%20-%20B.epub","bytes":21714}
  ]})";
  Manifest m;
  ASSERT_EQ(booksync::parseManifest(json, m), ParseError::Ok);
  ASSERT_EQ(m.books.size(), 2u);
  for (const auto& book : m.books) {
    const std::string url = booksync::downloadUrl(book, "https://crosspoint.asir.dev/inbox/manifest");
    EXPECT_EQ(url.rfind("https://crosspoint.asir.dev/inbox/book/", 0), 0u) << url;
    EXPECT_EQ(booksync::transferPath(book).rfind("/inbox/book/", 0), 0u);
  }
}

}  // namespace

// FAT drops leading and trailing spaces, so the manifest path must be compared the way it lands on the
// card. A path with a leading space used to be downloaded again on every sync.
TEST(BookSyncManifestTest, NormalizeDropsLeadingAndTrailingSpacesPerSegment) {
  std::string out;
  ASSERT_TRUE(booksync::normalizeBookPath("MoonReader/attachments/ - So Long and Thanks for All the Fish.epub", out));
  EXPECT_EQ(out, "MoonReader/attachments/- So Long and Thanks for All the Fish.epub");
  ASSERT_TRUE(booksync::normalizeBookPath(" Author /Title .epub", out));
  EXPECT_EQ(out, "Author/Title .epub");
}
