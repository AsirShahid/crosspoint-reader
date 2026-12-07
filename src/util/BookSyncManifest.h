#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

// Book Sync: the server-side manifest and the local diff.
//
// The reader keeps a manifest URL (e.g. https://crosspoint.asir.dev/inbox/manifest). The server
// answers a flat JSON object describing every book it can offer:
//
//   {"v":1,"books":[{"id":"<stable key>","path":"Author/Title.epub","title":"...","author":"...",
//                    "url":"https://.../books/<key>.epub","bytes":1234}]}
//
// A sync fetches that manifest, compares it with what is already on the SD card, and downloads the
// books that are missing. This module owns the parsing and the comparison only, so both are
// testable on the host without a network or a card.

namespace booksync {

// One book the server offers.
struct ManifestBook {
  std::string id;     // stable, dedupe/download key
  std::string path;   // path relative to the sync folder, e.g. "Author/Title.epub"
  std::string title;  // display only; may be empty
  std::string author; // display only; may be empty
  std::string url;    // absolute download URL; empty when it must be built from the manifest base
  size_t bytes = 0;   // 0 when the server did not say
};

struct Manifest {
  int version = 0;
  std::vector<ManifestBook> books;
};

// Hard caps: the manifest is streamed into memory in one piece, so a hostile or broken server must
// not be able to make the reader allocate without bound.
constexpr size_t MAX_MANIFEST_BOOKS = 512;
constexpr size_t MAX_MANIFEST_BYTES = 256 * 1024;

enum class ParseError {
  Ok,
  NotJson,     // unparsable or missing the expected members
  BadVersion,  // a version this firmware does not understand
  TooLarge,    // more than MAX_MANIFEST_BOOKS entries
};

// Parses a manifest body. Books without a usable id or path are skipped rather than failing the
// whole manifest: one bad entry must not block a sync of the rest.
ParseError parseManifest(std::string_view json, Manifest& out);

// Normalises a book path for comparison: forward slashes, no leading "./" or "/", no "..".
// Returns false when the result is unusable (empty, or still climbing out of the tree).
bool normalizeBookPath(std::string_view path, std::string& out);

// What a sync has to do for one manifest book.
struct PendingBook {
  const ManifestBook* book;
  std::string destPath;  // absolute on-SD destination
};

// Compares the manifest against the set of paths already present under `root`.
// `present` holds normalised paths relative to root. Books whose destination is already there are
// skipped; `force` ignores that and returns every book.
// Returns the entries in manifest order, capped at maxBooks (0 = no cap).
std::vector<PendingBook> pendingBooks(const Manifest& manifest, const std::vector<std::string>& present,
                                      const std::string& root, bool force, size_t maxBooks);

// The URL a Wi-Fi sync downloads `book` from. A manifest url may be absolute ("https://host/..."),
// server-relative ("/inbox/book/<id>", what crosspoint.asir.dev sends) or empty, in which case the
// book's path is taken relative to the manifest. `manifestUrl` is the absolute URL the manifest was
// fetched from. A server-relative url must be resolved against that host: handed to the HTTP client
// as written it has no host and the download fails before a request is made.
std::string downloadUrl(const ManifestBook& book, const std::string& manifestUrl);

// The path a phone relay is asked to fetch for `book` over Bluetooth. The relay only accepts
// server-relative paths under /inbox/, so an absolute url is reduced to its path. Empty when the book
// has no url or its path is outside /inbox/: such a book cannot be relayed.
std::string transferPath(const ManifestBook& book);

// Human-readable one-line result for the sync screen, e.g. "3 new, 12 up to date".
struct SyncSummary {
  size_t total = 0;
  size_t missing = 0;
  size_t present = 0;
};
SyncSummary summarize(const Manifest& manifest, const std::vector<std::string>& present);

}  // namespace booksync
