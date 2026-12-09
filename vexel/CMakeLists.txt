# Vexel: PS Vita emulation for Xbox (UWP / Dev Mode)
# Configure with: cmake -G "Visual Studio 17 2022" -A x64 -DCMAKE_SYSTEM_NAME=WindowsStore -DCMAKE_SYSTEM_VERSION=10.0 -S vexel -B build-uwp
cmake_minimum_required(VERSION 3.24)
project(Vexel LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "WindowsStore")
    message(FATAL_ERROR "Vexel builds as a UWP app. Configure with -DCMAKE_SYSTEM_NAME=WindowsStore -DCMAKE_SYSTEM_VERSION=10.0")
endif()

if(NOT VEXEL_VERSION)
    set(VEXEL_VERSION "0.1.0")
endif()

set(VEXEL_ROOT ${CMAKE_CURRENT_SOURCE_DIR})
set(EXT ${CMAKE_CURRENT_SOURCE_DIR}/../external)

# ---- Third party (small, built here so the UWP build stays fast) ----
add_library(vexel_imgui STATIC
    ${EXT}/imgui/imgui.cpp
    ${EXT}/imgui/imgui_draw.cpp
    ${EXT}/imgui/imgui_tables.cpp
    ${EXT}/imgui/imgui_widgets.cpp
    ${EXT}/imgui/backends/imgui_impl_dx12.cpp)
target_include_directories(vexel_imgui PUBLIC ${EXT}/imgui ${EXT}/imgui/backends)
target_compile_definitions(vexel_imgui PUBLIC IMGUI_DISABLE_OBSOLETE_FUNCTIONS "ImDrawIdx=unsigned int")

