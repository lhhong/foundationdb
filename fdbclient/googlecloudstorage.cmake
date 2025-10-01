cmake_minimum_required(VERSION 3.13)

project(googlecloudstorage-download)

include(ExternalProject)

# Download nlohmann/json header-only library
ExternalProject_Add(nlohmann_json
  URL               https://github.com/nlohmann/json/releases/download/v3.11.2/json.hpp
  DOWNLOAD_NO_EXTRACT TRUE
  SOURCE_DIR        ""
  CONFIGURE_COMMAND ""
  BUILD_COMMAND     ""
  INSTALL_COMMAND   ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/deps/include/nlohmann && 
                    ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_BINARY_DIR}/googlecloudstorage-download/nlohmann_json-prefix/src/json.hpp ${CMAKE_CURRENT_BINARY_DIR}/deps/include/nlohmann/json.hpp
  TEST_COMMAND      ""
)

# Build crc32c dependency
ExternalProject_Add(crc32c
  GIT_REPOSITORY    https://github.com/google/crc32c.git
  GIT_TAG           1.1.2
  GIT_SHALLOW       TRUE
  SOURCE_DIR        "${CMAKE_CURRENT_BINARY_DIR}/crc32c-src"
  BINARY_DIR        "${CMAKE_CURRENT_BINARY_DIR}/crc32c-build"
  CMAKE_ARGS        -DCMAKE_BUILD_TYPE=Release
                    -DCRC32C_BUILD_TESTS=OFF
                    -DCRC32C_BUILD_BENCHMARKS=OFF
                    -DCMAKE_POSITION_INDEPENDENT_CODE=ON
                    -DCMAKE_INSTALL_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/deps
                    -DCMAKE_POLICY_VERSION_MINIMUM=3.5
  TEST_COMMAND      ""
)

# Build Google Cloud C++ with proper dependency paths
ExternalProject_Add(googlecloudstorage
  DEPENDS           nlohmann_json crc32c
  GIT_REPOSITORY    https://github.com/googleapis/google-cloud-cpp.git
  GIT_TAG           v2.16.0
  GIT_SHALLOW       TRUE
  SOURCE_DIR        "${CMAKE_CURRENT_BINARY_DIR}/googlecloudstorage-src"
  BINARY_DIR        "${CMAKE_CURRENT_BINARY_DIR}/googlecloudstorage-build"
  CMAKE_ARGS        -DCMAKE_BUILD_TYPE=Release
                    -DGOOGLE_CLOUD_CPP_ENABLE_EXAMPLES=OFF
                    -DGOOGLE_CLOUD_CPP_ENABLE_TESTING=OFF
                    -DBUILD_TESTING=OFF
                    -DGOOGLE_CLOUD_CPP_ENABLE=storage
                    -DCMAKE_CXX_STANDARD=17
                    -DGOOGLE_CLOUD_CPP_ENABLE_WERROR=OFF
                    -DGOOGLE_CLOUD_CPP_ENABLE_CCACHE=OFF
                    -DGOOGLE_CLOUD_CPP_ENABLE_CLANG_TIDY=OFF
                    -DGOOGLE_CLOUD_CPP_ENABLE_DOXYGEN=OFF
                    -DGOOGLE_CLOUD_CPP_ENABLE_CXX_EXCEPTIONS=ON
                    -DCMAKE_POSITION_INDEPENDENT_CODE=ON
                    -DCMAKE_PREFIX_PATH=${CMAKE_CURRENT_BINARY_DIR}/deps
                    -DCMAKE_INCLUDE_PATH=${CMAKE_CURRENT_BINARY_DIR}/deps/include
                    -DGOOGLE_CLOUD_CPP_NLOHMANN_JSON_HEADER=${CMAKE_CURRENT_BINARY_DIR}/deps/include/nlohmann/json.hpp
                    -DGOOGLE_CLOUD_CPP_ENABLE_MACOS_OPENSSL_CHECK=OFF
  BUILD_COMMAND     ${CMAKE_COMMAND} --build . --config Release --target google-cloud-cpp::storage
  INSTALL_COMMAND   ""
  TEST_COMMAND      ""
)
