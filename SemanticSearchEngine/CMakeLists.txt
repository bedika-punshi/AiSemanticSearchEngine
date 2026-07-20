cmake_minimum_required(VERSION 3.16)

project(SemanticSearchEngine)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include_directories(include)

# Find ONNX Runtime headers
find_path(ONNXRUNTIME_INCLUDE_DIR
    NAMES onnxruntime_cxx_api.h
    HINTS
        /opt/homebrew/include/onnxruntime
        /opt/homebrew/include
        /usr/local/include/onnxruntime
        /usr/local/include
        /opt/homebrew/Cellar/onnxruntime/1.27.1/include/onnxruntime
    PATH_SUFFIXES onnxruntime
)

# Find ONNX Runtime library
find_library(ONNXRUNTIME_LIBRARY
    NAMES onnxruntime
    HINTS
        /opt/homebrew/lib
        /usr/local/lib
        /opt/homebrew/Cellar/onnxruntime/1.27.1/lib
)

if(NOT ONNXRUNTIME_INCLUDE_DIR OR NOT ONNXRUNTIME_LIBRARY)
    message(FATAL_ERROR "ONNX Runtime not found! Please install it via Homebrew: brew install onnxruntime")
endif()

message(STATUS "Found ONNX Runtime headers: ${ONNXRUNTIME_INCLUDE_DIR}")
message(STATUS "Found ONNX Runtime library: ${ONNXRUNTIME_LIBRARY}")

include_directories(${ONNXRUNTIME_INCLUDE_DIR})
# Include parent directory to ensure header dependencies resolve properly
get_filename_component(ONNXRUNTIME_PARENT_INCLUDE_DIR "${ONNXRUNTIME_INCLUDE_DIR}" DIRECTORY)
include_directories(${ONNXRUNTIME_PARENT_INCLUDE_DIR})

# Find FAISS headers
find_path(FAISS_INCLUDE_DIR
    NAMES faiss/Index.h
    HINTS
        /opt/homebrew/include
        /usr/local/include
        /opt/homebrew/Cellar/faiss/1.14.3/include
)

# Find FAISS library
find_library(FAISS_LIBRARY
    NAMES faiss
    HINTS
        /opt/homebrew/lib
        /usr/local/lib
        /opt/homebrew/Cellar/faiss/1.14.3/lib
)

if(NOT FAISS_INCLUDE_DIR OR NOT FAISS_LIBRARY)
    message(FATAL_ERROR "FAISS not found! Please install it via Homebrew: brew install faiss")
endif()

message(STATUS "Found FAISS headers: ${FAISS_INCLUDE_DIR}")
message(STATUS "Found FAISS library: ${FAISS_LIBRARY}")

include_directories(${FAISS_INCLUDE_DIR})

# Find PostgreSQL libpq headers
find_path(POSTGRES_INCLUDE_DIR
    NAMES libpq-fe.h
    HINTS
        /opt/homebrew/opt/libpq/include
        /opt/homebrew/include
        /usr/local/opt/libpq/include
        /usr/local/include
)

# Find PostgreSQL libpq library
find_library(POSTGRES_LIBRARY
    NAMES pq
    HINTS
        /opt/homebrew/opt/libpq/lib
        /opt/homebrew/lib
        /usr/local/opt/libpq/lib
        /usr/local/lib
)

if(NOT POSTGRES_INCLUDE_DIR OR NOT POSTGRES_LIBRARY)
    message(FATAL_ERROR "PostgreSQL client library (libpq) not found! Please install it via Homebrew: brew install libpq")
endif()

message(STATUS "Found PostgreSQL headers: ${POSTGRES_INCLUDE_DIR}")
message(STATUS "Found PostgreSQL library: ${POSTGRES_LIBRARY}")

include_directories(${POSTGRES_INCLUDE_DIR})

# Find Crow headers
find_path(CROW_INCLUDE_DIR
    NAMES crow.h
    HINTS
        /opt/homebrew/include
        /usr/local/include
)
if(NOT CROW_INCLUDE_DIR)
    message(FATAL_ERROR "Crow headers not found! Please install via: brew install crow")
endif()
message(STATUS "Found Crow headers: ${CROW_INCLUDE_DIR}")
include_directories(${CROW_INCLUDE_DIR})

# Find Asio headers
find_path(ASIO_INCLUDE_DIR
    NAMES asio.hpp
    HINTS
        /opt/homebrew/include
        /usr/local/include
)
if(NOT ASIO_INCLUDE_DIR)
    message(FATAL_ERROR "Asio headers not found! Please install via: brew install asio")
endif()
message(STATUS "Found Asio headers: ${ASIO_INCLUDE_DIR}")
include_directories(${ASIO_INCLUDE_DIR})

# Add ASIO_STANDALONE definition to bypass Boost dependency
add_definitions(-DASIO_STANDALONE)

# Find Threads package
find_package(Threads REQUIRED)

file(GLOB_RECURSE SOURCES
    src/*.cpp
)

add_executable(search_engine ${SOURCES})
target_link_libraries(search_engine PRIVATE ${ONNXRUNTIME_LIBRARY} ${FAISS_LIBRARY} ${POSTGRES_LIBRARY} Threads::Threads)