cmake_minimum_required(VERSION 3.13)

project(googlecloudstorage-download)

include(ExternalProject)
ExternalProject_Add(googlecloudstorage
  GIT_REPOSITORY    https://github.com/googleapis/google-cloud-cpp.git
  GIT_TAG           v2.30.0
  SOURCE_DIR        "${CMAKE_CURRENT_BINARY_DIR}/googlecloudstorage-src"
  BINARY_DIR        "${CMAKE_CURRENT_BINARY_DIR}/googlecloudstorage-build"
  CMAKE_ARGS        "-DCMAKE_BUILD_TYPE=Release"
                    "-DBUILD_TESTING=OFF"
                    "-DGOOGLE_CLOUD_CPP_ENABLE=storage"
                    "-DGOOGLE_CLOUD_CPP_ENABLE_MACOS_OPENSSL_CHECK=OFF"
                    "-DCMAKE_INSTALL_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/googlecloudstorage-install"
  CONFIGURE_COMMAND ""
  BUILD_COMMAND     ""
  INSTALL_COMMAND   ""
  TEST_COMMAND      ""
  BUILD_BYPRODUCTS  "${CMAKE_CURRENT_BINARY_DIR}/libgoogle-cloud-cpp-storage.a"
)
