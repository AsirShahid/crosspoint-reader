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

}  // namespace
