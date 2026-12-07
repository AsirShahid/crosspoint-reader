#include "BookSyncManifest.h"

#include <ArduinoJson.h>

#include "UrlUtils.h"

namespace booksync {

namespace {

// Splits on '/', dropping empty and "." segments, rejecting ".." that would climb out.
bool normalizeInto(std::string_view path, std::string& out) {
  out.clear();
  size_t i = 0;
  bool wroteAny = false;
  while (i <= path.size()) {
    size_t start = i;
    while (i < path.size() && path[i] != '/') i++;
    std::string_view seg = path.substr(start, i - start);
    // FAT drops leading and trailing spaces from a name, so a book called " - Title.epub" lands on the
    // card as "- Title.epub". Compare and write it that way, or it is downloaded again on every sync.
    while (!seg.empty() && seg.front() == ' ') seg.remove_prefix(1);
    while (!seg.empty() && seg.back() == ' ') seg.remove_suffix(1);
    if (seg.empty() || seg == ".") {
      // skip
    } else if (seg == "..") {
      return false;
    } else {
      if (wroteAny) out += '/';
      out += seg;
      wroteAny = true;
    }
    i++;  // step over '/'
  }
  return wroteAny;
}

}  // namespace

bool normalizeBookPath(std::string_view path, std::string& out) {
  if (path.size() > 512) return false;
  if (!normalizeInto(path, out)) return false;
  // A book path is a file, never a directory marker.
  return !out.empty() && out.back() != '/';
}

ParseError parseManifest(std::string_view json, Manifest& out) {
  out = Manifest{};
  JsonDocument doc;
  const auto err = deserializeJson(doc, json.data(), json.size());
  if (err != DeserializationError::Ok) return ParseError::NotJson;

  if (!doc.is<JsonObjectConst>()) return ParseError::NotJson;
  JsonObjectConst root = doc.as<JsonObjectConst>();

  // Version is required: it is the only thing that lets a future firmware change the shape.
  const int version = root["v"] | 0;
  if (version != 1) return version == 0 ? ParseError::NotJson : ParseError::BadVersion;
  out.version = version;

  JsonArrayConst books = root["books"].as<JsonArrayConst>();
  if (books.isNull()) return ParseError::NotJson;
  if (books.size() > MAX_MANIFEST_BOOKS) return ParseError::TooLarge;

  out.books.reserve(books.size());
  for (JsonObjectConst b : books) {
    ManifestBook book;
    book.id = b["id"] | "";
    const std::string rawPath = b["path"] | "";
    if (book.id.empty() || rawPath.empty()) continue;  // unusable entry, skip it
    if (!normalizeBookPath(rawPath, book.path)) continue;
    book.title = b["title"] | "";
    book.author = b["author"] | "";
    book.url = b["url"] | "";
    const long long bytes = b["bytes"] | 0LL;
    book.bytes = bytes > 0 ? static_cast<size_t>(bytes) : 0;
    out.books.push_back(std::move(book));
  }
  return ParseError::Ok;
}

std::vector<PendingBook> pendingBooks(const Manifest& manifest, const std::vector<std::string>& present,
                                      const std::string& root, const bool force, const size_t maxBooks) {
  std::vector<PendingBook> pending;
  pending.reserve(manifest.books.size());
  for (const auto& book : manifest.books) {
    if (!force) {
      bool found = false;
      for (const auto& p : present) {
        if (p == book.path) {
          found = true;
          break;
        }
      }
      if (found) continue;
    }
    std::string dest = root;
    if (!dest.empty() && dest.back() != '/') dest += '/';
    dest += book.path;
    pending.push_back(PendingBook{&book, std::move(dest)});
    if (maxBooks != 0 && pending.size() >= maxBooks) break;
  }
  return pending;
}

std::string downloadUrl(const ManifestBook& book, const std::string& manifestUrl) {
  if (manifestUrl.empty()) return {};
  // buildUrl keeps an absolute url, puts a "/..." url on the manifest's host and appends anything
  // else to the manifest URL. It also leaves existing %XX escapes alone, so an id the server already
  // percent-encoded is not encoded twice.
  return UrlUtils::buildUrl(manifestUrl, book.url.empty() ? book.path : book.url);
}

std::string transferPath(const ManifestBook& book) {
  std::string path = book.url;
  const size_t scheme = path.find("://");
  if (scheme != std::string::npos) {
    const size_t slash = path.find('/', scheme + 3);
    if (slash == std::string::npos) return {};
    path.erase(0, slash);
  }
  if (path.rfind("/inbox/", 0) != 0 || path.find("..") != std::string::npos) return {};
  return path;
}

SyncSummary summarize(const Manifest& manifest, const std::vector<std::string>& present) {
  SyncSummary s;
  s.total = manifest.books.size();
  for (const auto& book : manifest.books) {
    bool found = false;
    for (const auto& p : present) {
      if (p == book.path) {
        found = true;
        break;
      }
    }
    if (found) {
      s.present++;
    } else {
      s.missing++;
    }
  }
  return s;
}

}  // namespace booksync
