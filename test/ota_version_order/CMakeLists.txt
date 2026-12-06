add_executable(OtaVersionOrderTest
  OtaVersionOrderTest.cpp
)

target_include_directories(OtaVersionOrderTest PRIVATE
  ${REPO_ROOT}/src/network
)

target_link_libraries(OtaVersionOrderTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)

gtest_discover_tests(OtaVersionOrderTest)
