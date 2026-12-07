# Same declaration as lib/BlePageTurner/test, so the first one wins either way:
# ArduinoJson 7.4.2 as pinned in platformio.ini, headers only.
FetchContent_Declare(arduinojson GIT_REPOSITORY https://github.com/bblanchon/ArduinoJson.git GIT_TAG v7.4.2
                     SOURCE_SUBDIR no-build)
FetchContent_MakeAvailable(arduinojson)
add_library(book_sync_manifest_arduinojson INTERFACE)
target_include_directories(book_sync_manifest_arduinojson SYSTEM INTERFACE ${arduinojson_SOURCE_DIR}/src)

add_executable(BookSyncManifestTest
  BookSyncManifestTest.cpp
  ${REPO_ROOT}/src/util/BookSyncManifest.cpp
  ${REPO_ROOT}/src/util/UrlUtils.cpp
)

target_include_directories(BookSyncManifestTest PRIVATE
  ${REPO_ROOT}/src/util
)

target_link_libraries(BookSyncManifestTest PRIVATE
  crosspoint_test_common
  book_sync_manifest_arduinojson
  GTest::gtest_main
)

gtest_discover_tests(BookSyncManifestTest)
