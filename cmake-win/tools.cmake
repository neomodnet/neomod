# finds the programs that the build needs, and reports all missing ones at once before anything gets built
set(_missing "")

find_package(Python3 COMPONENTS Interpreter)
if(NOT Python3_Interpreter_FOUND)
    list(APPEND _missing "python 3: https://www.python.org/downloads/windows/")
endif()

find_program(NASM_EXECUTABLE nasm HINTS "$ENV{ProgramFiles}/NASM" "$ENV{LOCALAPPDATA}/bin/NASM")
if(NOT NASM_EXECUTABLE)
    list(APPEND _missing "nasm: https://www.nasm.us/ (winget install NASM.NASM)")
endif()

# git for windows ships GNU patch, but doesn't put it in PATH
find_package(Git QUIET)
cmake_path(GET GIT_EXECUTABLE PARENT_PATH _git_dir)
find_program(PATCH_EXECUTABLE patch HINTS "${_git_dir}/../usr/bin" "${_git_dir}/../../usr/bin")
if(NOT PATCH_EXECUTABLE)
    list(APPEND _missing "patch: comes with Git for Windows, https://git-scm.com/download/win (winget install Git.Git)")
endif()

# VULKAN_SDK is unset in terminals that were opened before the SDK got installed
file(GLOB _vulkan_sdks "$ENV{SystemDrive}/VulkanSDK/*/Bin")
list(SORT _vulkan_sdks COMPARE NATURAL ORDER DESCENDING)
set(_vulkan_hints "$ENV{VULKAN_SDK}/Bin" ${_vulkan_sdks})

find_program(GLSLC_EXECUTABLE NAMES glslc glslangValidator HINTS ${_vulkan_hints})
find_program(SPIRV_CROSS_EXECUTABLE spirv-cross HINTS ${_vulkan_hints})
find_program(DXC_EXECUTABLE dxc HINTS ${_vulkan_hints})
if(NOT GLSLC_EXECUTABLE OR NOT SPIRV_CROSS_EXECUTABLE OR NOT DXC_EXECUTABLE)
    list(APPEND _missing "glslc, spirv-cross and dxc: all part of the Vulkan SDK, https://vulkan.lunarg.com/sdk/home#windows (winget install KhronosGroup.VulkanSDK)")
endif()

# the dependencies are built with ninja under a visual studio generator
if(CMAKE_GENERATOR MATCHES "^Visual Studio")
    find_program(NINJA_EXECUTABLE ninja HINTS "${CMAKE_GENERATOR_INSTANCE}/Common7/IDE/CommonExtensions/Microsoft/CMake/Ninja")
    if(NOT NINJA_EXECUTABLE)
        list(APPEND _missing "ninja: part of the Visual Studio \"C++ CMake tools\" component")
    endif()
endif()

if(_missing)
    list(JOIN _missing "\n  " _missing)
    message(FATAL_ERROR "missing build tools:\n  ${_missing}\nAfter installing, open a new terminal and configure again.")
endif()
