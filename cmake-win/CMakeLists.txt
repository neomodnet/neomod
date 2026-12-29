# MSVC build of neomod for debugging on windows, see buildwin64.bat. public releases are built with autotools.
cmake_minimum_required(VERSION 3.25)

include(${CMAKE_CURRENT_LIST_DIR}/common.cmake)

# for clangd and other tools, visual studio generators don't write it. has to be set before project()
set(CMAKE_EXPORT_COMPILE_COMMANDS ON CACHE BOOL "")

cmake_path(SET NEOMOD_ROOT NORMALIZE "${CMAKE_CURRENT_LIST_DIR}/..")

# version and url come from configure.ac
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${NEOMOD_ROOT}/configure.ac")
file(STRINGS "${NEOMOD_ROOT}/configure.ac" _ac_init REGEX "^AC_INIT")
if(NOT _ac_init MATCHES "\\[([0-9]+\\.[0-9]+)\\].*\\[(https://[A-Za-z0-9./_-]+)\\]")
    message(FATAL_ERROR "couldn't read the version and url from AC_INIT in configure.ac")
endif()
set(PROJECT_URL "${CMAKE_MATCH_2}")

project(neomod VERSION ${CMAKE_MATCH_1} LANGUAGES C CXX)

if(NOT MSVC)
    message(FATAL_ERROR "This CMake configuration is specifically for MSVC")
endif()

# link time optimization, off by default in debug builds to keep rebuilds quick
if(NOT DEFINED CMAKE_INTERPROCEDURAL_OPTIMIZATION AND NOT CMAKE_BUILD_TYPE STREQUAL Debug)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT CMAKE_INTERPROCEDURAL_OPTIMIZATION)
endif()

if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
    set(CMAKE_INSTALL_PREFIX "${CMAKE_BINARY_DIR}/dist" CACHE PATH "" FORCE)
endif()

option(DISABLE_NSYNC "use the std:: synchronization primitives instead of nsync" OFF)
# mimalloc can't replace the allocator of the debug CRT
include(CMakeDependentOption)
cmake_dependent_option(USE_MIMALLOC "use mimalloc as the memory allocator" ON "NOT CMAKE_BUILD_TYPE STREQUAL Debug" OFF)

include(${CMAKE_CURRENT_LIST_DIR}/tools.cmake)
include(${CMAKE_CURRENT_LIST_DIR}/dependencies.cmake)

#
# dependencies, built now so that they can be found below
#

set(DEPS_DIR "${CMAKE_BINARY_DIR}/deps")
set(DEPS_INSTALL_DIR "${DEPS_DIR}/install")

file(GLOB _patches CONFIGURE_DEPENDS "${NEOMOD_ROOT}/build-aux/misc/*.patch")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/deps/CMakeLists.txt" ${_patches})

# MSBuild runs compile checks slowly, and a project waiting on others stays stuck behind whatever its node builds
# in the meantime, so the dependencies use ninja instead
set(_msvc_env "")
if(CMAKE_GENERATOR MATCHES "^Visual Studio")
    # ninja needs the compiler environment, which not every shell or IDE that configures this has
    cmake_path(SET _env_script "${CMAKE_BINARY_DIR}/msvc-env.bat")
    file(CONFIGURE OUTPUT "${_env_script}" CONTENT [[
@echo off
if not "%VSCMD_ARG_TGT_ARCH%"=="x64" call "@CMAKE_GENERATOR_INSTANCE@/VC/Auxiliary/Build/vcvars64.bat" >nul || exit /b 1
%*
]] @ONLY NEWLINE_STYLE CRLF)
    cmake_path(NATIVE_PATH _env_script _env_script)
    set(_msvc_env cmd /c call "${_env_script}")
    set(_generator -G Ninja -DCMAKE_MAKE_PROGRAM=${NINJA_EXECUTABLE})
else()
    set(_generator -G "${CMAKE_GENERATOR}")
endif()

