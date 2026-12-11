# Use the same pinned Khronos loader as desktop PCVR.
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
set_property(TARGET openxr_loader PROPERTY POSITION_INDEPENDENT_CODE ON)

target_sources(zsharp_android_vm PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/game_xr_android.c"
    "${CMAKE_CURRENT_LIST_DIR}/xr_gles.c")
target_compile_definitions(zsharp_android_vm PRIVATE
    ZSHARP_HAS_OPENXR=1 ZSHARP_ANDROID_OPENXR=1)
target_link_libraries(zsharp_android_vm PRIVATE OpenXR::openxr_loader EGL GLESv3)
