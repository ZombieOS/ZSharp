cmake_minimum_required(VERSION 3.21)

# Keep the original option name so existing toolchain files can select Gen 1.
option(ZSHARP_GEN2_PREVIEW "Build Z# Generation 2 (OFF selects legacy Gen 1)" ON)
set(ZSHARP_BETA_RELEASE_VERSION "" CACHE STRING "Public version shown by an opt-in beta")
set(ZSHARP_UPDATE_VERSION "" CACHE STRING "Legacy four-part version passed to older desktop installers")
if(ZSHARP_BETA_RELEASE_VERSION OR ZSHARP_UPDATE_VERSION)
    if(NOT ZSHARP_GEN2_PREVIEW OR
       NOT ZSHARP_BETA_RELEASE_VERSION MATCHES "^[0-9]+[.][0-9]+[.][0-9]+[.][0-9]+(-beta[1-9][0-9]*([.][1-9][0-9]*)?)?$")
        message(FATAL_ERROR "Set a Gen 2 beta release version such as 2.0.0.0-beta2")
    endif()
    if(ZSHARP_UPDATE_VERSION AND NOT ZSHARP_UPDATE_VERSION MATCHES "^1[.]99[.]0[.][1-9][0-9]*$")
        message(FATAL_ERROR "Use 1.99.0.N as the legacy transition version, where N is the beta number")
    endif()
    if(NOT ZSHARP_UPDATE_VERSION AND NOT ZSHARP_BETA_RELEASE_VERSION MATCHES "-beta[1-9][0-9]*([.][1-9][0-9]*)?$")
        message(FATAL_ERROR "A numeric-only Gen 2 beta release label requires a legacy transition version")
    endif()
    if(ZSHARP_UPDATE_VERSION AND ZSHARP_BETA_RELEASE_VERSION MATCHES "-beta[0-9]+[.]")
        message(FATAL_ERROR "Clear ZSHARP_UPDATE_VERSION for a dotted beta revision")
    endif()
    if(ZSHARP_UPDATE_VERSION AND ZSHARP_BETA_RELEASE_VERSION MATCHES "-beta([1-9][0-9]*)$")
        if(NOT ZSHARP_UPDATE_VERSION STREQUAL "1.99.0.${CMAKE_MATCH_1}")
            message(FATAL_ERROR "The legacy transition version must use the same beta number")
        endif()
    endif()
endif()
if(ZSHARP_GEN2_PREVIEW)
    set(ZSHARP_BUILD_VERSION 2.0.0.0)
else()
    set(ZSHARP_BUILD_VERSION 1.5.0.0)
endif()
project(zsharp VERSION ${ZSHARP_BUILD_VERSION} LANGUAGES C)
if(MSVC)
    # The bootstrap installs one native executable, not a machine-wide VC++
    # redistributable. Keep the C and C++ runtimes inside that executable.
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
if(ANDROID)
    enable_language(CXX)
endif()

option(ZSHARP_BUILD_EXAMPLES "Build Z# integration examples" OFF)
option(ZSHARP_BUILD_GAME_RUNTIME
       "Build the SDL3 and Vulkan Z# game runtime" ON)
option(ZSHARP_ANDROID_OPENXR
       "Build the Android player for an OpenXR headset" OFF)
option(ZSHARP_CORE_ONLY
       "Build only the portable Z# language core for platform ports" OFF)
option(ZSHARP_BUNDLE_MOLTENVK
       "Bundle the official MoltenVK runtime in macOS builds" ON)

# A release label selects the desktop channel. Recompute on every configure
# so switching a build directory back to stable cannot retain the experiment.
set(ZSHARP_RYPE_BETA OFF)
if(ZSHARP_GEN2_PREVIEW AND ZSHARP_BETA_RELEASE_VERSION MATCHES "-beta[1-9][0-9]*([.][1-9][0-9]*)?$"
   AND NOT ANDROID AND NOT ZSHARP_CORE_ONLY AND CMAKE_SYSTEM_NAME MATCHES "^(Windows|Linux|Darwin)$")
    set(ZSHARP_RYPE_BETA ON)
endif()
set(ZSHARP_RYPE_STAGE "" CACHE PATH "Optional local RYPE comparison stage")
if(ZSHARP_RYPE_BETA OR NOT ZSHARP_RYPE_STAGE)
    set(ZSHARP_RYPE_STAGE "${CMAKE_CURRENT_SOURCE_DIR}/native/rype/generated")
endif()
add_subdirectory(native/core)
if(ZSHARP_CORE_ONLY)
    return()
endif()

include(CTest)
include(FetchContent)
find_package(Threads REQUIRED)

# Keep the official fallback icon inside the runtime, so applications and the
# Hub have an icon on the first launch without a network connection.
set(ZSHARP_GENERATED_INCLUDE "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${ZSHARP_GENERATED_INCLUDE}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/native/assets/zsharp.png")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/native/assets/zsharp.png"
    ZSHARP_DEFAULT_ICON_HEX HEX)
string(REGEX REPLACE "(................................)" "\\1\n"
    ZSHARP_DEFAULT_ICON_HEX "${ZSHARP_DEFAULT_ICON_HEX}")
string(REGEX REPLACE "([0-9a-fA-F][0-9a-fA-F])" "0x\\1,"
    ZSHARP_DEFAULT_ICON_BYTES "${ZSHARP_DEFAULT_ICON_HEX}")
file(WRITE "${ZSHARP_GENERATED_INCLUDE}/zsharp_default_icon.h"
    "/* Generated from native/assets/zsharp.png. */\nstatic const unsigned char zsharp_default_icon_png[] = {\n${ZSHARP_DEFAULT_ICON_BYTES}\n};\n")
unset(ZSHARP_DEFAULT_ICON_HEX)
unset(ZSHARP_DEFAULT_ICON_BYTES)

if(WIN32)
    # Embed pre-sized Windows icon images so the default can bypass PNG decoding.
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/native/assets/zsharp.ico")
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/native/assets/zsharp.ico"
        ZSHARP_WINDOWS_ICON_HEX HEX)
    string(REGEX REPLACE "(................................)" "\\1\n"
        ZSHARP_WINDOWS_ICON_HEX "${ZSHARP_WINDOWS_ICON_HEX}")
    string(REGEX REPLACE "([0-9a-fA-F][0-9a-fA-F])" "0x\\1,"
        ZSHARP_WINDOWS_ICON_BYTES "${ZSHARP_WINDOWS_ICON_HEX}")
    file(WRITE "${ZSHARP_GENERATED_INCLUDE}/zsharp_windows_icon.h"
        "/* Generated from native/assets/zsharp.ico. */\nalignas(4) static const unsigned char zsharp_windows_icon[] = {\n${ZSHARP_WINDOWS_ICON_BYTES}\n};\n")
    unset(ZSHARP_WINDOWS_ICON_HEX)
    unset(ZSHARP_WINDOWS_ICON_BYTES)
endif()