# the dependencies use the same compiler
set(ENV{CC} "${CMAKE_C_COMPILER}")
set(ENV{CXX} "${CMAKE_CXX_COMPILER}")

if(NOT DEFINED ENV{CMAKE_BUILD_PARALLEL_LEVEL})
    cmake_host_system_information(RESULT _cores QUERY NUMBER_OF_LOGICAL_CORES)
    set(ENV{CMAKE_BUILD_PARALLEL_LEVEL} ${_cores})
endif()

message(STATUS "Building dependencies in ${DEPS_DIR}")
execute_process(
    COMMAND ${_msvc_env} ${CMAKE_COMMAND} -S "${CMAKE_CURRENT_LIST_DIR}/deps" -B "${DEPS_DIR}" ${_generator}
        -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE}
        -DCMAKE_INTERPROCEDURAL_OPTIMIZATION=${CMAKE_INTERPROCEDURAL_OPTIMIZATION}
        -DDISABLE_NSYNC=${DISABLE_NSYNC}
        -DUSE_MIMALLOC=${USE_MIMALLOC}
        -DNASM_EXECUTABLE=${NASM_EXECUTABLE}
        -DPATCH_EXECUTABLE=${PATCH_EXECUTABLE}
    COMMAND_ERROR_IS_FATAL ANY
)
execute_process(
    COMMAND ${_msvc_env} ${CMAKE_COMMAND} --build "${DEPS_DIR}" --config ${CMAKE_BUILD_TYPE}
    COMMAND_ERROR_IS_FATAL ANY
)

include(${CMAKE_CURRENT_LIST_DIR}/bass.cmake)

list(PREPEND CMAKE_PREFIX_PATH "${DEPS_INSTALL_DIR}")
list(PREPEND CMAKE_FIND_ROOT_PATH "${DEPS_INSTALL_DIR}")

find_package(OpenGL REQUIRED)
find_package(ZLIB REQUIRED)
find_package(libjpeg-turbo REQUIRED)
find_package(PNG REQUIRED)
find_package(Freetype REQUIRED)
find_package(LibLZMA REQUIRED)
find_package(CURL REQUIRED)
find_package(MPG123 REQUIRED)
find_package(SoLoud REQUIRED)
find_package(simdutf REQUIRED)
find_package(ctre REQUIRED)
find_package(fmt REQUIRED)
find_package(SDL3 REQUIRED)
if(NOT DISABLE_NSYNC)
    find_package(nsync_cpp REQUIRED)
endif()

#
# generated headers
#

set(PROJECT_TARNAME "neomod")
string(TIMESTAMP BUILD_TIMESTAMP %y%m%d%H%M UTC)
string(TIMESTAMP CHANGELOG_TIMESTAMP %Y-%m-%d UTC)
execute_process(
    COMMAND ${GIT_EXECUTABLE} rev-parse HEAD
    WORKING_DIRECTORY "${NEOMOD_ROOT}"
    OUTPUT_VARIABLE BUILD_COMMIT
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
)
if(NOT BUILD_COMMIT)
    set(BUILD_COMMIT "unknown")
endif()

# the platform and features of this build, for config.h
set(MCENGINE_PLATFORM_WINDOWS ON)
set(MCENGINE_FEATURE_OPENGL ON)
set(MCENGINE_FEATURE_DIRECTX11 ON)
set(MCENGINE_FEATURE_SDLGPU ON)
set(MCENGINE_FEATURE_BASS ON)
set(MCENGINE_FEATURE_SOLOUD ON)
set(MCENGINE_FEATURE_DISCORD ON)
set(MCENGINE_FEATURE_NETWORKING ON)
set(MCENGINE_FEATURE_LIBJPEG ON)
set(MCENGINE_TESTS ON)
if(NOT DISABLE_NSYNC)
    set(USE_NSYNC ON)
endif()

configure_file(config.h.in config.h @ONLY)
configure_file(build_timestamp.h.in build_timestamp.h @ONLY)

#
# shaders and embedded binary resources
#

