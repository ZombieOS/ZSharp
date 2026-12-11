include_guard(GLOBAL)
include(CheckCSourceCompiles)

function(zsharp_enable_c23 target)
    if(CMAKE_C_COMPILER_ID STREQUAL "MSVC")
        message(FATAL_ERROR "Z# requires C23. Configure Visual Studio with -T ClangCL.")
    endif()
    if(CMAKE_C_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
        # ClangCL accepts C standard flags via its Clang driver option.
        set(c23_flag "/clang:-std=c23")
    else()
        # Keep POSIX functions and platform extensions available.
        set(c23_flag "-std=gnu23")
    endif()
    set(CMAKE_REQUIRED_FLAGS "${CMAKE_REQUIRED_FLAGS} ${c23_flag}")
    check_c_source_compiles([=[
        #if !defined(__STDC_VERSION__) || __STDC_VERSION__ < 202311L
        #error Z# requires the final C23 language mode
        #endif
        int main(void) { return 0; }
    ]=] ZSHARP_C23_SUPPORTED)
    if(NOT ZSHARP_C23_SUPPORTED)
        message(FATAL_ERROR "Z# requires a compiler with the final C23 mode, such as Clang 18 or GCC 15.")
    endif()
    if(ARGC GREATER 1)
        set(visibility "${ARGV1}")
    else()
        set(visibility PRIVATE)
    endif()
    target_compile_options(${target} ${visibility} "$<$<COMPILE_LANGUAGE:C>:${c23_flag}>")
endfunction()
