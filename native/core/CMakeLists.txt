include("${CMAKE_CURRENT_LIST_DIR}/c23.cmake")

add_library(zsharp_language_core STATIC
    ../src/language/bytecode.c
    ../src/language/decimal.c
    ../src/language/hash.c
    ../src/language/lexer.c
    ../src/language/parser.c
    ../src/language/time_api.c
    ../src/xr/xr_input.c
    ../src/xr/xr_hands.c
    ../src/xr/xr_ui.c
    ../src/game/gamepad_input.c
)
target_include_directories(zsharp_language_core
    PUBLIC ../include ../src)
target_compile_definitions(zsharp_language_core PUBLIC
    ZSHARP_GEN2_PREVIEW=$<BOOL:${ZSHARP_GEN2_PREVIEW}>)
zsharp_enable_c23(zsharp_language_core PUBLIC)
set_target_properties(zsharp_language_core PROPERTIES
    POSITION_INDEPENDENT_CODE ON)

# Local comparison builds can select operations independently. The normal core
# has no RYPE dependency and never loads libraries from a Z# project.
option(ZSHARP_TRIAL_RYPE_REMAINDER "Compare RYPE integer remainder in ZVM" OFF)
option(ZSHARP_TRIAL_RYPE_UTC "Compare RYPE ISO UTC conversion in ZVM" OFF)
if(ZSHARP_RYPE_BETA)
    # Only the measured remainder path is part of the opt-in desktop beta.
    set(ZSHARP_TRIAL_RYPE_REMAINDER ON)
    set(ZSHARP_TRIAL_RYPE_UTC OFF)
    target_compile_definitions(zsharp_language_core PUBLIC ZSHARP_RYPE_BETA=1)
elseif(ZSHARP_TRIAL_RYPE_REMAINDER OR ZSHARP_TRIAL_RYPE_UTC)
    if(NOT ZSHARP_GEN2_PREVIEW OR ZSHARP_BETA_RELEASE_VERSION OR ANDROID OR ZSHARP_CORE_ONLY)
        message(FATAL_ERROR "Local RYPE trials require an unlabelled Gen 2 desktop preview")
    endif()
    target_compile_definitions(zsharp_language_core PUBLIC ZSHARP_RYPE_LOCAL_TRIAL=1)
endif()
if(ZSHARP_TRIAL_RYPE_REMAINDER OR ZSHARP_TRIAL_RYPE_UTC)
    add_subdirectory(../rype rype)
endif()