set(EMBED_SCRIPT "${NEOMOD_ROOT}/build-aux/gen_binary_embed.py")
set(EMBED_MANIFESTS "${NEOMOD_ROOT}/assets/binary/misc_embed.manifest")
set(EMBED_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/gen")
set(EMBED_SOURCE "${EMBED_OUTPUT_DIR}/binary_embed.asm")
set(EMBED_HEADER "${EMBED_OUTPUT_DIR}/binary_embed.h")

# build -f flags for each manifest, and parse embedded file paths for dependency tracking
set(EMBED_MANIFEST_FLAGS "")
set(EMBED_FILE_DEPS "")
foreach(_manifest ${EMBED_MANIFESTS})
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_manifest}")
    list(APPEND EMBED_MANIFEST_FLAGS -f ${_manifest})
    file(STRINGS ${_manifest} _lines)
    foreach(_line ${_lines})
        string(STRIP "${_line}" _line)
        if(_line STREQUAL "" OR _line MATCHES "^#")
            continue()
        endif()
        string(REGEX REPLACE "^[^:]+:" "" _path "${_line}")
        string(STRIP "${_path}" _path)
        list(APPEND EMBED_FILE_DEPS "${NEOMOD_ROOT}/${_path}")
    endforeach()
endforeach()

# the DX11 HLSL, SDL_gpu .shdpk packs and OpenGL GLSL are generated from the canonical VK_*.glsl (mirrors the autotools build)
set(SHADER_PACK_SCRIPT "${NEOMOD_ROOT}/build-aux/pack_shaders.py")
set(SHADER_SRC_DIR "${NEOMOD_ROOT}/assets/shaders")
set(SHADER_GEN_DIR "${EMBED_OUTPUT_DIR}/shaders")
set(DX11_SHADER_MANIFEST "${SHADER_GEN_DIR}/dx11_shaders.manifest")
set(SDLGPU_SHADER_MANIFEST "${SHADER_GEN_DIR}/sdlgpu_shaders.manifest")
set(GL_SHADER_MANIFEST "${SHADER_GEN_DIR}/gl_shaders.manifest")
file(GLOB VK_SHADER_INPUTS CONFIGURE_DEPENDS "${SHADER_SRC_DIR}/VK_*_v.glsl" "${SHADER_SRC_DIR}/VK_*_f.glsl")

# one pack run produces every backend's outputs (dxc is only used for the shdpk's D3D12 DXIL section)
add_custom_command(
    OUTPUT ${DX11_SHADER_MANIFEST} ${SDLGPU_SHADER_MANIFEST} ${GL_SHADER_MANIFEST}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${SHADER_GEN_DIR}
    COMMAND ${Python3_EXECUTABLE} ${SHADER_PACK_SCRIPT}
        --shader-dir ${SHADER_SRC_DIR}
        --output-dir ${SHADER_GEN_DIR}
        --manifest ${SDLGPU_SHADER_MANIFEST}
        --dx11-manifest ${DX11_SHADER_MANIFEST}
        --dx11-output-dir ${SHADER_GEN_DIR}
        --gl-manifest ${GL_SHADER_MANIFEST}
        --gl-dialect desktop
        --glslc ${GLSLC_EXECUTABLE}
        --spirv-cross ${SPIRV_CROSS_EXECUTABLE}
        --dxc ${DXC_EXECUTABLE}
    DEPENDS ${SHADER_PACK_SCRIPT} ${VK_SHADER_INPUTS}
    COMMENT "Generating DX11 SM5.0 HLSL, SDL_gpu .shdpk packs and OpenGL GLSL from canonical VK_*.glsl"
)

