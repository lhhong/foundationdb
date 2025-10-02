cmake_minimum_required(VERSION 3.13)

project(googlecloudstorage-download)

include(ExternalProject)

# Find OpenSSL for passing to ExternalProject
if (APPLE AND EXISTS /opt/homebrew/opt/openssl@3)
  set(OPENSSL_ROOT_FOR_GCS /opt/homebrew/opt/openssl@3)
elseif(OPENSSL_ROOT_DIR)
  set(OPENSSL_ROOT_FOR_GCS ${OPENSSL_ROOT_DIR})
else()
  # Try to find it
  find_package(OpenSSL QUIET)
  if(OPENSSL_FOUND)
    get_filename_component(OPENSSL_ROOT_FOR_GCS ${OPENSSL_INCLUDE_DIR} DIRECTORY)
  endif()
endif()

ExternalProject_Add(googlecloudstorage
  GIT_REPOSITORY    https://github.com/googleapis/google-cloud-cpp.git
  GIT_TAG           v2.30.0
  GIT_SHALLOW       TRUE
  SOURCE_DIR        "${CMAKE_CURRENT_BINARY_DIR}/googlecloudstorage-src"
  BINARY_DIR        "${CMAKE_CURRENT_BINARY_DIR}/googlecloudstorage-build"
  INSTALL_DIR       "${CMAKE_CURRENT_BINARY_DIR}/googlecloudstorage-install"
  CMAKE_ARGS        
    "-DCMAKE_BUILD_TYPE=Release"
    "-DBUILD_TESTING=OFF"
    "-DGOOGLE_CLOUD_CPP_ENABLE=storage"
    "-DOPENSSL_ROOT_DIR=${OPENSSL_ROOT_FOR_GCS}"
    "-DCMAKE_PREFIX_PATH=${OPENSSL_ROOT_FOR_GCS}"
    "-DCMAKE_INSTALL_PREFIX=${CMAKE_CURRENT_BINARY_DIR}/googlecloudstorage-install"
  BUILD_COMMAND     ${CMAKE_COMMAND} --build .
  INSTALL_COMMAND   ${CMAKE_COMMAND} --build . --target install
)
