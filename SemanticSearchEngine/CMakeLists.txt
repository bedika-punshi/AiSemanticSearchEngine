cmake_minimum_required(VERSION 3.20)

project(SemanticSearchEngine LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

option(SSE_BUILD_TESTS "Build unit tests" ON)
set(SSE_SANITIZE "" CACHE STRING "Sanitizer to enable: address | thread | undefined | (empty)")

if(SSE_SANITIZE STREQUAL "address")
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=address,undefined)
elseif(SSE_SANITIZE STREQUAL "thread")
    add_compile_options(-fsanitize=thread -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=thread)
elseif(SSE_SANITIZE STREQUAL "undefined")
    add_compile_options(-fsanitize=undefined -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=undefined)
endif()

list(APPEND CMAKE_PREFIX_PATH /opt/homebrew /opt/homebrew/opt/libpq /usr/local)

include(cmake/ThirdParty.cmake)

# ---------------------------------------------------------------- FAISS
find_path(FAISS_INCLUDE_DIR NAMES faiss/Index.h REQUIRED)
find_library(FAISS_LIBRARY NAMES faiss REQUIRED)
message(STATUS "FAISS: ${FAISS_LIBRARY}")
# FAISS HNSW headers include <omp.h>; AppleClang needs Homebrew's keg-only libomp for it.
find_path(OMP_INCLUDE_DIR NAMES omp.h HINTS /opt/homebrew/opt/libomp/include /usr/local/opt/libomp/include)
if(NOT OMP_INCLUDE_DIR)
    set(OMP_INCLUDE_DIR "")
endif()

# ---------------------------------------------------------------- libpq
find_path(POSTGRES_INCLUDE_DIR NAMES libpq-fe.h
    HINTS /opt/homebrew/opt/libpq/include /usr/include/postgresql REQUIRED)
find_library(POSTGRES_LIBRARY NAMES pq HINTS /opt/homebrew/opt/libpq/lib REQUIRED)

# ---------------------------------------------------------------- Crow + Asio (header-only)
find_path(ASIO_INCLUDE_DIR NAMES asio.hpp REQUIRED)
find_path(CROW_INCLUDE_DIR NAMES crow.h)
if(NOT CROW_INCLUDE_DIR)
    include(FetchContent)
    FetchContent_Declare(crow
        URL https://github.com/CrowCpp/Crow/archive/refs/tags/v1.3.3.tar.gz
        URL_HASH SHA256=b18621bd69f851f2df288fac715785ff8e4d0d468b99fc930cb2ff45a26c4ca6)
    FetchContent_Populate(crow)
    set(CROW_INCLUDE_DIR "${crow_SOURCE_DIR}/include")
endif()
message(STATUS "Crow: ${CROW_INCLUDE_DIR}")

find_package(Threads REQUIRED)

# ---------------------------------------------------------------- DOCX: libzip (BSD-3) + pugixml (MIT)
find_package(libzip CONFIG QUIET)
if(TARGET libzip::zip)
    set(SSE_ZIP_TARGET libzip::zip)
else()
    find_path(LIBZIP_INCLUDE_DIR NAMES zip.h REQUIRED)
    find_library(LIBZIP_LIBRARY NAMES zip REQUIRED)
    add_library(sse_libzip INTERFACE)
    target_include_directories(sse_libzip INTERFACE ${LIBZIP_INCLUDE_DIR})
    target_link_libraries(sse_libzip INTERFACE ${LIBZIP_LIBRARY})
    set(SSE_ZIP_TARGET sse_libzip)
endif()
find_package(pugixml CONFIG REQUIRED)

# ---------------------------------------------------------------- ICU (Unicode License) for the tokenizer
if(APPLE AND NOT ICU_ROOT)
    file(GLOB _icu_candidates /opt/homebrew/opt/icu4c* /usr/local/opt/icu4c*)
    if(_icu_candidates)
        list(GET _icu_candidates 0 ICU_ROOT)
    endif()
endif()
find_package(ICU REQUIRED COMPONENTS uc data)
find_package(nlohmann_json CONFIG REQUIRED)

# ---------------------------------------------------------------- OpenSSL (SHA-256)
if(APPLE AND NOT OPENSSL_ROOT_DIR AND EXISTS /opt/homebrew/opt/openssl@3)
    set(OPENSSL_ROOT_DIR /opt/homebrew/opt/openssl@3)
endif()
find_package(OpenSSL REQUIRED COMPONENTS Crypto)

# ---------------------------------------------------------------- core library
file(GLOB_RECURSE SSE_SOURCES CONFIGURE_DEPENDS src/*.cpp)
list(REMOVE_ITEM SSE_SOURCES "${CMAKE_SOURCE_DIR}/src/main.cpp")

add_library(sse_core STATIC ${SSE_SOURCES})
target_include_directories(sse_core PUBLIC include)
target_include_directories(sse_core SYSTEM PUBLIC
    ${FAISS_INCLUDE_DIR} ${POSTGRES_INCLUDE_DIR} ${CROW_INCLUDE_DIR} ${ASIO_INCLUDE_DIR} ${OMP_INCLUDE_DIR})
target_compile_definitions(sse_core PUBLIC ASIO_STANDALONE)
target_compile_options(sse_core PRIVATE -Wall -Wextra)
target_link_libraries(sse_core PUBLIC
    sse::onnxruntime ${FAISS_LIBRARY} ${POSTGRES_LIBRARY} ${SSE_ZIP_TARGET} pugixml::pugixml ICU::uc ICU::data nlohmann_json::nlohmann_json OpenSSL::Crypto Threads::Threads)
if(SSE_ENABLE_PDF)
    target_link_libraries(sse_core PUBLIC sse::pdfium)
endif()

set(SSE_RUNTIME_LIB_DIRS "${SSE_ORT_LIB_DIR}" "${SSE_PDFIUM_LIB_DIR}")
set(CMAKE_INSTALL_RPATH "$ORIGIN/../lib;@loader_path/../lib")

add_executable(search_engine src/main.cpp)
target_link_libraries(search_engine PRIVATE sse_core)
set_target_properties(search_engine PROPERTIES BUILD_RPATH "${SSE_RUNTIME_LIB_DIRS}")

install(TARGETS search_engine RUNTIME DESTINATION bin)


add_executable(embed_bench tools/embed_bench.cpp)
target_link_libraries(embed_bench PRIVATE sse_core)
set_target_properties(embed_bench PROPERTIES BUILD_RPATH "${SSE_RUNTIME_LIB_DIRS}")

if(SSE_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