# the generated shader manifests hold absolute paths, so they're passed via -F (build manifest, no base-dir prepend)
add_custom_command(
    OUTPUT ${EMBED_SOURCE} ${EMBED_HEADER}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${EMBED_OUTPUT_DIR}
    COMMAND ${Python3_EXECUTABLE} ${EMBED_SCRIPT}
        -t nasm -b "${NEOMOD_ROOT}" ${EMBED_MANIFEST_FLAGS} -F ${DX11_SHADER_MANIFEST} -F ${SDLGPU_SHADER_MANIFEST} -F ${GL_SHADER_MANIFEST} ${EMBED_SOURCE}
    DEPENDS ${EMBED_SCRIPT} ${EMBED_MANIFESTS} ${EMBED_FILE_DEPS} ${DX11_SHADER_MANIFEST} ${SDLGPU_SHADER_MANIFEST} ${GL_SHADER_MANIFEST}
    COMMENT "Generating binary embed NASM source"
)

set(CMAKE_ASM_NASM_COMPILER "${NASM_EXECUTABLE}")
set(CMAKE_ASM_NASM_OBJECT_FORMAT win64)
enable_language(ASM_NASM)

add_library(binary_embed_obj OBJECT ${EMBED_SOURCE})

#
# neomod
#

file(GLOB_RECURSE SOURCES CONFIGURE_DEPENDS
    "${NEOMOD_ROOT}/src/*.cpp"
    "${NEOMOD_ROOT}/src/*.c"
    "${NEOMOD_ROOT}/libraries/*.cpp"
    "${NEOMOD_ROOT}/libraries/*.c"
)

# icon, version info and application manifest
set(RESOURCE_DIR "${NEOMOD_ROOT}/assets")
set(RESOURCE_FILE "${RESOURCE_DIR}/resource.rc")
set_source_files_properties(${RESOURCE_FILE} PROPERTIES
    OBJECT_DEPENDS "${RESOURCE_DIR}/neomod.manifest;${RESOURCE_DIR}/icon.ico"
)

add_executable(neomod ${SOURCES} ${RESOURCE_FILE})
set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT neomod)
set_target_properties(neomod PROPERTIES
    C_STANDARD 11
    C_EXTENSIONS ON
    CXX_STANDARD 23
    CXX_EXTENSIONS ON
)

# headers are included by file name alone, so every source directory is an include directory
file(GLOB_RECURSE SRC_FILES CONFIGURE_DEPENDS "${NEOMOD_ROOT}/src/*.cpp" "${NEOMOD_ROOT}/src/*.h")
set(SRC_DIRS "")
foreach(_file IN LISTS SRC_FILES)
    cmake_path(GET _file PARENT_PATH _dir)
    list(APPEND SRC_DIRS "${_dir}")
endforeach()
list(REMOVE_DUPLICATES SRC_DIRS)

target_include_directories(neomod PRIVATE
    ${CMAKE_CURRENT_BINARY_DIR}  # config.h and build_timestamp.h
    ${EMBED_OUTPUT_DIR}
    ${NEOMOD_ROOT}/src
    ${SRC_DIRS}
    ${NEOMOD_ROOT}/libraries
    ${NEOMOD_ROOT}/libraries/delegatesv2
    ${NEOMOD_ROOT}/libraries/unordered_dense
    ${NEOMOD_ROOT}/libraries/neotrace/include
    ${BASS_INCLUDE_DIR}
    ${DEPS_INSTALL_DIR}/include
)

