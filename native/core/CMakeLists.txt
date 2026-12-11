include("${CMAKE_CURRENT_LIST_DIR}/c23.cmake")

add_library(zsharp_language_core STATIC
    ../src/bytecode.c
    ../src/decimal.c
    ../src/hash.c
    ../src/lexer.c
    ../src/parser.c
    ../src/time_api.c
    ../src/xr_input.c
    ../src/xr_hands.c
    ../src/xr_ui.c
    ../src/gamepad_input.c
)
target_include_directories(zsharp_language_core
    PUBLIC ../include ../src)
if(ZSHARP_GEN2_PREVIEW)
    target_compile_definitions(zsharp_language_core PUBLIC ZSHARP_GEN2_PREVIEW=1)
endif()
zsharp_enable_c23(zsharp_language_core PUBLIC)
set_target_properties(zsharp_language_core PROPERTIES
    POSITION_INDEPENDENT_CODE ON)
