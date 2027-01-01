# builds the third-party libraries and installs them to <build dir>/install. neomod runs this while it is configured.
cmake_minimum_required(VERSION 3.25)

cmake_path(SET NEOMOD_ROOT NORMALIZE "${CMAKE_CURRENT_LIST_DIR}/../..")
set(COMMON_SETTINGS "${NEOMOD_ROOT}/cmake-win/common.cmake")
include(${COMMON_SETTINGS})

project(neomod-deps LANGUAGES NONE)

include(${NEOMOD_ROOT}/cmake-win/dependencies.cmake)
include(ExternalProject)

set(DEPS_CACHE "${NEOMOD_ROOT}/cmake-win/depcache")
set(DEPS_INSTALL_DIR "${CMAKE_BINARY_DIR}/install")
file(READ ${COMMON_SETTINGS} COMMON_SETTINGS_TEXT)

# builds the deps.lock entry named like name in upper case, with its patches applied.
# CMAKE_ARGS are added to the shared ones. HEADERS_ONLY just installs include/<name>.
function(add_dep name)
    cmake_parse_arguments(PARSE_ARGV 1 arg "HEADERS_ONLY" "SOURCE_SUBDIR" "DEPENDS;CMAKE_ARGS")
    string(TOUPPER "${name}" dep)
    separate_arguments(urls UNIX_COMMAND "${${dep}_URL}")
    separate_arguments(patches UNIX_COMMAND "${${dep}_PATCHES}")

    set(patch_command ${CMAKE_COMMAND} -E true)
    set(key "${${dep}_SHA256}${COMMON_SETTINGS_TEXT}")
    foreach(patch IN LISTS patches)
        set(patch_file "${NEOMOD_ROOT}/build-aux/misc/${patch}")
        list(APPEND patch_command COMMAND ${PATCH_EXECUTABLE} -Np1 -i ${patch_file})
        file(SHA256 ${patch_file} patch_hash)
        string(APPEND key "${patch_hash}")
    endforeach()
    # a changed version, patch or shared setting starts over from a clean tree
    string(SHA256 key "${key}")
    string(SUBSTRING "${key}" 0 8 key)

    set(steps "")
    if(arg_HEADERS_ONLY)
        set(steps
            CONFIGURE_COMMAND ${CMAKE_COMMAND} -E true
            BUILD_COMMAND ${CMAKE_COMMAND} -E true
            INSTALL_COMMAND ${CMAKE_COMMAND} -E copy_directory <SOURCE_DIR>/include/${name} ${DEPS_INSTALL_DIR}/include/${name}
        )
    endif()
    if(NOT arg_SOURCE_SUBDIR)
        set(arg_SOURCE_SUBDIR .)
    endif()

    ExternalProject_Add(${name}
        PREFIX ${CMAKE_BINARY_DIR}/${name}-${key}
        URL ${urls}
        URL_HASH SHA256=${${dep}_SHA256}
        DOWNLOAD_DIR ${DEPS_CACHE}/${name}
        DEPENDS ${arg_DEPENDS}
        SOURCE_SUBDIR ${arg_SOURCE_SUBDIR}
        PATCH_COMMAND ${patch_command}
        CMAKE_ARGS
            -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
            -DCMAKE_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}
            -DCMAKE_INTERPROCEDURAL_OPTIMIZATION=${CMAKE_INTERPROCEDURAL_OPTIMIZATION}
            -C ${COMMON_SETTINGS}
            -DCMAKE_INSTALL_PREFIX=${DEPS_INSTALL_DIR}
            -DCMAKE_PREFIX_PATH=${DEPS_INSTALL_DIR}
            -DCMAKE_FIND_ROOT_PATH=${DEPS_INSTALL_DIR}
            ${arg_CMAKE_ARGS}
        ${steps}
    )
endfunction()

add_dep(zlib CMAKE_ARGS
    -DZLIB_COMPAT=ON
    -DZLIB_ENABLE_TESTS=OFF
    -DZLIBNG_ENABLE_TESTS=OFF
)

