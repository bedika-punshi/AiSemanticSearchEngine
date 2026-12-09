# Pinned, checksum-verified downloads of prebuilt third-party binaries.
# Everything lands in ${CMAKE_SOURCE_DIR}/third_party/_downloads (git-ignored).

set(SSE_DOWNLOAD_DIR "${CMAKE_SOURCE_DIR}/third_party/_downloads")

# sse_fetch_archive(<name> <url> <sha256> <out_var>) -> sets <out_var> to the extracted top directory
function(sse_fetch_archive name url sha256 out_var)
    set(archive "${SSE_DOWNLOAD_DIR}/${name}.tgz")
    set(dest "${SSE_DOWNLOAD_DIR}/${name}")
    if(NOT EXISTS "${dest}/.complete")
        message(STATUS "Downloading ${name} from ${url}")
        file(DOWNLOAD "${url}" "${archive}" EXPECTED_HASH SHA256=${sha256} SHOW_PROGRESS STATUS st)
        list(GET st 0 code)
        if(NOT code EQUAL 0)
            message(FATAL_ERROR "Download of ${name} failed: ${st}")
        endif()
        file(REMOVE_RECURSE "${dest}")
        file(MAKE_DIRECTORY "${dest}")
        file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${dest}")
        file(WRITE "${dest}/.complete" "${sha256}")
        file(REMOVE "${archive}")
    endif()
    set(${out_var} "${dest}" PARENT_SCOPE)
endfunction()

# Host platform key
if(APPLE)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64")
        set(SSE_PLATFORM "mac-arm64")
    else()
        set(SSE_PLATFORM "mac-x64")
    endif()
else()
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
        set(SSE_PLATFORM "linux-arm64")
    else()
        set(SSE_PLATFORM "linux-x64")
    endif()
endif()

# ---------------------------------------------------------------- ONNX Runtime
set(SSE_ORT_VERSION "1.20.1")
set(SSE_ORT_ROOT "" CACHE PATH "Use an existing ONNX Runtime install (contains include/ and lib/) instead of downloading")
if(SSE_ORT_ROOT)
    set(_ort_root "${SSE_ORT_ROOT}")
else()
    if(SSE_PLATFORM STREQUAL "mac-arm64")
        set(_ort_pkg "onnxruntime-osx-arm64-${SSE_ORT_VERSION}")
        set(_ort_sha "b678fc3c2354c771fea4fba420edeccfba205140088334df801e7fc40e83a57a")
    elseif(SSE_PLATFORM STREQUAL "mac-x64")
        set(_ort_pkg "onnxruntime-osx-x86_64-${SSE_ORT_VERSION}")
        set(_ort_sha "0f73006813af2a1a5d1723ed7dfb694fc629d15037124081bb61b7bf7d99fc78")
    elseif(SSE_PLATFORM STREQUAL "linux-arm64")
        set(_ort_pkg "onnxruntime-linux-aarch64-${SSE_ORT_VERSION}")
        set(_ort_sha "ae4fedbdc8c18d688c01306b4b50c63de3445cdf2dbd720e01a2fa3810b8106a")
    else()
        set(_ort_pkg "onnxruntime-linux-x64-${SSE_ORT_VERSION}")
        set(_ort_sha "67db4dc1561f1e3fd42e619575c82c601ef89849afc7ea85a003abbac1a1a105")
    endif()
    sse_fetch_archive(${_ort_pkg}
        "https://github.com/microsoft/onnxruntime/releases/download/v${SSE_ORT_VERSION}/${_ort_pkg}.tgz"
        ${_ort_sha} _ort_extract)
    set(_ort_root "${_ort_extract}/${_ort_pkg}")
endif()

find_library(SSE_ORT_LIBRARY NAMES onnxruntime PATHS "${_ort_root}/lib" NO_DEFAULT_PATH REQUIRED)
add_library(sse::onnxruntime SHARED IMPORTED GLOBAL)
set_target_properties(sse::onnxruntime PROPERTIES
    IMPORTED_LOCATION "${SSE_ORT_LIBRARY}"
    INTERFACE_INCLUDE_DIRECTORIES "${_ort_root}/include")
set(SSE_ORT_LIB_DIR "${_ort_root}/lib" CACHE INTERNAL "")
message(STATUS "ONNX Runtime: ${SSE_ORT_LIBRARY}")

# ---------------------------------------------------------------- PDFium (BSD-3-Clause / Apache-2.0)
# Prebuilt binaries from https://github.com/bblanchon/pdfium-binaries (MIT packaging).
option(SSE_ENABLE_PDF "Build the PDF parser (downloads prebuilt PDFium)" ON)
set(SSE_PDFIUM_RELEASE "chromium/8179")
if(SSE_ENABLE_PDF)
    if(SSE_PLATFORM STREQUAL "mac-arm64")
        set(_pdfium_sha "44b7c6f55dd33454d0909728bd0adf6c86a8e141b36f07a6b6f50e228e1dfb46")
    elseif(SSE_PLATFORM STREQUAL "linux-arm64")
        set(_pdfium_sha "18bb6d568257b28d14f6c3b8bfb48caf73d4615b319ca4d43b424c2a03431d9f")
    elseif(SSE_PLATFORM STREQUAL "linux-x64")
        set(_pdfium_sha "b4766a6bf2856efbcc6c3cc7d6ae9022bdc6bb36ddc1acdd92d1f1873f773f4b")
    else()
        message(WARNING "No pinned PDFium build for ${SSE_PLATFORM}; PDF support disabled")
        set(SSE_ENABLE_PDF OFF)
    endif()
endif()
if(SSE_ENABLE_PDF)
    string(REPLACE "/" "%2F" _pdfium_tag "${SSE_PDFIUM_RELEASE}")
    sse_fetch_archive(pdfium-${SSE_PLATFORM}
        "https://github.com/bblanchon/pdfium-binaries/releases/download/${_pdfium_tag}/pdfium-${SSE_PLATFORM}.tgz"
        ${_pdfium_sha} _pdfium_root)
    find_library(SSE_PDFIUM_LIBRARY NAMES pdfium PATHS "${_pdfium_root}/lib" NO_DEFAULT_PATH REQUIRED)
    add_library(sse::pdfium SHARED IMPORTED GLOBAL)
    set_target_properties(sse::pdfium PROPERTIES
        IMPORTED_LOCATION "${SSE_PDFIUM_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${_pdfium_root}/include"
        INTERFACE_COMPILE_DEFINITIONS SSE_HAVE_PDFIUM)
    set(SSE_PDFIUM_LIB_DIR "${_pdfium_root}/lib" CACHE INTERNAL "")
    message(STATUS "PDFium: ${SSE_PDFIUM_LIBRARY}")
endif()