# C++ only, the sources include some C
target_precompile_headers(neomod PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${NEOMOD_ROOT}/src/pch.h>")

target_compile_definitions(neomod PRIVATE
    # not for the dependencies, some of them break with these
    _UNICODE
    UNICODE
    FMT_USE_EXCEPTIONS=0
    _ENABLE_EXTENDED_ALIGNED_STORAGE
    LIBARCHIVE_STATIC
    SPDLOG_NO_EXCEPTIONS
    SPDLOG_FMT_EXTERNAL
    SPDLOG_HEADER_ONLY
    SPDLOG_WCHAR_TO_UTF8_SUPPORT
    SPDLOG_UTF8_TO_WCHAR_CONSOLE
    $<$<CONFIG:Debug>:_DEBUG>
)

# msbuild compiles one file at a time without this
if(CMAKE_GENERATOR MATCHES "^Visual Studio")
    target_compile_options(neomod PRIVATE "$<$<COMPILE_LANGUAGE:C,CXX>:/MP>")
endif()
# the standard preprocessor, which not every compiler needs to be asked for
target_compile_options(neomod PRIVATE "$<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/Zc:preprocessor>")

# lets the debugger step over code from the dependencies
target_compile_options(neomod PRIVATE "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/JMC>")

target_link_options(neomod PRIVATE
    $<$<CONFIG:Debug>:/DEBUG:FULL;/SUBSYSTEM:CONSOLE;/ENTRY:wmainCRTStartup;/INCREMENTAL;/FUNCTIONPADMIN;/OPT:NOREF;/OPT:NOICF>
    $<$<NOT:$<CONFIG:Debug>>:/SUBSYSTEM:WINDOWS;/ENTRY:wWinMainCRTStartup;/INCREMENTAL:NO;/OPT:REF;/OPT:ICF>
    $<$<CONFIG:RelWithDebInfo>:/DEBUG:FULL>
    /STACK:8388608 # 8MB default stack size
    /MANIFEST:NO # resource.rc has it
)

# relinking only redoes the code generation for what changed
if(CMAKE_INTERPROCEDURAL_OPTIMIZATION)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        target_link_options(neomod PRIVATE "/lldltocache:${CMAKE_BINARY_DIR}/.ltocache" /lldltocachepolicy:cache_size_bytes=1g)
    else()
        # the visual studio generator already does this, cmake asks the others for a full /LTCG
        set(CMAKE_CXX_LINK_OPTIONS_IPO /INCREMENTAL:NO /LTCG:INCREMENTAL)
    endif()
endif()

target_link_libraries(neomod PRIVATE
    binary_embed_obj
    OpenGL::GL
    OpenGL::GLU
    SDL3::SDL3-static
    ZLIB::ZLIB
    libjpeg-turbo::turbojpeg-static
    PNG::PNG
    Freetype::Freetype
    fmt::fmt
    LibLZMA::LibLZMA
    CURL::libcurl
    SoLoud::soloud
    MPG123::libmpg123
    simdutf::simdutf
    ctre::ctre
    # these have no usable cmake package
    ${DEPS_INSTALL_DIR}/lib/archive.lib
    ${DEPS_INSTALL_DIR}/lib/bz2_static.lib
    ${DEPS_INSTALL_DIR}/lib/brotlidec.lib
    ${DEPS_INSTALL_DIR}/lib/brotlicommon.lib
    bcrypt
    psapi
    advapi32
)

if(NOT DISABLE_NSYNC)
    target_link_libraries(neomod PRIVATE nsync_cpp)
    target_compile_definitions(neomod PRIVATE NSYNC_ATOMIC_CPP11 NSYNC_USE_CPP11_TIMEPOINT)
endif()

# an object file, so that its malloc and new/delete win over the ones in the CRT
if(USE_MIMALLOC)
    target_link_libraries(neomod PRIVATE ${DEPS_INSTALL_DIR}/lib/mimalloc.obj)
endif()

#
# installation
#

install(TARGETS neomod RUNTIME DESTINATION bin)
install(FILES $<TARGET_PDB_FILE:neomod> DESTINATION bin OPTIONAL)
install(FILES ${BASS_DLLS} DESTINATION bin)
install(DIRECTORY "${NEOMOD_ROOT}/assets/materials" "${NEOMOD_ROOT}/assets/fonts" DESTINATION bin)
install(DIRECTORY DESTINATION bin/shaders)
install(DIRECTORY DESTINATION bin/screenshots)

# `cmake --build <build dir> --config <type> --target install-shaders` puts the generated shaders where the game
# loads them from, also while running (see install-shaders in Makefile.am)
add_custom_target(install-shaders
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${SHADER_GEN_DIR} ${CMAKE_INSTALL_PREFIX}/bin/shaders
    DEPENDS ${DX11_SHADER_MANIFEST} ${SDLGPU_SHADER_MANIFEST} ${GL_SHADER_MANIFEST}
)