set(QJS_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(QJS_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(QJS_BUILD_LIBC OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    QuickJS
    URL https://github.com/quickjs-ng/quickjs/archive/refs/tags/v0.16.2.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    EXCLUDE_FROM_ALL
)
FetchContent_MakeAvailable(QuickJS)

set(ENABLE_PROGRAMS OFF CACHE BOOL "Build Mbed TLS command-line programs" FORCE)
set(ENABLE_TESTING OFF CACHE BOOL "Build Mbed TLS tests" FORCE)
set(DISABLE_PACKAGE_CONFIG_AND_INSTALL ON CACHE BOOL "Disable Mbed TLS installation" FORCE)
set(USE_STATIC_MBEDTLS_LIBRARY ON CACHE BOOL "Link Mbed TLS statically" FORCE)
set(USE_SHARED_MBEDTLS_LIBRARY OFF CACHE BOOL "Build shared Mbed TLS libraries" FORCE)
if(MSVC)
    set(MSVC_STATIC_RUNTIME ON CACHE BOOL "Use the static CRT for Mbed TLS" FORCE)
endif()
FetchContent_Declare(
    MbedTLS
    URL https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-3.6.8/mbedtls-3.6.8.tar.bz2
    URL_HASH SHA256=bc54b818e87f49c0b3281dd85d24adaede0e63b4e822e3fbd49c005a38b9595b
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    EXCLUDE_FROM_ALL
)
FetchContent_MakeAvailable(MbedTLS)
set_target_properties(mbedtls mbedx509 mbedcrypto PROPERTIES POSITION_INDEPENDENT_CODE ON)
add_library(zsharp_multiplayer_tls STATIC native/src/network/multiplayer_tls.c)
set_target_properties(zsharp_multiplayer_tls PROPERTIES POSITION_INDEPENDENT_CODE ON)
zsharp_enable_c23(zsharp_multiplayer_tls)
target_link_libraries(zsharp_multiplayer_tls PRIVATE MbedTLS::mbedtls)
configure_file("${mbedtls_SOURCE_DIR}/LICENSE"
    "${CMAKE_CURRENT_BINARY_DIR}/licenses/MbedTLS.txt" COPYONLY)

FetchContent_Declare(
    Lua
    URL https://www.lua.org/ftp/lua-5.5.1.tar.gz
    URL_HASH SHA256=1c4b4068d67061f2a2231ad2b5422e77acea1487ea9890f6320af614f4373dce
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_MakeAvailable(Lua)
FetchContent_Declare(
    ufbx
    URL https://codeload.github.com/ufbx/ufbx/tar.gz/26a482ae66871d7de36eb722aa060bce95bce274
    URL_HASH SHA256=18d5a7849378e3fe247b0df67cf845cb593c73172cbac0de99b5aba130542667
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    EXCLUDE_FROM_ALL
)
FetchContent_GetProperties(ufbx)
if(NOT ufbx_POPULATED)
    FetchContent_Populate(ufbx)
endif()
add_library(zsharp_ufbx STATIC "${ufbx_SOURCE_DIR}/ufbx.c")
target_include_directories(zsharp_ufbx PUBLIC "${ufbx_SOURCE_DIR}")
target_compile_features(zsharp_ufbx PRIVATE c_std_17)
set(LUA_SOURCE_DIR "${lua_SOURCE_DIR}/src")
add_library(zsharp_lua STATIC
    ${LUA_SOURCE_DIR}/lapi.c ${LUA_SOURCE_DIR}/lauxlib.c
    ${LUA_SOURCE_DIR}/lbaselib.c ${LUA_SOURCE_DIR}/lcode.c
    ${LUA_SOURCE_DIR}/lcorolib.c ${LUA_SOURCE_DIR}/lctype.c
    ${LUA_SOURCE_DIR}/ldblib.c ${LUA_SOURCE_DIR}/ldebug.c
    ${LUA_SOURCE_DIR}/ldo.c ${LUA_SOURCE_DIR}/ldump.c
    ${LUA_SOURCE_DIR}/lfunc.c ${LUA_SOURCE_DIR}/lgc.c
    ${LUA_SOURCE_DIR}/linit.c ${LUA_SOURCE_DIR}/liolib.c
    ${LUA_SOURCE_DIR}/llex.c ${LUA_SOURCE_DIR}/lmathlib.c
    ${LUA_SOURCE_DIR}/lmem.c ${LUA_SOURCE_DIR}/loadlib.c
    ${LUA_SOURCE_DIR}/lobject.c ${LUA_SOURCE_DIR}/lopcodes.c
    ${LUA_SOURCE_DIR}/loslib.c ${LUA_SOURCE_DIR}/lparser.c
    ${LUA_SOURCE_DIR}/lstate.c ${LUA_SOURCE_DIR}/lstring.c
    ${LUA_SOURCE_DIR}/lstrlib.c ${LUA_SOURCE_DIR}/ltable.c
    ${LUA_SOURCE_DIR}/ltablib.c ${LUA_SOURCE_DIR}/ltm.c
    ${LUA_SOURCE_DIR}/lundump.c ${LUA_SOURCE_DIR}/lutf8lib.c
    ${LUA_SOURCE_DIR}/lvm.c ${LUA_SOURCE_DIR}/lzio.c)
target_include_directories(zsharp_lua PUBLIC ${LUA_SOURCE_DIR})
set_target_properties(zsharp_lua PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(UNIX)
    target_compile_definitions(zsharp_lua PRIVATE LUA_USE_POSIX LUA_USE_DLOPEN)
    target_link_libraries(zsharp_lua PRIVATE ${CMAKE_DL_LIBS} m)
endif()

add_executable(zsharp
    native/src/desktop/app_icon.c
    native/src/interop/c_syntax.c
    native/src/interop/interop_process.c
    native/src/interop/interop_embedded.c
    native/src/interop/interop_script.c
    native/src/interop/interop_script_lua.c
    native/src/game/achievement.c
    native/src/desktop/desktop.c
    native/src/desktop/desktop_api.c
    native/src/desktop/desktop_panels.c
    native/src/desktop/hardware_stats.c
    native/src/media/audio_api.c
    native/src/media/speech_api.c
    native/src/media/speech_input.c
    native/src/desktop/hub.c
    native/src/game/game_runtime.c
    native/src/game/game_addons.c
    native/src/game/game_animation.c
    native/src/game/game_spring.c
    native/src/game/game_navigation.c
    native/src/game/game_model.c
    native/src/game/game_avatar.c
    native/src/game/game_instances.c
    native/src/game/game_projection.c
    native/src/game/game_vulkan.c
    native/src/main.c
    native/src/kernel/kernel.c
    native/src/kernel/kernel_parse.c
    native/src/kernel/kernel_package.c
    native/src/cli/cli_fs.c
    native/src/cli/cli_list.c
    native/src/cli/cli_process.c
    native/src/cli/cli_zip.c
    native/src/cli/cli_launcher.c
    native/src/interop/compileccpp.c
    native/src/interop/compilekotlin.c
    native/src/projects/package.c
    native/src/projects/package_ignore.c
    native/src/projects/zattributes.c
    native/src/window/paint.c
    native/src/window/style_transition.c
    native/src/projects/project.c
    native/src/interop/provider_loader.c
    native/src/projects/publisher.c
    native/src/projects/registry.c
    native/src/vm/runtime_report.c
    native/src/projects/settings.c
    native/src/cli/terminal.c
    native/src/desktop/updater.c
    native/src/vm/vm.c
    native/src/network/multiplayer.c
    native/src/window/window.c
    native/src/window/window_runtime.c
    native/src/window/window_style.c
    native/src/window/window_layout.c
    native/src/window/window_linux.c
    native/src/window/window_macos.c
)

set(zsharp_parser_sources
    language/bytecode.c language/bytecode.h
    interop/c_syntax.c
    language/decimal.c language/decimal.h
    language/lexer.c language/lexer.h
    projects/package.c projects/package.h
    language/parser.c language/parser.h
    projects/project.c language/system_ops.h)
set(zsharp_parser_hashes "")
foreach(source IN LISTS zsharp_parser_sources)
    set(source "${CMAKE_CURRENT_SOURCE_DIR}/native/src/${source}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}")
    file(SHA256 "${source}" source_hash)
    string(APPEND zsharp_parser_hashes "${source_hash}")
endforeach()
string(SHA256 zsharp_parser_cache_id "${zsharp_parser_hashes}")
target_compile_definitions(zsharp PRIVATE
    ZSHARP_PARSER_CACHE_ID="${zsharp_parser_cache_id}")

if(ANDROID AND ZSHARP_BUILD_GAME_RUNTIME)
    # Android players ship the runtime without the desktop CLI or packaging tools.
    add_library(zsharp_android_vm SHARED
        native/src/desktop/app_icon.c
        native/src/interop/c_syntax.c
        native/src/interop/interop_embedded.c
        native/src/interop/interop_script.c
        native/src/interop/interop_script_lua.c
        native/src/android/android_vm_bridge.c
        native/src/android/player_metadata.c
        native/src/android/player_runtime.c
        native/src/android/player_unsupported.c
        native/src/game/achievement.c
        native/src/desktop/desktop.c
        native/src/media/audio_api.c
        native/src/media/speech_api.c
        native/src/desktop/hub.c
        native/src/game/game_runtime.c
        native/src/game/game_addons.c
        native/src/game/game_animation.c
        native/src/game/game_spring.c
        native/src/game/game_navigation.c
        native/src/game/game_model.c
        native/src/game/game_avatar.c
        native/src/game/game_instances.c
        native/src/game/game_projection.c
        native/src/game/game_vulkan.c
        native/src/projects/package.c
        native/src/projects/package_ignore.c
        native/src/projects/zattributes.c
        native/src/window/paint.c
        native/src/window/style_transition.c
        native/src/projects/project.c
        native/src/interop/provider_loader.c
        native/src/projects/publisher.c
        native/src/projects/registry.c
        native/src/projects/settings.c
        native/src/cli/terminal.c
        native/src/desktop/updater.c
        native/src/vm/vm.c
        native/src/network/multiplayer.c
        native/src/window/window.c
        native/src/android/window_android.c
        native/src/window/window_runtime.c
        native/src/window/window_style.c
        native/src/window/window_layout.c
    )
    target_include_directories(zsharp_android_vm PRIVATE native/include native/src
        "${ZSHARP_GENERATED_INCLUDE}")
    target_compile_definitions(zsharp_android_vm PRIVATE ZSHARP_PLAYER_ONLY=1)
    target_compile_options(zsharp_android_vm PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(zsharp_android_vm PRIVATE "LINKER:--gc-sections" "LINKER:--exclude-libs,ALL")
    zsharp_enable_c23(zsharp_android_vm)
    set_target_properties(zsharp_android_vm PROPERTIES LINKER_LANGUAGE CXX
        C_VISIBILITY_PRESET hidden CXX_VISIBILITY_PRESET hidden)
    target_link_libraries(zsharp_android_vm PRIVATE
        zsharp_language_core qjs zsharp_lua zsharp_ufbx zsharp_multiplayer_tls
        Threads::Threads ${CMAKE_DL_LIBS} m log)
endif()

add_custom_target(zsharp_python_helpers
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:zsharp>/python"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/native/python/zsharp_bridge.py"
            "$<TARGET_FILE_DIR:zsharp>/python/zsharp_bridge.py"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/native/python/zsharp_network.py"
            "$<TARGET_FILE_DIR:zsharp>/python/zsharp_network.py"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/native/python/zsharp_voice.py"
            "$<TARGET_FILE_DIR:zsharp>/python/zsharp_voice.py"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/native/python/zsharp_speech_input.py"
            "$<TARGET_FILE_DIR:zsharp>/python/zsharp_speech_input.py"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/install-speech-components.py"
            "$<TARGET_FILE_DIR:zsharp>/python/install-speech-components.py"
    VERBATIM)
add_dependencies(zsharp zsharp_python_helpers)

# Managed helpers are portable assets. Toolchains are optional for development
# builds, while release CI installs both so every desktop archive ships them.
find_package(Java 17 COMPONENTS Development QUIET)
find_program(ZSHARP_DOTNET_EXECUTABLE NAMES dotnet)
set(ZSHARP_DOTNET_SDK_AVAILABLE FALSE)
if(ZSHARP_DOTNET_EXECUTABLE)
    execute_process(COMMAND "${ZSHARP_DOTNET_EXECUTABLE}" --list-sdks
        OUTPUT_VARIABLE ZSHARP_DOTNET_SDKS RESULT_VARIABLE ZSHARP_DOTNET_SDK_RESULT
        ERROR_QUIET)
    if(ZSHARP_DOTNET_SDK_RESULT EQUAL 0 AND
       ZSHARP_DOTNET_SDKS MATCHES "(^|\n)(8|9|[1-9][0-9]+)\\.")
        set(ZSHARP_DOTNET_SDK_AVAILABLE TRUE)
    endif()
endif()
find_program(ZSHARP_GO_EXECUTABLE NAMES go)
find_program(ZSHARP_RUBY_EXECUTABLE NAMES ruby)
set(ZSHARP_INTEROP_BUILD "${CMAKE_CURRENT_BINARY_DIR}/interop-build")
set(ZSHARP_INTEROP_DEPENDENCIES)
if(Java_FOUND AND NOT ANDROID)
    file(GLOB ZSHARP_JAVA_INTEROP_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/native/interop/java/src/ZSharp/*.java")
    add_custom_command(OUTPUT "${ZSHARP_INTEROP_BUILD}/java/zsharp-java-worker.jar"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${ZSHARP_INTEROP_BUILD}/java/classes"
        COMMAND "${Java_JAVAC_EXECUTABLE}" --release 17 -encoding UTF-8
            -d "${ZSHARP_INTEROP_BUILD}/java/classes" ${ZSHARP_JAVA_INTEROP_SOURCES}
        COMMAND "${Java_JAR_EXECUTABLE}" --create
            --file "${ZSHARP_INTEROP_BUILD}/java/zsharp-java-worker.jar"
            -C "${ZSHARP_INTEROP_BUILD}/java/classes" .
        DEPENDS ${ZSHARP_JAVA_INTEROP_SOURCES}
        VERBATIM)
    add_custom_target(zsharp_java_interop_worker
        DEPENDS "${ZSHARP_INTEROP_BUILD}/java/zsharp-java-worker.jar")
    list(APPEND ZSHARP_INTEROP_DEPENDENCIES zsharp_java_interop_worker)
else()
    message(STATUS "Java 17+ development tools not found: shipping Java SDK sources without a rebuilt worker JAR")
endif()
if(ZSHARP_DOTNET_SDK_AVAILABLE AND NOT ANDROID)
    file(GLOB ZSHARP_CSHARP_INTEROP_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/native/interop/csharp/*.cs"
        "${CMAKE_CURRENT_SOURCE_DIR}/native/interop/csharp/*.csproj")
    add_custom_command(OUTPUT "${ZSHARP_INTEROP_BUILD}/csharp/ZSharp.Interop.Worker.dll"
        COMMAND "${ZSHARP_DOTNET_EXECUTABLE}" build
            "${CMAKE_CURRENT_SOURCE_DIR}/native/interop/csharp/ZSharp.Interop.Worker.csproj"
            --configuration Release --nologo
            --artifacts-path "${ZSHARP_INTEROP_BUILD}/dotnet"
            --output "${ZSHARP_INTEROP_BUILD}/csharp"
        DEPENDS ${ZSHARP_CSHARP_INTEROP_SOURCES}
        VERBATIM)
    add_custom_target(zsharp_csharp_interop_worker
        DEPENDS "${ZSHARP_INTEROP_BUILD}/csharp/ZSharp.Interop.Worker.dll")
    list(APPEND ZSHARP_INTEROP_DEPENDENCIES zsharp_csharp_interop_worker)
else()
    message(STATUS ".NET SDK not found: shipping C# SDK sources without a rebuilt managed worker")
endif()
add_custom_target(zsharp_interop_helpers ALL
    COMMAND ${CMAKE_COMMAND}
        "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/native/interop"
        "-DBUILD=${ZSHARP_INTEROP_BUILD}"
        "-DDESTINATION=$<TARGET_FILE_DIR:zsharp>/interop"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tools/stage-interop.cmake"
    DEPENDS ${ZSHARP_INTEROP_DEPENDENCIES}
    VERBATIM)
add_dependencies(zsharp zsharp_interop_helpers)

if(MSVC)
    get_filename_component(ZSHARP_MSVC_TOOL_DIRECTORY "${CMAKE_LINKER}" DIRECTORY)
    # ClangCL can select lld-link outside the MSVC bin directory. Visual
    # Studio generators know their installation even without a developer
    # shell. Prefer a native host binary, then a compatible x64/x86 tool.
    set(zsharp_dumpbin_hints "${ZSHARP_MSVC_TOOL_DIRECTORY}")
    if(CMAKE_GENERATOR_INSTANCE)
        string(REGEX REPLACE ",.*$" "" zsharp_vs_root "${CMAKE_GENERATOR_INSTANCE}")
        file(GLOB zsharp_msvc_dirs LIST_DIRECTORIES true
             "${zsharp_vs_root}/VC/Tools/MSVC/*")
        list(SORT zsharp_msvc_dirs COMPARE NATURAL ORDER DESCENDING)
        foreach(toolset IN LISTS zsharp_msvc_dirs)
            if(CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "^(ARM64|arm64|aarch64)$")
                list(APPEND zsharp_dumpbin_hints "${toolset}/bin/Hostarm64/arm64")
            endif()
            list(APPEND zsharp_dumpbin_hints "${toolset}/bin/Hostx64/x64"
                 "${toolset}/bin/Hostx86/x86")
        endforeach()
    endif()
    find_program(ZSHARP_DUMPBIN_EXECUTABLE NAMES dumpbin
        HINTS ${zsharp_dumpbin_hints} REQUIRED)
    # Also runs in release CI, where BUILD_TESTING is off. A developer machine
    # already has the redistributable and cannot otherwise expose this omission.
    add_custom_command(TARGET zsharp POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            "-DRUNTIME=$<TARGET_FILE:zsharp>"
            "-DDUMPBIN=${ZSHARP_DUMPBIN_EXECUTABLE}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/installer/windows-runtime-dependencies.cmake"
        VERBATIM)
endif()

add_executable(zsharp_installer
    installer/main.c
    native/src/language/hash.c
)
set_target_properties(zsharp_installer PROPERTIES OUTPUT_NAME "zsharp-installer")
if(WIN32)
    add_executable(zsharp_setup WIN32
        installer/main.c
        native/src/language/hash.c
    )
    target_compile_definitions(zsharp_setup PRIVATE ZSHARP_INSTALLER_GUI=1)
    target_include_directories(zsharp_setup PRIVATE native/src)
    zsharp_enable_c23(zsharp_setup)
    target_link_libraries(zsharp_setup PRIVATE
        winhttp advapi32 user32 gdi32 shell32 comctl32)
    set_target_properties(zsharp_setup PROPERTIES OUTPUT_NAME "zsharp-setup")

    # The narrow CRT entry points and Win32 file APIs must interpret paths as
    # UTF-8, including before main() runs. Changing the console code page alone
    # does not affect argv. Share the standalone setup manifest with the CLI.
    if(MSVC)
        # Let the linker merge with its generated manifest.
        set(zsharp_windows_manifest installer/windows.manifest)
    else()
        enable_language(RC)
        add_library(zsharp_windows_manifest OBJECT installer/windows.rc)
        set_property(SOURCE installer/windows.rc APPEND PROPERTY OBJECT_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/installer/windows.manifest")
        set(zsharp_windows_manifest "$<TARGET_OBJECTS:zsharp_windows_manifest>")
    endif()
    target_sources(zsharp PRIVATE "${zsharp_windows_manifest}")
    target_sources(zsharp_installer PRIVATE "${zsharp_windows_manifest}")
    target_sources(zsharp_setup PRIVATE "${zsharp_windows_manifest}")
endif()

target_include_directories(zsharp PRIVATE native/include "${ZSHARP_GENERATED_INCLUDE}")
if(ZSHARP_BETA_RELEASE_VERSION)
    target_compile_definitions(zsharp PRIVATE
        ZSHARP_BETA_RELEASE_VERSION="${ZSHARP_BETA_RELEASE_VERSION}")
endif()
if(ZSHARP_UPDATE_VERSION)
    target_compile_definitions(zsharp PRIVATE
        ZSHARP_UPDATE_VERSION="${ZSHARP_UPDATE_VERSION}")
endif()
target_include_directories(zsharp_installer PRIVATE native/src)
zsharp_enable_c23(zsharp)
if(WIN32)
    add_executable(zsharp_cli_stub native/src/cli/cli_launcher.c)
    target_compile_definitions(zsharp_cli_stub PRIVATE ZSHARP_CLI_STUB=1)
    zsharp_enable_c23(zsharp_cli_stub)
    target_link_libraries(zsharp_cli_stub PRIVATE shell32)
    set(cli_stub_header "${CMAKE_CURRENT_BINARY_DIR}/generated-cli/cli_launcher_stub.h")
    add_custom_command(OUTPUT "${cli_stub_header}"
        COMMAND "${CMAKE_COMMAND}" "-DINPUT=$<TARGET_FILE:zsharp_cli_stub>"
                "-DOUTPUT=${cli_stub_header}" -P "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed-cli-stub.cmake"
        DEPENDS zsharp_cli_stub tools/embed-cli-stub.cmake VERBATIM)
    target_sources(zsharp PRIVATE "${cli_stub_header}")
    target_include_directories(zsharp PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated-cli")
endif()
zsharp_enable_c23(zsharp_installer)
target_link_libraries(zsharp PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)
target_link_libraries(zsharp PRIVATE zsharp_language_core)
target_link_libraries(zsharp PRIVATE qjs)
target_link_libraries(zsharp PRIVATE zsharp_lua)
target_link_libraries(zsharp PRIVATE zsharp_ufbx zsharp_multiplayer_tls)

if(ZSHARP_GEN2_PREVIEW AND NOT ANDROID)
    FetchContent_Declare(WebSQLite
        URL https://www.sqlite.org/2026/sqlite-amalgamation-3550000.zip
        URL_HASH SHA256=c3408626159420e3096ff78825648787eb92e3e1250ecbae1ea096cfeb1fd782
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    # Includes upstream security fixes after the v1.16 tag.
    FetchContent_Declare(WebHTTP
        URL https://codeload.github.com/civetweb/civetweb/tar.gz/d110e8731c6aa0fcd04504deb449bdb773cfb9da
        URL_HASH SHA256=1ded5e2635222c63e12014f9590f9c6a611de4a349f23f37a84564394557d0af
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        SOURCE_SUBDIR zsharp-unused)
    FetchContent_MakeAvailable(WebSQLite WebHTTP)
    add_library(zsharp_sqlite STATIC "${websqlite_SOURCE_DIR}/sqlite3.c")
    target_include_directories(zsharp_sqlite PUBLIC "${websqlite_SOURCE_DIR}")
    target_compile_definitions(zsharp_sqlite PRIVATE SQLITE_THREADSAFE=1 SQLITE_OMIT_LOAD_EXTENSION)
    add_library(zsharp_civetweb STATIC "${webhttp_SOURCE_DIR}/src/civetweb.c")
    target_include_directories(zsharp_civetweb PUBLIC "${webhttp_SOURCE_DIR}/include")
    target_compile_definitions(zsharp_civetweb PRIVATE NO_SSL NO_CGI NO_FILES BUILD_DATE="ZSharp")
    target_link_libraries(zsharp_civetweb PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
    if(WIN32)
        target_link_libraries(zsharp_civetweb PRIVATE ws2_32)
    endif()
    target_sources(zsharp PRIVATE native/src/web/web_env.c native/src/web/web_data.c native/src/web/web_server.c)
    target_compile_definitions(zsharp PRIVATE ZSHARP_NATIVE_WEB=1)
    target_link_libraries(zsharp PRIVATE zsharp_sqlite zsharp_civetweb MbedTLS::mbedcrypto)
    add_custom_command(TARGET zsharp POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:zsharp>/licenses"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${webhttp_SOURCE_DIR}/LICENSE.md" "$<TARGET_FILE_DIR:zsharp>/licenses/CivetWeb-LICENSE.md"
        VERBATIM)
    install(FILES "${webhttp_SOURCE_DIR}/LICENSE.md" DESTINATION licenses RENAME CivetWeb-LICENSE.md)
    if(BUILD_TESTING)
        add_executable(zsharp_test_web_data tests/web/web-data-tests.c native/src/web/web_data.c)
        target_include_directories(zsharp_test_web_data PRIVATE native/src)
        target_link_libraries(zsharp_test_web_data PRIVATE zsharp_sqlite MbedTLS::mbedcrypto)
        zsharp_enable_c23(zsharp_test_web_data)
        add_test(NAME zsharp_web_data COMMAND zsharp_test_web_data)
    endif()
endif()

if(ZSHARP_BUILD_GAME_RUNTIME)
    include(FetchContent)

    if(ANDROID)
        set(SDL_SHARED ON CACHE BOOL "" FORCE)
        set(SDL_STATIC OFF CACHE BOOL "" FORCE)
    else()
        set(SDL_SHARED OFF CACHE BOOL "" FORCE)
        set(SDL_STATIC ON CACHE BOOL "" FORCE)
    endif()
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    set(SDL_TESTS OFF CACHE BOOL "" FORCE)
    set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(
        SDL3
        URL https://github.com/libsdl-org/SDL/releases/download/release-3.4.10/SDL3-3.4.10.tar.gz
        URL_HASH SHA256=12b34280415ec8418c864408b93d008a20a6530687ee613d60bfbd20411f2785
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        EXCLUDE_FROM_ALL
    )
    FetchContent_Declare(
        VulkanHeaders
        URL https://github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/v1.4.350.tar.gz
        URL_HASH SHA256=6dd105e5cc7ddab6e7b611ae2c1872740d1727557cc8bf9daf13d6de1e4b3999
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        EXCLUDE_FROM_ALL
    )
    FetchContent_MakeAvailable(SDL3 VulkanHeaders)
    if(WIN32)
        enable_language(CXX)
        set(BUILD_API_LAYERS OFF CACHE BOOL "" FORCE)
        set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
        set(BUILD_CONFORMANCE_TESTS OFF CACHE BOOL "" FORCE)
        set(BUILD_LOADER ON CACHE BOOL "" FORCE)
        set(DYNAMIC_LOADER OFF CACHE BOOL "" FORCE)
        FetchContent_Declare(OpenXRSDK
            URL https://github.com/KhronosGroup/OpenXR-SDK/archive/refs/tags/release-1.1.53.tar.gz
            URL_HASH SHA256=3ccd6835e213e3226e828660b80b8e2178f1571ba743f16088c942ebce84f6ef
            DOWNLOAD_EXTRACT_TIMESTAMP TRUE EXCLUDE_FROM_ALL)
        FetchContent_MakeAvailable(OpenXRSDK)
        if(MSVC)
            # The SDK overrides the parent CRT selection for its static loader.
            # Match the VM and the other static libraries to avoid /MD mixing.
            set_property(TARGET openxr_loader PROPERTY MSVC_RUNTIME_LIBRARY
                "${CMAKE_MSVC_RUNTIME_LIBRARY}")
        endif()
        target_sources(zsharp PRIVATE native/src/xr/game_xr.cpp)
        # Visual Studio evaluates target-wide COMPILE_LANGUAGE as CXX for
        # mixed targets. Keep C23 enabled on the C files alongside OpenXR.
        if(CMAKE_GENERATOR MATCHES "^Visual Studio" AND CMAKE_C_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
            get_target_property(zsharp_runtime_files zsharp SOURCES)
            foreach(source IN LISTS zsharp_runtime_files)
                if(source MATCHES "[.]c$")
                    set_property(SOURCE "${source}" APPEND PROPERTY COMPILE_OPTIONS "/clang:-std=c23")
                endif()
            endforeach()
        endif()
        target_compile_features(zsharp PRIVATE cxx_std_17)
        target_compile_definitions(zsharp PRIVATE ZSHARP_HAS_OPENXR=1)
        target_link_libraries(zsharp PRIVATE OpenXR::openxr_loader)
        install(FILES "${openxrsdk_SOURCE_DIR}/LICENSE" DESTINATION licenses RENAME OPENXR-LICENSE.txt)
    endif()
    target_compile_definitions(zsharp PRIVATE ZSHARP_HAS_GAME_RUNTIME=1)
    if(ANDROID)
        target_link_libraries(zsharp PRIVATE SDL3::SDL3-shared Vulkan::Headers)
    else()
        target_link_libraries(zsharp PRIVATE SDL3::SDL3-static Vulkan::Headers)
    endif()
    if(ANDROID)
        target_compile_definitions(zsharp_android_vm PRIVATE ZSHARP_HAS_GAME_RUNTIME=1)
        target_link_libraries(zsharp_android_vm PRIVATE SDL3::SDL3-shared Vulkan::Headers)
        if(ZSHARP_ANDROID_OPENXR)
            include(mobile/android/vr/openxr.cmake)
        endif()
    endif()

    if(APPLE AND ZSHARP_BUNDLE_MOLTENVK)
        FetchContent_Declare(
            MoltenVKPackage
            URL https://github.com/KhronosGroup/MoltenVK/releases/download/v1.4.2/MoltenVK-macos.tar
            URL_HASH SHA256=f95765a6229cb7b915990a2890ce12ebe36a730b021545d3d52ae69ce4c4024e
            DOWNLOAD_EXTRACT_TIMESTAMP TRUE
            EXCLUDE_FROM_ALL
        )
        FetchContent_MakeAvailable(MoltenVKPackage)
        set(ZSHARP_MOLTENVK_DYLIB
            "${moltenvkpackage_SOURCE_DIR}/MoltenVK/dynamic/dylib/macOS/libMoltenVK.dylib")
        if(NOT EXISTS "${ZSHARP_MOLTENVK_DYLIB}")
            message(FATAL_ERROR
                "The pinned MoltenVK package did not contain the expected runtime: "
                "${ZSHARP_MOLTENVK_DYLIB}")
        endif()
        target_compile_definitions(
            zsharp PRIVATE
            ZSHARP_BUNDLED_MOLTENVK_NAME="libMoltenVK.dylib")
        add_custom_command(
            TARGET zsharp POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${ZSHARP_MOLTENVK_DYLIB}"
                    "$<TARGET_FILE_DIR:zsharp>/libMoltenVK.dylib"
            VERBATIM)
        install(FILES "${ZSHARP_MOLTENVK_DYLIB}" DESTINATION bin)
    endif()
endif()

if(NOT WIN32)
    target_link_libraries(zsharp PRIVATE m)
endif()

if(APPLE)
    # The Darwin SDK hides O_NOFOLLOW and mkdtemp in strict POSIX mode.
    set_property(SOURCE native/src/cli/cli_fs.c native/src/cli/cli_list.c
                        native/src/interop/compilekotlin.c
                 APPEND PROPERTY COMPILE_DEFINITIONS _DARWIN_C_SOURCE=1)
    # The command-line ZVM also needs a usage description for macOS TCC; it is
    # not necessarily launched from an .app bundle with an external Info.plist.
    configure_file(native/macos/Info.plist.in
        "${CMAKE_CURRENT_BINARY_DIR}/zsharp-runtime-Info.plist" @ONLY)
    target_link_options(zsharp PRIVATE
        "LINKER:-sectcreate,__TEXT,__info_plist,${CMAKE_CURRENT_BINARY_DIR}/zsharp-runtime-Info.plist")
endif()

if(WIN32)
    target_link_libraries(zsharp PRIVATE user32 gdi32 ole32 windowscodecs
                                            shell32 advapi32 uuid sapi oleaut32 ws2_32)
    target_link_libraries(zsharp_installer PRIVATE winhttp advapi32 user32 shell32)
endif()

if(MSVC)
    target_compile_options(zsharp PRIVATE /W4 /permissive-)
    target_compile_options(zsharp_installer PRIVATE /W4 /permissive-)
else()
    target_compile_options(zsharp PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(zsharp_installer PRIVATE -Wall -Wextra -Wpedantic)
endif()

install(TARGETS zsharp zsharp_installer RUNTIME DESTINATION bin)
if(ZSHARP_RYPE_BETA)
    configure_file(native/rype/generated/LICENSE licenses/RYPE.txt COPYONLY)
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/licenses/RYPE.txt" DESTINATION licenses)
endif()
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/licenses/MbedTLS.txt" DESTINATION licenses)
if(WIN32)
    install(TARGETS zsharp_setup RUNTIME DESTINATION bin)
endif()
install(FILES native/python/zsharp_bridge.py DESTINATION bin/python)
install(FILES native/python/zsharp_network.py DESTINATION bin/python)
install(FILES native/python/zsharp_voice.py native/python/zsharp_speech_input.py
        DESTINATION bin/python)
install(FILES tools/install-speech-components.py DESTINATION bin/python)
install(DIRECTORY "$<TARGET_FILE_DIR:zsharp>/interop/" DESTINATION bin/interop
        OPTIONAL)
install(FILES native/rust/zsharp_ffi.rs DESTINATION share/zsharp/rust)
install(FILES
    native/include/zsharp.h
    native/include/zsharp_cpp.h
    native/include/zsharp_c.h
    native/include/zsharp_rust.h
    native/include/zsharp_provider.h
    native/include/zsharp_interop.h
    native/include/zsharp_kotlin.h
    DESTINATION include
)
# Preserve the original installed guide paths for existing local links.
install(FILES
    LICENSE README.md CHANGELOG.md
    docs/LANGUAGE.md docs/SYNTAX.md docs/BYTECODE.md
    docs/PROVIDERS.md docs/UNINSTALL.md docs/INSTALLING.md
    DESTINATION share/doc/zsharp
)
install(DIRECTORY docs/ DESTINATION share/doc/zsharp/docs FILES_MATCHING PATTERN "*.md")

if(ZSHARP_BUILD_EXAMPLES)
    add_library(zsharp_mock_provider SHARED
        examples/providers/mock_provider.c
    )
    target_include_directories(zsharp_mock_provider PRIVATE native/include)
    zsharp_enable_c23(zsharp_mock_provider)
endif()

set(CPACK_PACKAGE_NAME "zsharp")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_FILE_NAME
    "zsharp-${PROJECT_VERSION}-${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}")
set(CPACK_GENERATOR "ZIP")
include(CPack)

if(BUILD_TESTING)
    set(expected_runtime_version "${PROJECT_VERSION}")
    if(ZSHARP_BETA_RELEASE_VERSION)
        set(expected_runtime_version "${ZSHARP_BETA_RELEASE_VERSION}")
    endif()
    string(REPLACE "." "[.]" version_pattern "${expected_runtime_version}")
    add_test(NAME zsharp_runtime_version COMMAND zsharp --version)
    set_tests_properties(zsharp_runtime_version PROPERTIES
        PASS_REGULAR_EXPRESSION "^Z# ${version_pattern}[\r\n]*$")

    add_executable(zsharp_test_package_executable tests/packages/package-executable-tests.c)
    target_include_directories(zsharp_test_package_executable PRIVATE native/src)
    zsharp_enable_c23(zsharp_test_package_executable)
    add_test(NAME zsharp_package_executable COMMAND zsharp_test_package_executable)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # Exercise the phone package loader on a host, without JNI, SDL or a display.
        add_executable(zsharp_test_player_source tests/android/player-source-tests.c
            native/src/android/player_runtime.c native/src/projects/project.c
            native/src/projects/settings.c native/src/projects/package_ignore.c
            native/src/projects/zattributes.c)
        target_compile_definitions(zsharp_test_player_source PRIVATE ZSHARP_PLAYER_ONLY=1)
        target_compile_options(zsharp_test_player_source PRIVATE -ffunction-sections -fdata-sections)
        target_link_options(zsharp_test_player_source PRIVATE "LINKER:--gc-sections")
        target_link_libraries(zsharp_test_player_source PRIVATE zsharp_language_core m Threads::Threads)
        add_test(NAME zsharp_player_source COMMAND zsharp_test_player_source
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/mobile-pocket-counter"
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/mobile-beacon-relay")
    endif()
    enable_language(CXX)
    add_executable(zsharp_test_interop_process tests/interop/interop-process-tests.c
        native/src/interop/interop_process.c)
    target_include_directories(zsharp_test_interop_process PRIVATE native/src)
    zsharp_enable_c23(zsharp_test_interop_process)
    add_test(NAME zsharp_interop_process COMMAND zsharp_test_interop_process
        "${CMAKE_CURRENT_BINARY_DIR}/owned interop process fixture")
    set_tests_properties(zsharp_interop_process PROPERTIES TIMEOUT 25)
    add_library(zsharp_test_interop_c_v2 SHARED tests/interop/native-v2/fixture.c)
    add_library(zsharp_test_interop_cpp_v2 SHARED tests/interop/native-v2/fixture.cpp)
    target_include_directories(zsharp_test_interop_c_v2 PRIVATE native/include)
    target_include_directories(zsharp_test_interop_cpp_v2 PRIVATE native/include)
    zsharp_enable_c23(zsharp_test_interop_c_v2)
    target_compile_features(zsharp_test_interop_cpp_v2 PRIVATE cxx_std_17)
    add_executable(zsharp_test_interop_native_abi tests/interop/native-v2/abi-tests.c)
    target_include_directories(zsharp_test_interop_native_abi PRIVATE native/include)
    zsharp_enable_c23(zsharp_test_interop_native_abi)
    target_link_libraries(zsharp_test_interop_native_abi PRIVATE ${CMAKE_DL_LIBS})
    add_test(NAME zsharp_interop_native_abi COMMAND zsharp_test_interop_native_abi
        "$<TARGET_FILE:zsharp_test_interop_c_v2>" "$<TARGET_FILE:zsharp_test_interop_cpp_v2>")
    add_executable(zsharp_test_interop_native_backend tests/interop/native-v2/backend-tests.c
        native/src/interop/interop_embedded.c)
    target_include_directories(zsharp_test_interop_native_backend PRIVATE native/include native/src)
    zsharp_enable_c23(zsharp_test_interop_native_backend)
    target_link_libraries(zsharp_test_interop_native_backend PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
    add_test(NAME zsharp_interop_native_backend COMMAND zsharp_test_interop_native_backend
        "$<TARGET_FILE:zsharp_test_interop_c_v2>" "$<TARGET_FILE:zsharp_test_c_module>")
    add_executable(zsharp_test_foreign_imports tests/interop/foreign-import-tests.c)
    target_link_libraries(zsharp_test_foreign_imports PRIVATE zsharp_language_core)
    add_test(NAME zsharp_foreign_imports COMMAND zsharp_test_foreign_imports
        "${CMAKE_CURRENT_BINARY_DIR}/foreign-import-tests.zbc")
    add_executable(zsharp_test_interop_script tests/interop/managed/script-tests.c
        native/src/interop/interop_script.c native/src/interop/interop_script_lua.c)
    target_include_directories(zsharp_test_interop_script PRIVATE native/src)
    zsharp_enable_c23(zsharp_test_interop_script)
    target_link_libraries(zsharp_test_interop_script PRIVATE qjs zsharp_lua Threads::Threads)
    add_test(NAME zsharp_interop_javascript COMMAND zsharp_test_interop_script
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/interop/managed/ScriptSample.js"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/interop/managed/ScriptLegacy.js"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/interop/managed/ScriptDefault.js")
    set_tests_properties(zsharp_interop_javascript PROPERTIES TIMEOUT 20)
    add_executable(zsharp_test_interop_lua tests/interop/managed/lua-tests.c
        native/src/interop/interop_script_lua.c)
    target_include_directories(zsharp_test_interop_lua PRIVATE native/src)
    zsharp_enable_c23(zsharp_test_interop_lua)
    target_link_libraries(zsharp_test_interop_lua PRIVATE qjs zsharp_lua Threads::Threads)
    add_test(NAME zsharp_interop_lua COMMAND zsharp_test_interop_lua
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/interop/managed/LuaSample.lua")
    set_tests_properties(zsharp_interop_lua PROPERTIES TIMEOUT 20)
    add_executable(zsharp_test_foreign_object_syntax tests/interop/foreign-object-syntax-tests.c)
    target_link_libraries(zsharp_test_foreign_object_syntax PRIVATE zsharp_language_core)
    add_test(NAME zsharp_foreign_object_syntax COMMAND zsharp_test_foreign_object_syntax
        "${CMAKE_CURRENT_BINARY_DIR}/foreign-object-syntax-tests.zbc")
    if(ZSHARP_GO_EXECUTABLE)
        add_test(NAME zsharp_interop_go COMMAND ${CMAKE_COMMAND} -E env GOWORK=off
            "${ZSHARP_GO_EXECUTABLE}" test ./...)
        set_tests_properties(zsharp_interop_go PROPERTIES
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/native/interop/go" TIMEOUT 90)
    endif()
    if(ZSHARP_RUBY_EXECUTABLE)
        add_test(NAME zsharp_interop_ruby COMMAND "${ZSHARP_RUBY_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/native/interop/ruby/zsharp_worker_test.rb")
        set_tests_properties(zsharp_interop_ruby PROPERTIES TIMEOUT 30)
    endif()
    if(WIN32 AND TARGET openxr_loader)
        add_executable(zsharp_test_xr_d3d11 tests/xr/xr-d3d11-tests.cpp)
        target_include_directories(zsharp_test_xr_d3d11 PRIVATE native/src)
        add_test(NAME zsharp_xr_d3d11 COMMAND zsharp_test_xr_d3d11)
        # MR/passthrough is deferred; retain the experiment but do not build it.
        # add_executable(zsharp_test_xr_passthrough tests/xr/xr-passthrough-tests.cpp)
        # target_include_directories(zsharp_test_xr_passthrough PRIVATE native/src)
        # target_compile_features(zsharp_test_xr_passthrough PRIVATE cxx_std_17)
        # target_link_libraries(zsharp_test_xr_passthrough PRIVATE openxr_loader)
        # add_test(NAME zsharp_xr_passthrough COMMAND zsharp_test_xr_passthrough)
        add_executable(zsharp_test_xr_hand_backend tests/xr/xr-hand-backend-tests.cpp)
        target_include_directories(zsharp_test_xr_hand_backend PRIVATE native/src)
        target_compile_features(zsharp_test_xr_hand_backend PRIVATE cxx_std_17)
        target_link_libraries(zsharp_test_xr_hand_backend PRIVATE openxr_loader zsharp_language_core)
        add_test(NAME zsharp_xr_hand_backend COMMAND zsharp_test_xr_hand_backend)
    endif()
    add_executable(zsharp_test_xr tests/xr/xr-tests.c)
    target_link_libraries(zsharp_test_xr PRIVATE zsharp_language_core)
    if(NOT WIN32)
        target_link_libraries(zsharp_test_xr PRIVATE m)
    endif()
    add_test(NAME zsharp_xr COMMAND zsharp_test_xr)
    add_executable(zsharp_test_gamepad tests/game/gamepad-tests.c)
    target_link_libraries(zsharp_test_gamepad PRIVATE zsharp_language_core)
    if(NOT WIN32)
        target_link_libraries(zsharp_test_gamepad PRIVATE m)
    endif()
    add_test(NAME zsharp_gamepad COMMAND zsharp_test_gamepad)
    add_executable(zsharp_test_xr_hands tests/xr/xr-hand-tests.c)
    target_link_libraries(zsharp_test_xr_hands PRIVATE zsharp_language_core)
    if(NOT WIN32)
        target_link_libraries(zsharp_test_xr_hands PRIVATE m)
    endif()
    add_test(NAME zsharp_xr_hands COMMAND zsharp_test_xr_hands)
    add_executable(zsharp_test_xr_ui tests/xr/xr-ui-tests.c)
    target_link_libraries(zsharp_test_xr_ui PRIVATE zsharp_language_core)
    if(NOT WIN32)
        target_link_libraries(zsharp_test_xr_ui PRIVATE m)
    endif()
    add_test(NAME zsharp_xr_ui COMMAND zsharp_test_xr_ui)
    enable_language(CXX)
    add_executable(zsharp_test_xr_ui_world tests/xr/xr-ui-world-tests.cpp)
    target_compile_features(zsharp_test_xr_ui_world PRIVATE cxx_std_17)
    target_link_libraries(zsharp_test_xr_ui_world PRIVATE zsharp_language_core)
    add_test(NAME zsharp_xr_ui_world COMMAND zsharp_test_xr_ui_world)
    set(ZSHARP_C_TEST_DIR "${CMAKE_CURRENT_BINARY_DIR}/c-project")
    file(REMOVE_RECURSE "${ZSHARP_C_TEST_DIR}")
    file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/c_project/"
         DESTINATION "${ZSHARP_C_TEST_DIR}")
    add_library(zsharp_test_c_module SHARED
        tests/fixtures/c_project/C/Utilities.c)
    target_include_directories(zsharp_test_c_module PRIVATE native/include)
    zsharp_enable_c23(zsharp_test_c_module)
    set_target_properties(zsharp_test_c_module PROPERTIES
        PREFIX ""
        OUTPUT_NAME "Utilities.zc"
        RUNTIME_OUTPUT_DIRECTORY "${ZSHARP_C_TEST_DIR}/C"
        LIBRARY_OUTPUT_DIRECTORY "${ZSHARP_C_TEST_DIR}/C"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${ZSHARP_C_TEST_DIR}/C"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG "${ZSHARP_C_TEST_DIR}/C"
        LIBRARY_OUTPUT_DIRECTORY_RELEASE "${ZSHARP_C_TEST_DIR}/C"
        LIBRARY_OUTPUT_DIRECTORY_DEBUG "${ZSHARP_C_TEST_DIR}/C")
    set(ZSHARP_C_CONFLICT_DIR "${CMAKE_CURRENT_BINARY_DIR}/c-syntax-conflict")
    file(REMOVE_RECURSE "${ZSHARP_C_CONFLICT_DIR}")
    file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/c_syntax_conflict/"
         DESTINATION "${ZSHARP_C_CONFLICT_DIR}")
    add_library(zsharp_test_c_conflict SHARED
        tests/fixtures/c_syntax_conflict/C/Bad.c)
    target_include_directories(zsharp_test_c_conflict PRIVATE native/include)
    zsharp_enable_c23(zsharp_test_c_conflict)
    set_target_properties(zsharp_test_c_conflict PROPERTIES
        PREFIX ""
        OUTPUT_NAME "Bad.zc"
        RUNTIME_OUTPUT_DIRECTORY "${ZSHARP_C_CONFLICT_DIR}/C"
        LIBRARY_OUTPUT_DIRECTORY "${ZSHARP_C_CONFLICT_DIR}/C"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${ZSHARP_C_CONFLICT_DIR}/C"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG "${ZSHARP_C_CONFLICT_DIR}/C"
        LIBRARY_OUTPUT_DIRECTORY_RELEASE "${ZSHARP_C_CONFLICT_DIR}/C"
        LIBRARY_OUTPUT_DIRECTORY_DEBUG "${ZSHARP_C_CONFLICT_DIR}/C")
    set(ZSHARP_CPP_TEST_DIR "${CMAKE_CURRENT_BINARY_DIR}/cpp-project")
    file(REMOVE_RECURSE "${ZSHARP_CPP_TEST_DIR}")
    file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/cpp_project/"
         DESTINATION "${ZSHARP_CPP_TEST_DIR}")
    add_library(zsharp_test_cpp_module SHARED
        tests/fixtures/cpp_project/Cpp/Utilities.cpp)
    target_include_directories(zsharp_test_cpp_module PRIVATE native/include)
    target_compile_features(zsharp_test_cpp_module PRIVATE cxx_std_17)
    set_target_properties(zsharp_test_cpp_module PROPERTIES
        PREFIX ""
        OUTPUT_NAME "Utilities.zcpp"
        RUNTIME_OUTPUT_DIRECTORY "${ZSHARP_CPP_TEST_DIR}/Cpp"
        LIBRARY_OUTPUT_DIRECTORY "${ZSHARP_CPP_TEST_DIR}/Cpp"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${ZSHARP_CPP_TEST_DIR}/Cpp"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG "${ZSHARP_CPP_TEST_DIR}/Cpp"
        LIBRARY_OUTPUT_DIRECTORY_RELEASE "${ZSHARP_CPP_TEST_DIR}/Cpp"
        LIBRARY_OUTPUT_DIRECTORY_DEBUG "${ZSHARP_CPP_TEST_DIR}/Cpp")
    find_program(ZSHARP_RUSTC rustc)
    if(ZSHARP_RUSTC)
        set(ZSHARP_RUST_TEST_DIR "${CMAKE_CURRENT_BINARY_DIR}/rust-project")
        file(REMOVE_RECURSE "${ZSHARP_RUST_TEST_DIR}")
        file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/rust_project/"
             DESTINATION "${ZSHARP_RUST_TEST_DIR}")
        file(COPY_FILE "${CMAKE_CURRENT_SOURCE_DIR}/native/rust/zsharp_ffi.rs"
             "${ZSHARP_RUST_TEST_DIR}/Rust/zsharp_ffi.rs")
        if(WIN32)
            set(ZSHARP_RUST_TEST_SUFFIX dll)
        elseif(APPLE)
            set(ZSHARP_RUST_TEST_SUFFIX dylib)
        else()
            set(ZSHARP_RUST_TEST_SUFFIX so)
        endif()
        set(ZSHARP_RUST_TEST_LIBRARY
            "${ZSHARP_RUST_TEST_DIR}/Rust/Utilities.zrust.${ZSHARP_RUST_TEST_SUFFIX}")
        add_custom_command(OUTPUT "${ZSHARP_RUST_TEST_LIBRARY}"
            COMMAND "${ZSHARP_RUSTC}" --edition 2021 --crate-type cdylib
                    "${ZSHARP_RUST_TEST_DIR}/Rust/Utilities.rs"
                    -o "${ZSHARP_RUST_TEST_LIBRARY}"
            DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/rust_project/Rust/Utilities.rs"
                    "${CMAKE_CURRENT_SOURCE_DIR}/native/rust/zsharp_ffi.rs"
            VERBATIM)
        add_custom_target(zsharp_test_rust_module ALL
                          DEPENDS "${ZSHARP_RUST_TEST_LIBRARY}")
    endif()
    add_executable(zsharp_test_zip tests/installer/create-stored-zip.c)
    add_executable(zsharp_test_decimal tests/language/decimal-tests.c)
    target_link_libraries(zsharp_test_decimal PRIVATE zsharp_language_core)
    add_test(NAME zsharp_decimal COMMAND zsharp_test_decimal)
    if(ZSHARP_RYPE_BETA OR ZSHARP_TRIAL_RYPE_REMAINDER OR ZSHARP_TRIAL_RYPE_UTC)
        add_executable(zsharp_test_rype tests/runtime/rype-trials.c)
        target_include_directories(zsharp_test_rype PRIVATE "${ZSHARP_RYPE_STAGE}")
        target_link_libraries(zsharp_test_rype PRIVATE zsharp_language_core)
        add_test(NAME zsharp_rype COMMAND zsharp_test_rype)
    endif()
    add_executable(zsharp_test_time tests/runtime/time-tests.c)
    target_link_libraries(zsharp_test_time PRIVATE zsharp_language_core)
    add_test(NAME zsharp_time COMMAND zsharp_test_time)
    add_executable(zsharp_test_application_quit tests/desktop/application-quit-tests.c)
    target_link_libraries(zsharp_test_application_quit PRIVATE zsharp_language_core)
    add_test(NAME zsharp_application_quit
        COMMAND zsharp_test_application_quit
            "${CMAKE_CURRENT_BINARY_DIR}/application-quit-roundtrip.zbc")
    add_executable(zsharp_test_member_visibility_status
        tests/language/member-visibility-status-tests.c)
    target_link_libraries(zsharp_test_member_visibility_status
        PRIVATE zsharp_language_core)
    add_test(NAME zsharp_member_visibility_status
        COMMAND zsharp_test_member_visibility_status
            "${CMAKE_CURRENT_BINARY_DIR}/member-visibility-status-roundtrip.zbc")
    add_executable(zsharp_test_system_api tests/runtime/system-api-tests.c)
    target_link_libraries(zsharp_test_system_api PRIVATE zsharp_language_core)
    add_test(NAME zsharp_system_api COMMAND zsharp_test_system_api
        "${CMAKE_CURRENT_BINARY_DIR}/system-api-roundtrip.zbc")
    add_executable(zsharp_test_audio_api tests/media/audio-api-tests.c native/src/media/audio_api.c)
    target_include_directories(zsharp_test_audio_api PRIVATE native/src)
    zsharp_enable_c23(zsharp_test_audio_api)
    if(NOT WIN32)
        target_link_libraries(zsharp_test_audio_api PRIVATE m)
    endif()
    add_test(NAME zsharp_audio_api COMMAND zsharp_test_audio_api
        "${CMAKE_CURRENT_BINARY_DIR}/audio-api-fixture.wav")
    if(TARGET SDL3::SDL3-static)
        add_executable(zsharp_test_audio_stream tests/media/audio-stream-tests.c native/src/media/audio_api.c)
        target_include_directories(zsharp_test_audio_stream PRIVATE native/src)
        zsharp_enable_c23(zsharp_test_audio_stream)
        target_compile_definitions(zsharp_test_audio_stream PRIVATE ZSHARP_HAS_SDL_AUDIO=1)
        target_link_libraries(zsharp_test_audio_stream PRIVATE SDL3::SDL3-static)
        if(NOT WIN32)
            target_link_libraries(zsharp_test_audio_stream PRIVATE m)
        endif()
        add_test(NAME zsharp_audio_stream COMMAND zsharp_test_audio_stream)
        set_tests_properties(zsharp_audio_stream PROPERTIES ENVIRONMENT "SDL_AUDIODRIVER=dummy" TIMEOUT 30)
    endif()
    add_executable(zsharp_test_desktop_api tests/desktop/desktop-api-tests.c native/src/desktop/desktop_api.c)
    add_executable(zsharp_test_desktop_panels tests/desktop/desktop-panels-tests.c)
    add_executable(zsharp_test_hardware_stats tests/desktop/hardware-stats.c)
    foreach(test_target IN ITEMS zsharp_test_desktop_panels zsharp_test_hardware_stats)
        target_include_directories(${test_target} PRIVATE native/src native/include)
        zsharp_enable_c23(${test_target})
        target_link_libraries(${test_target} PRIVATE Threads::Threads)
    endforeach()
    if(WIN32)
        target_link_libraries(zsharp_test_desktop_panels PRIVATE user32 shell32 ole32 oleaut32 uuid)
        target_link_libraries(zsharp_test_hardware_stats PRIVATE user32)
    endif()
    add_test(NAME zsharp_desktop_panels COMMAND zsharp_test_desktop_panels)
    add_test(NAME zsharp_hardware_stats COMMAND zsharp_test_hardware_stats)
    target_include_directories(zsharp_test_desktop_api PRIVATE native/src)
    zsharp_enable_c23(zsharp_test_desktop_api)
    if(WIN32)
        target_link_libraries(zsharp_test_desktop_api PRIVATE user32 advapi32)
    else()
        target_link_libraries(zsharp_test_desktop_api PRIVATE m ${CMAKE_DL_LIBS} Threads::Threads)
    endif()
    add_test(NAME zsharp_desktop_api COMMAND zsharp_test_desktop_api
        "${CMAKE_CURRENT_BINARY_DIR}")
    add_executable(zsharp_test_desktop_input tests/desktop/desktop-input-tests.c)
    target_include_directories(zsharp_test_desktop_input PRIVATE native/src)
    zsharp_enable_c23(zsharp_test_desktop_input)
    add_test(NAME zsharp_desktop_input COMMAND zsharp_test_desktop_input)
    if(WIN32)
        add_executable(zsharp_test_desktop_close tests/desktop/desktop-close-tests.c
            native/src/desktop/desktop_api.c)
        target_include_directories(zsharp_test_desktop_close PRIVATE native/src)
        zsharp_enable_c23(zsharp_test_desktop_close)
        target_link_libraries(zsharp_test_desktop_close PRIVATE user32 advapi32)
        add_test(NAME zsharp_desktop_close COMMAND zsharp_test_desktop_close)
        set_tests_properties(zsharp_desktop_close PROPERTIES TIMEOUT 60)
        add_executable(zsharp_test_desktop_input_windows
            tests/desktop/desktop-input-windows-tests.c)
        target_include_directories(zsharp_test_desktop_input_windows PRIVATE native/src)
        zsharp_enable_c23(zsharp_test_desktop_input_windows)
        target_link_libraries(zsharp_test_desktop_input_windows PRIVATE user32 advapi32)
        add_test(NAME zsharp_desktop_input_windows COMMAND zsharp_test_desktop_input_windows)
        set_tests_properties(zsharp_desktop_input_windows PROPERTIES TIMEOUT 30)
        # Real message transport into hidden, process-owned edit controls only:
        # this regression never activates a window or sends keyboard/mouse input.
        add_executable(zsharp_test_desktop_input_ack
            tests/desktop/desktop-input-ack-tests.c)
        target_include_directories(zsharp_test_desktop_input_ack PRIVATE native/src)
        zsharp_enable_c23(zsharp_test_desktop_input_ack)
        target_link_libraries(zsharp_test_desktop_input_ack PRIVATE user32 advapi32)
        add_test(NAME zsharp_desktop_input_ack COMMAND zsharp_test_desktop_input_ack)
        set_tests_properties(zsharp_desktop_input_ack PROPERTIES TIMEOUT 30)
        # Manual only: waits for its Run button, then types into its own visible
        # receiver. Never register foreground/input integration as unattended CTest.
        add_executable(zsharp_test_desktop_input_live WIN32 EXCLUDE_FROM_ALL
            tests/desktop/desktop-input-live-tests.c)
        target_include_directories(zsharp_test_desktop_input_live PRIVATE native/src)
        zsharp_enable_c23(zsharp_test_desktop_input_live)
        target_link_libraries(zsharp_test_desktop_input_live PRIVATE user32 advapi32 gdi32)
        # Manual opt-in test against a separate, uniquely named Notepad fixture.
        # Never register real application input as an unattended CTest.
        add_executable(zsharp_test_desktop_input_notepad WIN32 EXCLUDE_FROM_ALL
            tests/desktop/desktop-input-notepad-tests.c)
        target_include_directories(zsharp_test_desktop_input_notepad PRIVATE native/src)
        zsharp_enable_c23(zsharp_test_desktop_input_notepad)
        target_link_libraries(zsharp_test_desktop_input_notepad PRIVATE user32 advapi32 gdi32)
    endif()
    add_executable(zsharp_test_speech_api tests/media/speech-api-tests.c
        native/src/media/speech_api.c native/src/media/speech_input.c)
    target_include_directories(zsharp_test_speech_api PRIVATE native/src)
    zsharp_enable_c23(zsharp_test_speech_api)
    target_link_libraries(zsharp_test_speech_api PRIVATE qjs Threads::Threads)
    if(WIN32)
        target_link_libraries(zsharp_test_speech_api PRIVATE sapi ole32 oleaut32 uuid)
    else()
        target_link_libraries(zsharp_test_speech_api PRIVATE m)
    endif()
    find_package(Python3 QUIET COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        if(UNIX AND NOT ANDROID AND NOT CMAKE_CROSSCOMPILING AND ZSHARP_GEN2_PREVIEW
           AND NOT ZSHARP_TRIAL_RYPE_REMAINDER AND NOT ZSHARP_TRIAL_RYPE_UTC)
            add_test(NAME zsharp_runtime_channel
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/installer/runtime-channel.py"
                    "$<TARGET_FILE:zsharp>" "${ZSHARP_RYPE_BETA}")
        endif()
        if(NOT ANDROID AND NOT CMAKE_CROSSCOMPILING)
            add_test(NAME zsharp_pip
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/packages/zpip_tests.py"
                        "$<TARGET_FILE:zsharp>")
            set_tests_properties(zsharp_pip PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
            add_test(NAME zsharp_http_worker
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/web/http-worker-tests.py"
                        "$<TARGET_FILE:zsharp>")
            set_tests_properties(zsharp_http_worker PROPERTIES TIMEOUT 40)
            add_test(NAME zsharp_runtime_reports
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/runtime/runtime-report-tests.py"
                        "$<TARGET_FILE:zsharp>")
            set_tests_properties(zsharp_runtime_reports PROPERTIES TIMEOUT 40)
        endif()
        if(ZSHARP_GEN2_PREVIEW AND NOT ANDROID AND NOT CMAKE_CROSSCOMPILING)
            add_test(NAME zsharp_runtime_locations COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/runtime/runtime-location-tests.py" "$<TARGET_FILE:zsharp>")
            set_tests_properties(zsharp_runtime_locations PROPERTIES TIMEOUT 45)
            add_test(NAME zsharp_cli COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/runtime/cli-tests.py" "$<TARGET_FILE:zsharp>")
            set_tests_properties(zsharp_cli PROPERTIES TIMEOUT 90)
            foreach(cli_suite IN ITEMS cli-list cli-process cli-binary cli-zip text-ordering)
                add_test(NAME zsharp_${cli_suite} COMMAND "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/language/${cli_suite}-tests.py" "$<TARGET_FILE:zsharp>")
                set_tests_properties(zsharp_${cli_suite} PROPERTIES TIMEOUT 90)
            endforeach()
            add_test(NAME zsharp_window_chrome COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/desktop/window-chrome-tests.py" "$<TARGET_FILE:zsharp>")
            set_tests_properties(zsharp_window_chrome PROPERTIES TIMEOUT 60)
            add_test(NAME zsharp_window_groups COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/desktop/window-group-tests.py" "$<TARGET_FILE:zsharp>")
            set_tests_properties(zsharp_window_groups PROPERTIES TIMEOUT 75)
            add_test(NAME zsharp_desktop_services COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/desktop/desktop-services-tests.py" "$<TARGET_FILE:zsharp>" --web)
            set_tests_properties(zsharp_desktop_services PROPERTIES TIMEOUT 90)
            add_library(zsharp_test_ryp SHARED tests/interop/ryp-fixture.c)
            zsharp_enable_c23(zsharp_test_ryp)
            add_test(NAME zsharp_ryp COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/interop/ryp-tests.py"
                "$<TARGET_FILE:zsharp>" "$<TARGET_FILE:zsharp_test_ryp>")
            set_tests_properties(zsharp_ryp PROPERTIES TIMEOUT 75)
            foreach(abi IN ITEMS v1 v2)
                add_library(zsharp_test_rust_${abi} SHARED tests/interop/runtime-rust-modules.c)
                zsharp_enable_c23(zsharp_test_rust_${abi})
                target_include_directories(zsharp_test_rust_${abi} PRIVATE native/include)
            endforeach()
            target_compile_definitions(zsharp_test_rust_v2 PRIVATE TEST_RUST_V2=1)
            add_test(NAME zsharp_rust_lifetime COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/interop/runtime-rust-modules.py" "$<TARGET_FILE:zsharp>"
                "$<TARGET_FILE:zsharp_test_rust_v1>" "$<TARGET_FILE:zsharp_test_rust_v2>" --web)
            set_tests_properties(zsharp_rust_lifetime PROPERTIES TIMEOUT 60)
            if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
                add_test(NAME zsharp_window_group_linux COMMAND "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/desktop/window-group-linux.py" "$<TARGET_FILE:zsharp>")
                set_tests_properties(zsharp_window_group_linux PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77)
            endif()
            if(WIN32)
                add_executable(zsharp_test_window_group tests/desktop/window-group-win.c)
                add_executable(zsharp_test_fullscreen_win tests/desktop/fullscreen-win.c)
                zsharp_enable_c23(zsharp_test_fullscreen_win)
                target_link_libraries(zsharp_test_fullscreen_win PRIVATE user32)
                add_test(NAME zsharp_fullscreen_win COMMAND zsharp_test_fullscreen_win
                    "$<TARGET_FILE:zsharp>" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/fullscreen_project/Main.zsharp")
                set_tests_properties(zsharp_fullscreen_win PROPERTIES TIMEOUT 35)
                add_test(NAME zsharp_window_timer_win COMMAND zsharp_test_fullscreen_win
                    "$<TARGET_FILE:zsharp>" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/timer_project/Main.zsharp" --timer)
                set_tests_properties(zsharp_window_timer_win PROPERTIES TIMEOUT 20)
                zsharp_enable_c23(zsharp_test_window_group)
                target_link_libraries(zsharp_test_window_group PRIVATE user32)
                add_test(NAME zsharp_window_group_win COMMAND zsharp_test_window_group
                    "$<TARGET_FILE:zsharp>" "${CMAKE_CURRENT_SOURCE_DIR}/examples/desktop-panels/Settings.zsharp")
                set_tests_properties(zsharp_window_group_win PROPERTIES TIMEOUT 35)
                add_executable(zsharp_test_window_panels tests/desktop/window-panels-win.c)
                zsharp_enable_c23(zsharp_test_window_panels)
                target_include_directories(zsharp_test_window_panels PRIVATE native/src native/include)
                target_link_libraries(zsharp_test_window_panels PRIVATE user32 ole32 uuid gdi32)
                add_test(NAME zsharp_window_panels_win COMMAND zsharp_test_window_panels)
                set_tests_properties(zsharp_window_panels_win PROPERTIES TIMEOUT 30)
                add_executable(zsharp_test_window_chrome tests/desktop/window-chrome-win.c)
                zsharp_enable_c23(zsharp_test_window_chrome)
                target_link_libraries(zsharp_test_window_chrome PRIVATE user32 psapi)
                add_test(NAME zsharp_window_chrome_win COMMAND zsharp_test_window_chrome
                    "$<TARGET_FILE:zsharp>" "${CMAKE_CURRENT_SOURCE_DIR}/examples/custom-title-bar/Main.zsharp")
                set_tests_properties(zsharp_window_chrome_win PROPERTIES TIMEOUT 30)
            endif()
            add_test(NAME zsharp_native_web COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/web/native-web-tests.py" "$<TARGET_FILE:zsharp>")
            set_tests_properties(zsharp_native_web PROPERTIES TIMEOUT 90)
            add_test(NAME zsharp_web_server_safety COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/web/web-server-safety-tests.py" "$<TARGET_FILE:zsharp>")
            set_tests_properties(zsharp_web_server_safety PROPERTIES TIMEOUT 90)
            add_test(NAME zsharp_game_addons COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/game/game-addons-tests.py" "$<TARGET_FILE:zsharp>")
            set_tests_properties(zsharp_game_addons PROPERTIES TIMEOUT 90)
            add_test(NAME zsharp_mod_definitions COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/game/mod-definitions-tests.py" "$<TARGET_FILE:zsharp>")
            set_tests_properties(zsharp_mod_definitions PROPERTIES TIMEOUT 90)
        endif()
        add_test(NAME zsharp_multiplayer
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/network/multiplayer-tests.py"
                    "$<TARGET_FILE:zsharp>")
        set_tests_properties(zsharp_multiplayer PROPERTIES TIMEOUT 60)
        if(ZSHARP_BUILD_GAME_RUNTIME)
            add_test(NAME zsharp_on_scene_change
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/game/on-scene-change-tests.py"
                        "$<TARGET_FILE:zsharp>")
            set_tests_properties(zsharp_on_scene_change PROPERTIES TIMEOUT 60)
            add_test(NAME zsharp_object_scripts
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/game/object-script-tests.py"
                        "$<TARGET_FILE:zsharp>")
            set_tests_properties(zsharp_object_scripts PROPERTIES TIMEOUT 60)
        endif()
        find_program(ZSHARP_TEST_OPENSSL openssl)
        if(ZSHARP_TEST_OPENSSL AND Python3_VERSION VERSION_GREATER_EQUAL "3.11")
            add_test(NAME zsharp_multiplayer_online
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/network/multiplayer-online-tests.py"
                        "$<TARGET_FILE:zsharp>" "${ZSHARP_TEST_OPENSSL}")
            set_tests_properties(zsharp_multiplayer_online PROPERTIES TIMEOUT 60)
        endif()
    endif()
    if(Python3_Interpreter_FOUND)
        add_test(NAME zsharp_standalone_python_package
            COMMAND "${Python3_EXECUTABLE}" -m unittest discover
                -s "${CMAKE_CURRENT_SOURCE_DIR}/python/tests" -v)
        set_tests_properties(zsharp_standalone_python_package PROPERTIES
            TIMEOUT 60 ENVIRONMENT "ZSHARP_TEST_EXECUTABLE=$<TARGET_FILE:zsharp>")
        add_test(NAME zsharp_standalone_python_call
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/interop/standalone-python-call-tests.py"
                "$<TARGET_FILE:zsharp>")
        set_tests_properties(zsharp_standalone_python_call PROPERTIES TIMEOUT 120)
        if(UNIX AND NOT ANDROID)
            add_executable(zsharp_test_installer_path tests/installer/installer-path-driver.c)
            target_include_directories(zsharp_test_installer_path PRIVATE installer)
            zsharp_enable_c23(zsharp_test_installer_path)
            add_test(NAME zsharp_installer_path
                COMMAND "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/installer/installer-path-tests.py"
                    "$<TARGET_FILE:zsharp_test_installer_path>")
            set_tests_properties(zsharp_installer_path PROPERTIES TIMEOUT 90)
            add_executable(zsharp_test_updater_manifest
                tests/installer/updater-manifest-driver.c native/src/desktop/updater.c)
            target_include_directories(zsharp_test_updater_manifest
                PRIVATE native/include native/src)
            if(ZSHARP_UPDATE_VERSION)
                target_compile_definitions(zsharp_test_updater_manifest PRIVATE
                    ZSHARP_UPDATE_VERSION="${ZSHARP_UPDATE_VERSION}")
            elseif(ZSHARP_BETA_RELEASE_VERSION)
                target_compile_definitions(zsharp_test_updater_manifest PRIVATE
                    ZSHARP_BETA_RELEASE_VERSION="${ZSHARP_BETA_RELEASE_VERSION}")
            endif()
            zsharp_enable_c23(zsharp_test_updater_manifest)
            add_test(NAME zsharp_updater_manifest
                COMMAND "${Python3_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/installer/updater-manifest-tests.py"
                    "$<TARGET_FILE:zsharp_test_updater_manifest>"
                    "$<TARGET_FILE:zsharp_installer>")
            set_tests_properties(zsharp_updater_manifest PROPERTIES TIMEOUT 45)
        endif()
        add_test(NAME zsharp_interop_python_worker
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/interop/python-interop-worker-tests.py")
        add_executable(zsharp_test_speech_stream_api tests/media/speech-stream-api-tests.c
            native/src/media/speech_api.c native/src/media/speech_input.c)
        target_include_directories(zsharp_test_speech_stream_api PRIVATE native/src)
        zsharp_enable_c23(zsharp_test_speech_stream_api)
        target_link_libraries(zsharp_test_speech_stream_api PRIVATE qjs Threads::Threads)
        if(WIN32)
            target_link_libraries(zsharp_test_speech_stream_api PRIVATE sapi ole32 oleaut32 uuid)
        else()
            target_link_libraries(zsharp_test_speech_stream_api PRIVATE m)
        endif()
        add_test(NAME zsharp_speech_stream_api COMMAND zsharp_test_speech_stream_api
            "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/speech-voice-stream.py")
        set_tests_properties(zsharp_speech_stream_api PROPERTIES TIMEOUT 45)
        add_executable(zsharp_test_speech_input_worker
            tests/media/speech-input-worker-tests.c native/src/media/speech_input.c)
        target_include_directories(zsharp_test_speech_input_worker PRIVATE native/src)
        zsharp_enable_c23(zsharp_test_speech_input_worker)
        target_link_libraries(zsharp_test_speech_input_worker PRIVATE Threads::Threads)
        add_test(NAME zsharp_speech_input_worker
            COMMAND zsharp_test_speech_input_worker "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/speech-input-worker.py")
        add_test(NAME zsharp_speech_input_helper
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/media/speech-input-helper-tests.py")
        add_test(NAME zsharp_speech_api COMMAND zsharp_test_speech_api
            "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/native/python/zsharp_voice.py")
        add_test(NAME zsharp_speech_voice_helper
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/media/speech-voice-helper-tests.py")
        add_test(NAME zsharp_speech_voice_worker
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/media/speech-voice-worker-tests.py")
        add_test(NAME zsharp_speech_installer
            COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/media/speech-installer-tests.py")
    else()
        add_test(NAME zsharp_speech_api COMMAND zsharp_test_speech_api)
    endif()
    find_program(ZSHARP_NODE_TEST_EXECUTABLE NAMES node)
    if(ZSHARP_NODE_TEST_EXECUTABLE)
        if(Java_FOUND AND ZSHARP_DOTNET_SDK_AVAILABLE)
            add_test(NAME zsharp_interop_managed_workers
                COMMAND "${ZSHARP_NODE_TEST_EXECUTABLE}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/interop/managed/run.mjs"
                    "${CMAKE_CURRENT_BINARY_DIR}/managed-worker-tests")
            set_tests_properties(zsharp_interop_managed_workers PROPERTIES TIMEOUT 150)
        endif()
        add_test(NAME zsharp_interop_installer
            COMMAND "${ZSHARP_NODE_TEST_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/interop/managed/installer-tests.mjs"
                "$<TARGET_FILE:zsharp_installer>")
        add_test(NAME zsharp_foreign_import_validation
            COMMAND "${ZSHARP_NODE_TEST_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/interop/foreign-import-validation-tests.mjs"
                "$<TARGET_FILE:zsharp>")
        add_test(NAME zsharp_desktop_input_posix
            COMMAND "${ZSHARP_NODE_TEST_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/desktop/desktop-input-posix-tests.mjs")
        add_test(NAME zsharp_system_api_runtime
            COMMAND "${ZSHARP_NODE_TEST_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/runtime/system-api-runtime-tests.mjs"
                "$<TARGET_FILE:zsharp>" "${Python3_EXECUTABLE}")
        add_test(NAME zsharp_member_visibility_status_runtime
            COMMAND "${ZSHARP_NODE_TEST_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/language/member-visibility-status-runtime-tests.mjs"
                "$<TARGET_FILE:zsharp>")
        add_test(NAME zsharp_application_quit_runtime
            COMMAND "${ZSHARP_NODE_TEST_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/desktop/application-quit-runtime-tests.mjs"
                "$<TARGET_FILE:zsharp>")
    endif()
    add_executable(zsharp_test_app_icon tests/desktop/app-icon-tests.c
        native/src/desktop/app_icon.c native/src/projects/settings.c)
    target_include_directories(zsharp_test_app_icon PRIVATE native/include native/src
        "${ZSHARP_GENERATED_INCLUDE}")
    zsharp_enable_c23(zsharp_test_app_icon)
    target_link_libraries(zsharp_test_app_icon PRIVATE zsharp_language_core)
    if(NOT WIN32)
        target_link_libraries(zsharp_test_app_icon PRIVATE m)
    endif()
    add_test(NAME zsharp_app_icon COMMAND zsharp_test_app_icon
        "${CMAKE_CURRENT_BINARY_DIR}/app-icon-test"
        "${CMAKE_CURRENT_SOURCE_DIR}/native/assets/zsharp.png")
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND Python3_Interpreter_FOUND)
        add_executable(zsharp_test_desktop_icon tests/desktop/desktop-icon-driver.c
            native/src/desktop/desktop.c native/src/desktop/app_icon.c native/src/projects/settings.c)
        target_include_directories(zsharp_test_desktop_icon PRIVATE native/include native/src
            "${ZSHARP_GENERATED_INCLUDE}")
        zsharp_enable_c23(zsharp_test_desktop_icon)
        target_link_libraries(zsharp_test_desktop_icon PRIVATE zsharp_language_core m)
        add_test(NAME zsharp_desktop_icon
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/desktop/desktop-icon-tests.py"
                "$<TARGET_FILE:zsharp_test_desktop_icon>")
        set_tests_properties(zsharp_desktop_icon PROPERTIES TIMEOUT 60)
        add_test(NAME zsharp_package_cache
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/packages/package-cache-tests.py"
                "$<TARGET_FILE:zsharp>")
        set_tests_properties(zsharp_package_cache PROPERTIES
            TIMEOUT 90 SKIP_RETURN_CODE 77)
    endif()
    if(WIN32 AND NOT CMAKE_CROSSCOMPILING AND Python3_Interpreter_FOUND)
        add_test(NAME zsharp_package_windows_long_paths
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/packages/package-windows-long-path-tests.py"
                "$<TARGET_FILE:zsharp>")
        set_tests_properties(zsharp_package_windows_long_paths PROPERTIES TIMEOUT 90)
    endif()
    if(Python3_Interpreter_FOUND)
        add_test(NAME zsharp_build_targets
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/packages/zattributes-tests.py"
                "$<TARGET_FILE:zsharp>")
        set_tests_properties(zsharp_build_targets PROPERTIES TIMEOUT 60)
        add_test(NAME zsharp_kernel_packages
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/packages/kernel-package-tests.py"
                "$<TARGET_FILE:zsharp>")
        set_tests_properties(zsharp_kernel_packages PROPERTIES TIMEOUT 90)
        set(kernel_tests "${CMAKE_CURRENT_SOURCE_DIR}/tests/packages/kernel")
        foreach(suite IN ITEMS settings dependency abi layout)
            add_test(NAME zsharp_kernel_${suite}
                COMMAND "${Python3_EXECUTABLE}" "${kernel_tests}/kernel-${suite}-tests.py"
                    "$<TARGET_FILE:zsharp>")
            set_tests_properties(zsharp_kernel_${suite} PROPERTIES TIMEOUT 180)
        endforeach()
        if(UNIX)
            add_test(NAME zsharp_kernel_iso
                COMMAND "${Python3_EXECUTABLE}" "${kernel_tests}/kernel-package-tests.py")
            set_tests_properties(zsharp_kernel_iso PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
            add_test(NAME zsharp_kernel_compiler
                COMMAND "${Python3_EXECUTABLE}" "${kernel_tests}/kernel-compiler-tests.py"
                    "$<TARGET_FILE:zsharp>")
            add_test(NAME zsharp_kernel_runtime
                COMMAND "${Python3_EXECUTABLE}" "${kernel_tests}/kernel-runtime-tests.py")
            add_test(NAME zsharp_kernel_assets
                COMMAND "${Python3_EXECUTABLE}" "${kernel_tests}/kernel-assets-tests.py")
            add_test(NAME zsharp_kernel_efi
                COMMAND "${Python3_EXECUTABLE}" "${kernel_tests}/kernel-efi-tests.py"
                    "$<TARGET_FILE:zsharp>")
            set_tests_properties(zsharp_kernel_compiler zsharp_kernel_runtime zsharp_kernel_assets zsharp_kernel_efi
                PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
        endif()
    endif()
    add_executable(zsharp_test_game_projection
        tests/game/game-projection-tests.c
        native/src/game/game_projection.c
    )
    add_executable(zsharp_test_game_skinning tests/game/game-skinning-tests.c)
    add_executable(zsharp_test_game_spring tests/game/game-spring-tests.c
        native/src/game/game_spring.c)
    target_include_directories(zsharp_test_game_spring PRIVATE native/include native/src)
    zsharp_enable_c23(zsharp_test_game_spring)
    target_link_libraries(zsharp_test_game_spring PRIVATE zsharp_ufbx)
    if(NOT WIN32)
        target_link_libraries(zsharp_test_game_spring PRIVATE m)
    endif()
    add_test(NAME zsharp_game_spring COMMAND zsharp_test_game_spring
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/game/spring_bones/Chain.fbx")
    if(Python3_Interpreter_FOUND)
        add_test(NAME zsharp_game_spring_parser
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/game/spring_bones/parser-tests.py"
                "$<TARGET_FILE:zsharp>")
        set_tests_properties(zsharp_game_spring_parser PROPERTIES TIMEOUT 120)
    endif()
    add_executable(zsharp_test_game_collision tests/game/game-collision-tests.c
        native/src/game/game_spring.c)
    target_link_libraries(zsharp_test_game_collision PRIVATE zsharp_ufbx)
    add_executable(zsharp_test_game_input tests/game/game-input-tests.c)
    target_include_directories(zsharp_test_game_input PRIVATE native/src)
    zsharp_enable_c23(zsharp_test_game_input)
    add_test(NAME zsharp_game_input COMMAND zsharp_test_game_input)
    add_executable(zsharp_test_terminal_print tests/runtime/terminal-print-tests.c)
    zsharp_enable_c23(zsharp_test_terminal_print)
    if(NOT WIN32)
        find_package(Threads REQUIRED)
        target_link_libraries(zsharp_test_terminal_print PRIVATE Threads::Threads)
    endif()
    add_test(NAME zsharp_terminal_print COMMAND zsharp_test_terminal_print)
    add_test(NAME zsharp_print_update
        COMMAND "${CMAKE_COMMAND}" "-DBIN=$<TARGET_FILE:zsharp>"
        "-DROOT=${CMAKE_CURRENT_SOURCE_DIR}"
        "-DOUT=${CMAKE_CURRENT_BINARY_DIR}/print-update.zbc"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/runtime/run-print-update-tests.cmake")
    add_test(NAME zsharp_game_buttons
        COMMAND "${CMAKE_COMMAND}" "-DBIN=$<TARGET_FILE:zsharp>"
        "-DROOT=${CMAKE_CURRENT_SOURCE_DIR}" "-DOUT=${CMAKE_CURRENT_BINARY_DIR}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/game/run-game-button-tests.cmake")
    add_executable(zsharp_test_zss_layout tests/desktop/zss-layout-tests.c native/src/window/paint.c native/src/window/window_layout.c native/src/window/style_transition.c)
    target_include_directories(zsharp_test_zss_layout PRIVATE native/src native/include)
    zsharp_enable_c23(zsharp_test_zss_layout)
    if(NOT WIN32)
        target_link_libraries(zsharp_test_zss_layout PRIVATE m)
    endif()
    add_test(NAME zsharp_zss_layout COMMAND zsharp_test_zss_layout)
    add_test(NAME zsharp_zss_styles COMMAND "${CMAKE_COMMAND}" "-DBIN=$<TARGET_FILE:zsharp>"
        "-DROOT=${CMAKE_CURRENT_SOURCE_DIR}" "-DOUT=${CMAKE_CURRENT_BINARY_DIR}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/desktop/run-zss-tests.cmake")
    target_include_directories(zsharp_test_game_collision PRIVATE
        native/include native/src "${ufbx_SOURCE_DIR}")
    zsharp_enable_c23(zsharp_test_game_collision)
    if(MSVC)
        target_compile_options(zsharp_test_game_collision PRIVATE /Gy)
        target_link_options(zsharp_test_game_collision PRIVATE /OPT:REF)
    else()
        target_compile_options(zsharp_test_game_collision PRIVATE
            -ffunction-sections -fdata-sections)
        if(APPLE)
            target_link_options(zsharp_test_game_collision PRIVATE -Wl,-dead_strip)
        else()
            target_link_options(zsharp_test_game_collision PRIVATE -Wl,--gc-sections)
        endif()
        target_link_libraries(zsharp_test_game_collision PRIVATE m)
    endif()
    target_link_libraries(zsharp_test_game_skinning PRIVATE zsharp_ufbx)
    zsharp_enable_c23(zsharp_test_game_skinning)
    if(NOT WIN32)
        target_link_libraries(zsharp_test_game_skinning PRIVATE m)
    endif()
    target_include_directories(zsharp_test_game_projection PRIVATE native/src)
    zsharp_enable_c23(zsharp_test_game_projection)
    if(NOT WIN32)
        target_link_libraries(zsharp_test_game_projection PRIVATE m)
    endif()
    zsharp_enable_c23(zsharp_test_zip)
    if(MSVC)
        target_compile_options(zsharp_test_zip PRIVATE /W4 /permissive-)
    else()
        target_compile_options(zsharp_test_zip PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    if(WIN32)
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(ARM64|arm64|aarch64)$")
            set(ZSHARP_TEST_PLATFORM "windows-aarch64")
        else()
            set(ZSHARP_TEST_PLATFORM "windows-x86_64")
        endif()
    elseif(APPLE)
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(ARM64|arm64|aarch64)$")
            set(ZSHARP_TEST_PLATFORM "macos-aarch64")
        else()
            set(ZSHARP_TEST_PLATFORM "macos-x86_64")
        endif()
    else()
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(ARM64|arm64|aarch64)$")
            set(ZSHARP_TEST_PLATFORM "linux-aarch64")
        else()
            set(ZSHARP_TEST_PLATFORM "linux-x86_64")
        endif()
    endif()
    add_test(
        NAME zsharp_syntax_regressions
        COMMAND ${CMAKE_COMMAND}
            "-DZSHARP_BIN=$<TARGET_FILE:zsharp>"
            "-DPROJECT_ROOT=${CMAKE_CURRENT_SOURCE_DIR}"
            "-DTEST_PLATFORM=${ZSHARP_TEST_PLATFORM}"
            "-DTEST_OUTPUT=${CMAKE_CURRENT_BINARY_DIR}/window-syntax/Main.zbc"
            "-DTEST_PACKAGE_PROJECT=${CMAKE_CURRENT_BINARY_DIR}/package-project"
            "-DTEST_GAME_PROJECT=${CMAKE_CURRENT_BINARY_DIR}/game-project"
            "-DTEST_3D_GAME_PROJECT=${CMAKE_CURRENT_BINARY_DIR}/game-3d-project"
            "-DTEST_PACKAGE=${CMAKE_CURRENT_BINARY_DIR}/package-project/Packages/PackageTest.zapp"
            "-DTEST_SOURCE_PACKAGE=${CMAKE_CURRENT_BINARY_DIR}/package-project/Packages/PackageTest-unbytecoded.zapp"
            "-DTEST_GAME_PACKAGE=${CMAKE_CURRENT_BINARY_DIR}/game-project/Packages/PackageTest.zgame"
            "-DTEST_GAME_SOURCE_PACKAGE=${CMAKE_CURRENT_BINARY_DIR}/game-project/Packages/PackageTest-unbytecoded.zgame"
            "-DTEST_PACKAGE_CACHE=${CMAKE_CURRENT_BINARY_DIR}/package-cache"
            "-DTEST_PROJECT_REGISTRY=${CMAKE_CURRENT_BINARY_DIR}/projects.registry"
            "-DTEST_SHORTCUT_CACHE=${CMAKE_CURRENT_BINARY_DIR}/shortcut-cache"
            "-DTEST_DESKTOP=${CMAKE_CURRENT_BINARY_DIR}/test-desktop"
            "-DTEST_CPP_PROJECT=${ZSHARP_CPP_TEST_DIR}"
            "-DTEST_C_PROJECT=${ZSHARP_C_TEST_DIR}"
            "-DTEST_C_CONFLICT_PROJECT=${ZSHARP_C_CONFLICT_DIR}"
            "-DTEST_RUST_PROJECT=${ZSHARP_RUST_TEST_DIR}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/language/run-syntax-tests.cmake"
    )
    add_test(NAME zsharp_game_projection
             COMMAND zsharp_test_game_projection)
    add_test(NAME zsharp_file_search COMMAND "${CMAKE_COMMAND}"
        "-DBIN=$<TARGET_FILE:zsharp>" "-DOUT=${CMAKE_CURRENT_BINARY_DIR}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/runtime/run-file-search-tests.cmake")
    add_test(NAME zsharp_json_documents COMMAND "${CMAKE_COMMAND}"
        "-DBIN=$<TARGET_FILE:zsharp>"
        "-DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/json-document-project"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/language/run-json-document-tests.cmake")
    add_test(NAME zsharp_game_skinning
             COMMAND zsharp_test_game_skinning
               "${ufbx_SOURCE_DIR}/data/max_transformed_skin_7500_ascii.fbx")
    add_test(NAME zsharp_game_collision
             COMMAND zsharp_test_game_collision)
    add_executable(zsharp_test_game_instances tests/game/game-instance-tests.c)
    target_include_directories(zsharp_test_game_instances PRIVATE native/include native/src)
    zsharp_enable_c23(zsharp_test_game_instances)
    add_test(NAME zsharp_game_instances COMMAND zsharp_test_game_instances)
    add_test(NAME zsharp_game_instance_runtime COMMAND "${CMAKE_COMMAND}"
        "-DBIN=$<TARGET_FILE:zsharp>" "-DROOT=${CMAKE_CURRENT_SOURCE_DIR}"
        "-DOUT=${CMAKE_CURRENT_BINARY_DIR}" -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/game/run-game-instance-tests.cmake")
    add_test(NAME zsharp_callbacks COMMAND "${CMAKE_COMMAND}"
        "-DBIN=$<TARGET_FILE:zsharp>" "-DROOT=${CMAKE_CURRENT_SOURCE_DIR}"
        "-DOUT=${CMAKE_CURRENT_BINARY_DIR}" -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/language/run-callback-tests.cmake")
    add_test(NAME zsharp_c_declarations COMMAND "${CMAKE_COMMAND}"
        "-DBIN=$<TARGET_FILE:zsharp>" "-DROOT=${CMAKE_CURRENT_SOURCE_DIR}"
        "-DOUT=${CMAKE_CURRENT_BINARY_DIR}" -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/interop/run-c-declaration-tests.cmake")
    add_test(NAME zsharp_package_validation_cache COMMAND "${CMAKE_COMMAND}"
        "-DBIN=$<TARGET_FILE:zsharp>" "-DROOT=${CMAKE_CURRENT_SOURCE_DIR}"
        "-DOUT=${CMAKE_CURRENT_BINARY_DIR}" -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/packages/run-package-performance-tests.cmake")
    add_executable(zsharp_test_package_ignore tests/packages/package-ignore-tests.c native/src/projects/package_ignore.c)
    target_include_directories(zsharp_test_package_ignore PRIVATE native/src)
    add_test(NAME zsharp_package_ignore_match COMMAND zsharp_test_package_ignore)
    add_test(NAME zsharp_package_ignore COMMAND "${CMAKE_COMMAND}"
        "-DBIN=$<TARGET_FILE:zsharp>" "-DROOT=${CMAKE_CURRENT_SOURCE_DIR}"
        "-DOUT=${CMAKE_CURRENT_BINARY_DIR}" -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/packages/run-package-ignore-tests.cmake")
    add_test(NAME zsharp_source_dependencies COMMAND "${CMAKE_COMMAND}"
        "-DBIN=$<TARGET_FILE:zsharp>" "-DROOT=${CMAKE_CURRENT_SOURCE_DIR}"
        "-DOUT=${CMAKE_CURRENT_BINARY_DIR}" -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/packages/run-source-dependency-tests.cmake")
    add_executable(zsharp_test_vm_blocking_state tests/runtime/vm-blocking-state-tests.c)
    target_include_directories(zsharp_test_vm_blocking_state PRIVATE native/src)
    zsharp_enable_c23(zsharp_test_vm_blocking_state)
    target_link_libraries(zsharp_test_vm_blocking_state PRIVATE Threads::Threads)
    add_test(NAME zsharp_vm_blocking_state COMMAND zsharp_test_vm_blocking_state)
    set_tests_properties(zsharp_vm_blocking_state PROPERTIES TIMEOUT 15)
    add_test(
        NAME zsharp_installer_regressions
        COMMAND ${CMAKE_COMMAND}
            "-DINSTALLER_BIN=$<TARGET_FILE:zsharp_installer>"
            "-DRUNTIME_BIN=$<TARGET_FILE:zsharp>"
            "-DTEST_PLATFORM=${ZSHARP_TEST_PLATFORM}"
            "-DTEST_ROOT=${CMAKE_CURRENT_BINARY_DIR}/installer-test"
            "-DZIP_TOOL=$<TARGET_FILE:zsharp_test_zip>"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/installer/run-installer-tests.cmake"
    )
    if(WIN32)
        add_test(
            NAME zsharp_setup_regressions
            COMMAND ${CMAKE_COMMAND}
                "-DINSTALLER_BIN=$<TARGET_FILE:zsharp_setup>"
                "-DRUNTIME_BIN=$<TARGET_FILE:zsharp>"
                "-DTEST_PLATFORM=${ZSHARP_TEST_PLATFORM}"
                "-DTEST_ROOT=${CMAKE_CURRENT_BINARY_DIR}/setup-installer-test"
                "-DZIP_TOOL=$<TARGET_FILE:zsharp_test_zip>"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/installer/run-installer-tests.cmake"
        )
    endif()
endif()