file(GLOB LIBATRAC9_SOURCES ${EXT}/LibAtrac9/C/src/*.c)
add_library(vexel_atrac9 STATIC ${LIBATRAC9_SOURCES})
target_include_directories(vexel_atrac9 PUBLIC ${EXT}/LibAtrac9/C/src)
set_target_properties(vexel_atrac9 PROPERTIES LINKER_LANGUAGE C)

add_library(vexel_miniz STATIC ${EXT}/miniz/miniz.c)
target_include_directories(vexel_miniz PUBLIC ${EXT}/miniz)
target_compile_definitions(vexel_miniz PRIVATE _CRT_SECURE_NO_WARNINGS)

add_library(vexel_pugixml STATIC ${EXT}/pugixml/src/pugixml.cpp)
target_include_directories(vexel_pugixml PUBLIC ${EXT}/pugixml/src)

# ---- App ----
set(VEXEL_SOURCES
    src/pch.h
    src/main.cpp
    src/gpu.h src/gpu.cpp
    src/ui.h src/ui.cpp
    src/input.h src/input.cpp
    src/text_input.h src/text_input.cpp
    src/fsutil.h src/fsutil.cpp
    src/settings.h src/settings.cpp
    src/image.h src/image.cpp
    src/library.h src/library.cpp
    src/art.h src/art.cpp
    src/audio.h src/audio.cpp
    src/synth.h src/synth.cpp
    src/themes.h src/themes.cpp
    src/shell.h src/shell.cpp
    src/screens_home.cpp
    src/screens_livearea.cpp
    src/screens_library.cpp
    src/screens_settings.cpp
    src/screens_misc.cpp
    src/background.h src/background.cpp
    src/emu.h src/emu.cpp
    src/fsshim.cpp
    src/ftp.h src/ftp.cpp
)

file(GLOB VEXEL_ASSETS ${VEXEL_ROOT}/assets/*)
set_source_files_properties(${VEXEL_ASSETS} PROPERTIES VS_DEPLOYMENT_CONTENT 1 VS_DEPLOYMENT_LOCATION "Assets")

# Ship the shader compiler next to the exe so ImGui's D3D12 shaders always compile
set(VEXEL_EXTRA_CONTENT "")
file(TO_CMAKE_PATH "$ENV{ProgramFiles\(x86\)}/Windows Kits/10/Redist/D3D/x64/d3dcompiler_47.dll" VEXEL_D3DCOMPILER)
if(EXISTS "${VEXEL_D3DCOMPILER}")
    configure_file("${VEXEL_D3DCOMPILER}" "${CMAKE_CURRENT_BINARY_DIR}/d3dcompiler_47.dll" COPYONLY)
    set(VEXEL_EXTRA_CONTENT "${CMAKE_CURRENT_BINARY_DIR}/d3dcompiler_47.dll")
    set_source_files_properties(${VEXEL_EXTRA_CONTENT} PROPERTIES VS_DEPLOYMENT_CONTENT 1)
    message(STATUS "Packaging ${VEXEL_D3DCOMPILER}")
endif()

# The core's own static files (built-in shaders, data) ship inside the package
set(VEXEL_CORE_CONTENT "")
if(VEXEL_WITH_CORE)
    foreach(pair "${CMAKE_CURRENT_SOURCE_DIR}/../data|data" "${CMAKE_CURRENT_SOURCE_DIR}/../vita3k/shaders-builtin|shaders-builtin")
        string(REPLACE "|" ";" parts "${pair}")
        list(GET parts 0 src_root)
        list(GET parts 1 dst_root)
        file(GLOB_RECURSE files "${src_root}/*")
        foreach(f ${files})
            file(RELATIVE_PATH rel "${src_root}" "${f}")
            get_filename_component(rel_dir "${rel}" DIRECTORY)
            if(rel_dir)
                set(loc "${dst_root}/${rel_dir}")
            else()
                set(loc "${dst_root}")
            endif()
            string(REPLACE "/" "\\" loc "${loc}")
            set_source_files_properties("${f}" PROPERTIES VS_DEPLOYMENT_CONTENT 1 VS_DEPLOYMENT_LOCATION "${loc}" HEADER_FILE_ONLY TRUE)
            list(APPEND VEXEL_CORE_CONTENT "${f}")
        endforeach()
    endforeach()
endif()

# Runtime DLLs for the core: Mesa Dozen (vulkan_dzn.dll + z-1.dll), SDL3 (UWP build), DXIL signer
if(VEXEL_WITH_CORE)
    file(TO_CMAKE_PATH "$ENV{ProgramFiles\(x86\)}/Windows Kits/10/Redist/D3D/x64/dxil.dll" VEXEL_DXIL)
    if(EXISTS "${VEXEL_DXIL}")
        list(APPEND VEXEL_RUNTIME_DLLS "${VEXEL_DXIL}")
    endif()
    foreach(dll ${VEXEL_RUNTIME_DLLS})
        get_filename_component(name "${dll}" NAME)
        configure_file("${dll}" "${CMAKE_CURRENT_BINARY_DIR}/runtime/${name}" COPYONLY)
        set(copied "${CMAKE_CURRENT_BINARY_DIR}/runtime/${name}")
        set_source_files_properties("${copied}" PROPERTIES VS_DEPLOYMENT_CONTENT 1)
        list(APPEND VEXEL_CORE_CONTENT "${copied}")
        message(STATUS "Vexel: packaging ${name}")
    endforeach()
endif()

add_executable(Vexel WIN32 ${VEXEL_SOURCES} ${VEXEL_ASSETS} ${VEXEL_EXTRA_CONTENT} ${VEXEL_CORE_CONTENT} Package.appxmanifest)
target_include_directories(Vexel PRIVATE src)
target_link_libraries(Vexel PRIVATE vexel_imgui vexel_atrac9 vexel_pugixml vexel_miniz
    WindowsApp.lib ws2_32.lib d3d12.lib dxgi.lib d3dcompiler.lib xaudio2.lib
    mfplat.lib mfreadwrite.lib mfuuid.lib windowscodecs.lib)
target_compile_definitions(Vexel PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
    "VEXEL_VERSION=\"${VEXEL_VERSION}\"")
target_compile_options(Vexel PRIVATE /EHsc /bigobj /Zc:__cplusplus /MP /utf-8)
set_target_properties(Vexel PROPERTIES
    VS_WINDOWS_TARGET_PLATFORM_MIN_VERSION "10.0.19041.0"
    VS_GLOBAL_AppxPackage true
    VS_GLOBAL_ApplicationType "Windows Store"
    VS_GLOBAL_AppxBundle "Never"
    VS_GLOBAL_GenerateAppInstallerFile false)
# The Vita3K core, built separately for Windows x64 (see .github/workflows/vexel-xbox.yml),
# linked in as static libraries. Desktop-only DLLs are delay-loaded so the app still starts
# on Xbox as long as those code paths are never used.
option(VEXEL_DEV_BUILD "Dev build extras (FTP server for logs)" ON)
if(VEXEL_DEV_BUILD)
    target_compile_definitions(Vexel PRIVATE VEXEL_DEV_BUILD=1)
endif()
option(VEXEL_WITH_CORE "Link the Vita3K core libraries" OFF)
if(VEXEL_WITH_CORE)
    file(GLOB_RECURSE VEXEL_CORE_LIBS "${VEXEL_CORE_LIB_DIR}/*.lib")
    list(FILTER VEXEL_CORE_LIBS EXCLUDE REGEX "(gtest|gmock|benchmark|Qt6|/manual-link/)")
    list(LENGTH VEXEL_CORE_LIBS VEXEL_CORE_LIB_COUNT)
    message(STATUS "Vexel: linking ${VEXEL_CORE_LIB_COUNT} core libraries from ${VEXEL_CORE_LIB_DIR}")
    target_include_directories(Vexel PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../vita3k)
    target_compile_definitions(Vexel PRIVATE VEXEL_WITH_CORE=1)
    # delayimp.lib is in the desktop VC lib folder, not the Store one
    get_filename_component(VEXEL_VC_BIN "${CMAKE_CXX_COMPILER}" DIRECTORY)
    get_filename_component(VEXEL_DELAYIMP "${VEXEL_VC_BIN}/../../../lib/x64/delayimp.lib" ABSOLUTE)
    message(STATUS "Vexel: delayimp at ${VEXEL_DELAYIMP}")
    target_link_libraries(Vexel PRIVATE ${VEXEL_CORE_LIBS}
        "${VEXEL_DELAYIMP}" kernel32.lib user32.lib gdi32.lib advapi32.lib shell32.lib ole32.lib oleaut32.lib
        setupapi.lib winmm.lib imm32.lib version.lib cfgmgr32.lib hid.lib ws2_32.lib crypt32.lib
        bcrypt.lib secur32.lib ncrypt.lib iphlpapi.lib dwmapi.lib uxtheme.lib shlwapi.lib userenv.lib
        normaliz.lib wldap32.lib mfuuid.lib strmiids.lib opengl32.lib avrt.lib pdh.lib ntdll.lib
        powrprof.lib dbghelp.lib comctl32.lib)
    foreach(dll user32 gdi32 shell32 setupapi winmm imm32 version cfgmgr32 hid dwmapi uxtheme shlwapi userenv opengl32 vulkan-1 iphlpapi wldap32 normaliz avrt pdh powrprof dbghelp comctl32)
        target_link_options(Vexel PRIVATE "/DELAYLOAD:${dll}.dll")
    endforeach()
    target_link_options(Vexel PRIVATE /IGNORE:4199 /IGNORE:4098 /IGNORE:4006 /IGNORE:4088 /FORCE:MULTIPLE /NODEFAULTLIB:libcmt.lib)
endif()

if(VEXEL_CERT_FILE)
    set_target_properties(Vexel PROPERTIES
        VS_GLOBAL_PackageCertificateKeyFile "${VEXEL_CERT_FILE}"
        VS_GLOBAL_PackageCertificateThumbprint "${VEXEL_CERT_THUMBPRINT}")
endif()
foreach(t vexel_imgui vexel_atrac9 vexel_pugixml vexel_miniz)
    target_compile_options(${t} PRIVATE /MP)
endforeach()