add_dep(bzip2_cmake CMAKE_ARGS
    -DENABLE_STATIC_RUNTIME=ON
    -DENABLE_STATIC_LIB=ON
    -DENABLE_SHARED_LIB=OFF
    -DENABLE_LIB_ONLY=ON
)

add_dep(libjpeg DEPENDS zlib CMAKE_ARGS
    -DENABLE_STATIC=ON
    -DENABLE_SHARED=OFF
    -DWITH_JPEG8=ON
    -DWITH_SIMD=ON
    -DREQUIRE_SIMD=OFF
    -DWITH_SYSTEM_ZLIB=ON
    -DCMAKE_ASM_NASM_COMPILER=${NASM_EXECUTABLE}
    -DCMAKE_ASM_NASM_FLAGS=-DPIC
    -DCMAKE_ASM_NASM_OBJECT_FORMAT=win64
    "-DCMAKE_C_FLAGS=${CMAKE_C_FLAGS} /I${DEPS_INSTALL_DIR}/include"
)

add_dep(libpng DEPENDS zlib CMAKE_ARGS
    -DPNG_SHARED=OFF
    -DPNG_STATIC=ON
    -DPNG_TESTS=OFF
    -DPNG_TOOLS=OFF
    -DMINGW=ON
)

add_dep(brotli CMAKE_ARGS
    -DBROTLI_BUILD_TOOLS=OFF
    -DBROTLI_DISABLE_TESTS=ON
)

add_dep(freetype2 DEPENDS brotli zlib libpng CMAKE_ARGS
    -DFT_DISABLE_HARFBUZZ=ON
    -DFT_REQUIRE_BROTLI=ON
    -DFT_REQUIRE_ZLIB=ON
    -DFT_REQUIRE_PNG=ON
    -DFT_DISABLE_BZIP2=ON
)

add_dep(fmt CMAKE_ARGS
    -DFMT_CUDA_TEST=OFF
    -DFMT_DOC=OFF
    -DFMT_FUZZ=OFF
    -DFMT_INSTALL=ON
    -DFMT_MODULE=OFF
    -DFMT_OS=ON
    -DFMT_PEDANTIC=OFF
    -DFMT_SYSTEM_HEADERS=OFF
    -DFMT_TEST=OFF
    -DFMT_UNICODE=ON
    -DFMT_WERROR=OFF
)

add_dep(spdlog HEADERS_ONLY)

add_dep(sdl3 CMAKE_ARGS
    -DSDL_SHARED=OFF
    -DSDL_STATIC=ON
    -DSDL_HIDAPI_LIBUSB=OFF
    -DSDL_RPATH=OFF
    -DSDL_IBUS=OFF
    -DSDL_TEST_LIBRARY=OFF
    -DSDL_TESTS=OFF
    -DSDL_OFFSCREEN=ON
    -DSDL_WEBGPU=OFF
)

add_dep(lzma CMAKE_ARGS
    -DBUILD_TESTING=OFF
    -DXZ_TOOL_LZMADEC=OFF
    -DXZ_TOOL_LZMAINFO=OFF
    -DXZ_TOOL_SCRIPTS=OFF
    -DXZ_TOOL_SYMLINKS=OFF
    -DXZ_TOOL_SYMLINKS_LZMA=OFF
    -DXZ_TOOL_XZ=OFF
    -DXZ_TOOL_XZDEC=OFF
    -DXZ_SANDBOX=no
    -DXZ_THREADS=yes
)

add_dep(libarchive DEPENDS lzma bzip2_cmake zlib CMAKE_ARGS
    # FindBZip2 looks for other names than the one this library has
    -DBZIP2_INCLUDE_DIR=${DEPS_INSTALL_DIR}/include
    -DBZIP2_LIBRARIES=${DEPS_INSTALL_DIR}/lib/bz2_static.lib
    -DBZIP2_LIBRARY_RELEASE=${DEPS_INSTALL_DIR}/lib/bz2_static.lib
    -DBZIP2_LIBRARY_DEBUG=${DEPS_INSTALL_DIR}/lib/bz2_static.lib
    -DENABLE_BZ2LIB=ON
    -DENABLE_ZLIB=ON
    -DENABLE_LZMA=ON
    -DENABLE_CAT_SHARED=OFF
    -DENABLE_CAT=OFF
    -DENABLE_CPIO_SHARED=OFF
    -DENABLE_CPIO=OFF
    -DENABLE_EXPAT=OFF
    -DENABLE_ICONV=OFF
    -DENABLE_LIBB2=OFF
    -DENABLE_LZ4=OFF
    -DENABLE_LZO=OFF
    -DENABLE_MBEDTLS=OFF
    -DENABLE_NETTLE=OFF
    -DENABLE_OPENSSL=OFF
    -DENABLE_SAFESEH=OFF
    -DENABLE_TAR_SHARED=OFF
    -DENABLE_TAR=OFF
    -DENABLE_TEST=OFF
    -DENABLE_UNZIP_SHARED=OFF
    -DENABLE_UNZIP=OFF
    -DENABLE_WIN32_XMLLITE=OFF
    -DENABLE_XML2=OFF
    -DENABLE_ZSTD=OFF
)

add_dep(curl DEPENDS zlib CMAKE_ARGS
    -DBUILD_STATIC_LIBS=ON
    -DBUILD_CURL_EXE=OFF
    -DBUILD_STATIC_CURL=OFF
    -DCURL_USE_LIBPSL=OFF
    -DCURL_USE_SCHANNEL=ON
)

add_dep(mpg123 SOURCE_SUBDIR ports/cmake CMAKE_ARGS
    -DBUILD_LIBOUT123=OFF
)

add_dep(soloud DEPENDS sdl3 mpg123 CMAKE_ARGS
    -DSOLOUD_WITH_ASIO=ON
    -DSOLOUD_WITH_SDL3=ON
    -DSOLOUD_WITH_LIBMPG123=ON
    -DSOLOUD_WITH_FFMPEG=OFF # way too lazy
    -DSOLOUD_NOCXX=OFF
)

if(NOT DISABLE_NSYNC)
    add_dep(nsync CMAKE_ARGS
        -DCMAKE_POLICY_VERSION_MINIMUM=3.5
        -DNSYNC_ENABLE_TESTS=OFF
        -DCMAKE_CXX_STANDARD=17
    )
endif()

add_dep(simdutf CMAKE_ARGS
    -DCMAKE_CXX_STANDARD=23
    -DSIMDUTF_CXX_STANDARD=23
    -DSIMDUTF_TESTS=OFF
    -DSIMDUTF_ATOMIC_BASE64_TESTS=OFF
    -DSIMDUTF_BENCHMARKS=OFF
    -DSIMDUTF_TOOLS=OFF
    -DSIMDUTF_ICONV=OFF
    -DSIMDUTF_FUZZERS=OFF
    -DSIMDUTF_COVERAGE=OFF
    -DSIMDUTF_INTERNAL_TESTS=OFF
    -DSIMDUTF_LOGGING=OFF
)

add_dep(ctre CMAKE_ARGS
    -DCTRE_BUILD_TESTS=OFF
    -DCTRE_BUILD_PACKAGE=ON
    -DCTRE_BUILD_PACKAGE_DEB=OFF
    -DCTRE_BUILD_PACKAGE_RPM=OFF
)

add_dep(rapidjson HEADERS_ONLY)

# only the object file is used, but its copy step needs the static library target too
if(USE_MIMALLOC)
    add_dep(mimalloc CMAKE_ARGS
        -DMI_BUILD_SHARED=OFF
        -DMI_BUILD_TESTS=OFF
        -DMI_INSTALL_TOPLEVEL=ON
    )
endif()
