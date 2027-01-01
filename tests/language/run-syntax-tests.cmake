if(NOT DEFINED ZSHARP_BIN OR NOT DEFINED PROJECT_ROOT OR
   NOT DEFINED TEST_OUTPUT OR NOT DEFINED TEST_PACKAGE OR
   NOT DEFINED TEST_SOURCE_PACKAGE OR NOT DEFINED TEST_GAME_PACKAGE OR
   NOT DEFINED TEST_GAME_SOURCE_PACKAGE OR
   NOT DEFINED TEST_PACKAGE_PROJECT OR NOT DEFINED TEST_GAME_PROJECT OR
   NOT DEFINED TEST_3D_GAME_PROJECT OR
   NOT DEFINED TEST_PACKAGE_CACHE OR NOT DEFINED TEST_PROJECT_REGISTRY OR
   NOT DEFINED TEST_SHORTCUT_CACHE OR NOT DEFINED TEST_DESKTOP OR
   NOT DEFINED TEST_CPP_PROJECT)
    message(FATAL_ERROR "The Z# test paths were not supplied")
endif()

if(DEFINED TEST_C_PROJECT AND NOT TEST_C_PROJECT STREQUAL "")
    execute_process(
        COMMAND "${ZSHARP_BIN}" run Main.zsharp
        WORKING_DIRECTORY "${TEST_C_PROJECT}"
        RESULT_VARIABLE c_result
        OUTPUT_VARIABLE c_output
        ERROR_VARIABLE c_error)
    if(NOT c_result EQUAL 0 OR
       NOT c_output MATCHES "Hello from C, Tester!" OR
       NOT c_output MATCHES "42" OR
       NOT c_output MATCHES "EXPRESSION CLIENT" OR
       NOT c_output MATCHES "EXPRESSION COMBINED" OR
       NOT c_output MATCHES "EXPRESSION OVERLOAD" OR
       NOT c_output MATCHES "C STATE RETAINED" OR
       NOT c_output MATCHES "43" OR
       NOT c_output MATCHES "Custom C syntax moved Tester to Spawn" OR
       NOT c_output MATCHES "Custom C syntax moved Tester to Hub" OR
       NOT c_output MATCHES "InlineDestination" OR
       NOT c_output MATCHES "WordDestination" OR
       NOT c_output MATCHES "C NESTED EXPRESSIONS" OR
       NOT c_output MATCHES "C CAPTURE EVALUATED ONCE" OR
       NOT c_output MATCHES "Detections: Windows=1 Linux=0 MacOS=1")
        message(FATAL_ERROR
            "C interoperability test failed (${c_result})\n"
            "stdout: ${c_output}\nstderr: ${c_error}")
    endif()
    execute_process(COMMAND "${ZSHARP_BIN}" compile Main.zsharp -o Expressions.zbc
        WORKING_DIRECTORY "${TEST_C_PROJECT}"
        RESULT_VARIABLE c_compile ERROR_VARIABLE c_error)
    if(NOT c_compile EQUAL 0)
        message(FATAL_ERROR "C expression bytecode compilation failed: ${c_error}")
    endif()
    execute_process(COMMAND "${ZSHARP_BIN}" run-bytecode Expressions.zbc
        WORKING_DIRECTORY "${TEST_C_PROJECT}"
        RESULT_VARIABLE c_run OUTPUT_VARIABLE c_output ERROR_VARIABLE c_error)
    if(NOT c_run EQUAL 0 OR NOT c_output MATCHES "EXPRESSION COMBINED" OR
       NOT c_output MATCHES "EXPRESSION OVERLOAD" OR
       NOT c_output MATCHES "C STATE RETAINED" OR
       NOT c_output MATCHES "43")
        message(FATAL_ERROR "C expression bytecode execution failed: ${c_output}\n${c_error}")
    endif()
endif()
get_filename_component(WINDOW_DIR "${TEST_OUTPUT}" DIRECTORY)
file(COPY "${PROJECT_ROOT}/tests/fixtures/window/" DESTINATION "${WINDOW_DIR}")
execute_process(COMMAND "${ZSHARP_BIN}" run "${PROJECT_ROOT}/tests/fixtures/syntax/else-if.zsharp"
    RESULT_VARIABLE elseif_result OUTPUT_VARIABLE elseif_output ERROR_VARIABLE elseif_error)
if(NOT elseif_result EQUAL 0 OR NOT elseif_output MATCHES "SECOND[\r\n]+FIRST[\r\n]+FALLBACK[\r\n]+CONTINUES[\r\n]+CONSOLE SHUTDOWN" OR elseif_output MATCHES "WRONG")
    message(FATAL_ERROR "else if regression failed: ${elseif_output}\n${elseif_error}")
endif()
set(FILE_IO_DIR "${CMAKE_CURRENT_BINARY_DIR}/file-io-project")
set(MATH_DIR "${PROJECT_ROOT}/tests/fixtures/math")
set(ICON_INVALID_PROJECT "${CMAKE_CURRENT_BINARY_DIR}/icon-invalid-project")
set(ENV{ZSHARP_SKIP_UPDATE_CHECK} "1")
set(ENV{ZSHARP_PACKAGE_REGISTRY} "${TEST_PROJECT_REGISTRY}.packages")
set(ENV{ZSHARP_PLAY_STATS_REGISTRY} "${TEST_PROJECT_REGISTRY}.playtime")
file(REMOVE "${TEST_OUTPUT}" "${TEST_OUTPUT}.mutation"
            "${TEST_PACKAGE}" "${TEST_SOURCE_PACKAGE}"
            "${TEST_GAME_PACKAGE}" "${TEST_GAME_SOURCE_PACKAGE}")
file(REMOVE_RECURSE "${TEST_PACKAGE_CACHE}" "${TEST_SHORTCUT_CACHE}"
                    "${TEST_DESKTOP}" "${TEST_PACKAGE_PROJECT}"
                    "${TEST_GAME_PROJECT}" "${ICON_INVALID_PROJECT}"
                    "${FILE_IO_DIR}")
file(REMOVE "${TEST_PROJECT_REGISTRY}")
file(REMOVE "${TEST_PROJECT_REGISTRY}.packages")
file(REMOVE "${TEST_PROJECT_REGISTRY}.playtime")
file(MAKE_DIRECTORY "${TEST_PACKAGE_PROJECT}")
file(MAKE_DIRECTORY "${TEST_GAME_PROJECT}")
file(MAKE_DIRECTORY "${FILE_IO_DIR}")
file(COPY "${PROJECT_ROOT}/tests/fixtures/file_io/" DESTINATION "${FILE_IO_DIR}")
file(COPY "${PROJECT_ROOT}/tests/fixtures/package/"
     DESTINATION "${TEST_PACKAGE_PROJECT}")
file(MAKE_DIRECTORY "${TEST_PACKAGE_PROJECT}/assets")
configure_file("${PROJECT_ROOT}/native/assets/zsharp.png"
    "${TEST_PACKAGE_PROJECT}/assets/project-icon.png" COPYONLY)
file(APPEND "${TEST_PACKAGE_PROJECT}/project.zsettings"
     "\nIcon: \"assets/project-icon.png\":\n")
file(MAKE_DIRECTORY "${ICON_INVALID_PROJECT}")
file(COPY "${PROJECT_ROOT}/tests/fixtures/package/"
     DESTINATION "${ICON_INVALID_PROJECT}")
file(APPEND "${ICON_INVALID_PROJECT}/project.zsettings"
     "\nIcon: \"assets/missing.png\":\n")
file(COPY "${PROJECT_ROOT}/tests/fixtures/game_package/"
     DESTINATION "${TEST_GAME_PROJECT}")
file(REMOVE_RECURSE "${TEST_3D_GAME_PROJECT}")
file(COPY "${PROJECT_ROOT}/tests/fixtures/game_3d/"
     DESTINATION "${TEST_3D_GAME_PROJECT}")

function(expect_success label working_dir)
    execute_process(
        COMMAND "${ZSHARP_BIN}" ${ARGN}
        WORKING_DIRECTORY "${working_dir}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
    )
    if(NOT result EQUAL 0)
        message(FATAL_ERROR
            "${label} failed (${result})\nstdout: ${output}\nstderr: ${error}")
    endif()
endfunction()

function(expect_failure label expected working_dir)
    execute_process(
        COMMAND "${ZSHARP_BIN}" ${ARGN}
        WORKING_DIRECTORY "${working_dir}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
    )
    if(result EQUAL 0)
        message(FATAL_ERROR "${label} unexpectedly succeeded")
    endif()
    string(CONCAT combined "${output}" "${error}")
    string(FIND "${combined}" "${expected}" match_index)
    if(match_index EQUAL -1)
        message(FATAL_ERROR
            "${label} did not report '${expected}'\n${combined}")
    endif()
endfunction()

set(comment_project "${CMAKE_CURRENT_BINARY_DIR}/block-comments-project")
file(MAKE_DIRECTORY "${comment_project}")
configure_file("${PROJECT_ROOT}/tests/fixtures/math/project.zsettings"
               "${comment_project}/project.zsettings" COPYONLY)
set(comment_source "${comment_project}/Main.zsharp")
file(WRITE "${comment_source}" [=[/* Before the header */
zsharp = type.script
noticed room Main[] (
    noticed brain Start[] (
        /* Commented code and a second opener /*
        Print("commented out"):
        */
        Print(8 / /* divisor */ 2):
        Print("/* text */ // still text"):
        Print('''/* triple-quoted text */'''):
        // Print("still commented out"):
    )
)
/**/]=])
execute_process(COMMAND "${ZSHARP_BIN}" run "${comment_source}"
    RESULT_VARIABLE comment_result OUTPUT_VARIABLE comment_output
    ERROR_VARIABLE comment_error)
string(STRIP "${comment_output}" comment_output)
string(REPLACE "\r\n" "\n" comment_output "${comment_output}")
if(NOT comment_result EQUAL 0 OR
   NOT comment_output STREQUAL "4\n/* text */ // still text\n/* triple-quoted text */")
    message(FATAL_ERROR
        "Block comment regression failed: ${comment_output}\n${comment_error}")
endif()
file(APPEND "${comment_source}" "\n  /* missing closer\nmultiple lines")
expect_failure("Unterminated comment reports its opening position"
               ":15:3: error: unterminated block comment"
               "${CMAKE_CURRENT_BINARY_DIR}" check "${comment_source}")

if(DEFINED TEST_C_CONFLICT_PROJECT AND
   NOT TEST_C_CONFLICT_PROJECT STREQUAL "")
    expect_failure("C syntax cannot override Print"
                   "custom C syntax cannot replace a built-in statement"
                   "${TEST_C_CONFLICT_PROJECT}" check Main.zsharp)
endif()
if(DEFINED TEST_C_PROJECT AND NOT TEST_C_PROJECT STREQUAL "")
    set(c_legacy_project "${CMAKE_CURRENT_BINARY_DIR}/c-legacy-project")
    file(REMOVE_RECURSE "${c_legacy_project}")
    file(COPY "${TEST_C_PROJECT}/" DESTINATION "${c_legacy_project}")
    file(READ "${c_legacy_project}/project.zsettings" c_legacy_settings)
    string(REPLACE "ZSharp: [1.2.0.0]:" "ZSharp: [1.1.4.0]:"
           c_legacy_settings "${c_legacy_settings}")
    file(WRITE "${c_legacy_project}/project.zsettings"
         "${c_legacy_settings}")
    expect_failure("C version gate"
                   "C imports require ZSharp: [1.2.0.0]"
                   "${c_legacy_project}" check Main.zsharp)
endif()

set(SCENE_OVERRIDE_PROJECT "${CMAKE_CURRENT_BINARY_DIR}/scene-overrides-project")
file(REMOVE_RECURSE "${SCENE_OVERRIDE_PROJECT}")
file(MAKE_DIRECTORY "${SCENE_OVERRIDE_PROJECT}")
foreach(source project.zsettings Cube.zobject Main.zscene Main.zsharp)
    file(COPY_FILE "${PROJECT_ROOT}/tests/fixtures/game_scene_overrides/${source}"
         "${SCENE_OVERRIDE_PROJECT}/${source}")
endforeach()
expect_success("scene instance appearance overrides" "${PROJECT_ROOT}"
               package game "${SCENE_OVERRIDE_PROJECT}" SceneOverridesTest)

execute_process(
    COMMAND "${ZSHARP_BIN}" run Main.zsharp
    WORKING_DIRECTORY "${TEST_CPP_PROJECT}"
    RESULT_VARIABLE cpp_result
    OUTPUT_VARIABLE cpp_output
    ERROR_VARIABLE cpp_error)
if(NOT cpp_result EQUAL 0 OR
   NOT cpp_output MATCHES "Hello from C\\+\\+, Tester!" OR
   NOT cpp_output MATCHES "42" OR
   NOT cpp_output MATCHES "C\\+\\+ status alive" OR
   NOT cpp_output MATCHES "C\\+\\+ module state retained" OR
   NOT cpp_output MATCHES "C\\+\\+ shutdown state retained")
    message(FATAL_ERROR
        "C++ interoperability test failed (${cpp_result})\n"
        "stdout: ${cpp_output}\nstderr: ${cpp_error}")
endif()


if(DEFINED TEST_RUST_PROJECT AND NOT TEST_RUST_PROJECT STREQUAL "")
    execute_process(
        COMMAND "${ZSHARP_BIN}" run Main.zsharp
        WORKING_DIRECTORY "${TEST_RUST_PROJECT}"
        RESULT_VARIABLE rust_result
        OUTPUT_VARIABLE rust_output
        ERROR_VARIABLE rust_error)
    if(NOT rust_result EQUAL 0 OR
       NOT rust_output MATCHES "Hello from Rust, Tester!" OR
       NOT rust_output MATCHES "42" OR
       NOT rust_output MATCHES "Rust status alive")
        message(FATAL_ERROR
            "Rust interoperability test failed (${rust_result})\n"
            "stdout: ${rust_output}\nstderr: ${rust_error}")
    endif()
    set(rust_legacy_project
        "${CMAKE_CURRENT_BINARY_DIR}/rust-legacy-project")
    file(REMOVE_RECURSE "${rust_legacy_project}")
    file(COPY "${TEST_RUST_PROJECT}/"
         DESTINATION "${rust_legacy_project}")
    file(READ "${rust_legacy_project}/project.zsettings" rust_legacy_settings)
    string(REPLACE "ZSharp: [1.1.4.0]:" "ZSharp: [1.1.3.0]:"
           rust_legacy_settings "${rust_legacy_settings}")
    file(WRITE "${rust_legacy_project}/project.zsettings"
         "${rust_legacy_settings}")
    expect_failure("Rust version gate" "Rust imports require ZSharp: [1.1.4.0]"
                   "${rust_legacy_project}" check Main.zsharp)
endif()

set(optional_uninstall_project
    "${CMAKE_CURRENT_BINARY_DIR}/optional-uninstall-project")
file(REMOVE_RECURSE "${optional_uninstall_project}")
file(COPY "${PROJECT_ROOT}/tests/fixtures/package/"
     DESTINATION "${optional_uninstall_project}")
file(READ "${optional_uninstall_project}/project.zsettings"
     optional_uninstall_settings)
string(REPLACE " Uninstall: \"Main.zsharp\":\n" ""
       optional_uninstall_settings "${optional_uninstall_settings}")
file(WRITE "${optional_uninstall_project}/project.zsettings"
     "${optional_uninstall_settings}")
expect_success("optional uninstall window packaging" "${PROJECT_ROOT}"
               package app "${optional_uninstall_project}" OptionalUninstall)
set(missing_startup_project
    "${CMAKE_CURRENT_BINARY_DIR}/missing-startup-project")
file(REMOVE_RECURSE "${missing_startup_project}")
file(COPY "${PROJECT_ROOT}/tests/fixtures/package/"
     DESTINATION "${missing_startup_project}")
file(READ "${missing_startup_project}/project.zsettings"
     missing_startup_settings)
string(REPLACE " Startup: \"Main.zsharp\":\n" ""
       missing_startup_settings "${missing_startup_settings}")
file(WRITE "${missing_startup_project}/project.zsettings"
     "${missing_startup_settings}")
expect_failure("required startup window" "Window must define Startup"
               "${PROJECT_ROOT}" package app
               "${missing_startup_project}" MissingStartup)

set(native_app_project "${CMAKE_CURRENT_BINARY_DIR}/native-app-project")
file(REMOVE_RECURSE "${native_app_project}")
file(MAKE_DIRECTORY "${native_app_project}/Engine")
file(COPY_FILE "${ZSHARP_BIN}" "${native_app_project}/Engine/native.exe")
file(WRITE "${native_app_project}/project.zsettings"
"zsharp = type.settings\n\nProject: \"Native App\":\nPID: \"native_app\":\nVersion: [1.1.3.1]:\nAuthors: [\"Z# Tests\"]:\nDescription: \"Native startup test.\":\nZSharp: [1.1.3.1]:\n\nDependencies (\n):\n\nNative[JSON] (\n [\n  {\n   \"platform\": \"${TEST_PLATFORM}\",\n   \"start\": \"Engine/native.exe\"\n  }\n ]\n):\n")
expect_success("native startup packaging" "${PROJECT_ROOT}"
               package app "${native_app_project}" NativeApp)
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env
            ZSHARP_SKIP_DESKTOP_INTEGRATION=1
            "ZSHARP_PACKAGE_CACHE=${TEST_PACKAGE_CACHE}"
            "ZSHARP_PACKAGE_REGISTRY=${TEST_PROJECT_REGISTRY}.native.packages"
            "ZSHARP_PLAY_STATS_REGISTRY=${TEST_PROJECT_REGISTRY}.native.playtime"
            "${ZSHARP_BIN}"
            "${native_app_project}/Packages/NativeApp.zapp" --version
    WORKING_DIRECTORY "${PROJECT_ROOT}"
    RESULT_VARIABLE native_app_result
    OUTPUT_VARIABLE native_app_output
    ERROR_VARIABLE native_app_error)
execute_process(COMMAND "${ZSHARP_BIN}" --version
                OUTPUT_VARIABLE native_expected_version
                OUTPUT_STRIP_TRAILING_WHITESPACE)
if(native_expected_version MATCHES "^Z# 2[.]")
    set(page_dir "${CMAKE_CURRENT_BINARY_DIR}/browser-javascript-project")
    file(MAKE_DIRECTORY "${page_dir}")
    foreach(page_file IN ITEMS project.zsettings Main.zsharp)
        configure_file("${PROJECT_ROOT}/browser/example/async/${page_file}"
                       "${page_dir}/${page_file}" COPYONLY)
    endforeach()
    expect_success("Browser paths and await" "${page_dir}" check Main.zsharp)
    expect_success("Compile page call" "${page_dir}" compile Main.zsharp -o Page.zbc)
    expect_success("Validate page bytecode" "${page_dir}" check-bytecode Page.zbc)
    file(READ "${page_dir}/Page.zbc" page_minor OFFSET 6 LIMIT 2 HEX)
    if(NOT page_minor STREQUAL "2300")
        message(FATAL_ERROR "Expected bytecode format 0.35 for the JavaScript import")
    endif()
    file(WRITE "${page_dir}/Ordinary.zsharp" [=[zsharp = type.script
noticed room Ordinary[] (
    noticed brain Start[] ( text await = "ok": Print(await): )
)
]=])
    expect_success("Compile ordinary module" "${page_dir}" compile Ordinary.zsharp -o Ordinary.zbc)
    file(READ "${page_dir}/Ordinary.zbc" ordinary_minor OFFSET 6 LIMIT 2 HEX)
    if(NOT ordinary_minor STREQUAL "2200")
        message(FATAL_ERROR "Modules without JavaScript should retain bytecode format 0.34")
    endif()
    file(READ "${page_dir}/project.zsettings" page_settings)
    string(REPLACE "ZSharp: [2.0.0.0]" "ZSharp: [1.5.0.0]" old_page_settings "${page_settings}")
    file(WRITE "${page_dir}/project.zsettings" "${old_page_settings}")
    expect_failure("Browser import version" "2.0.0.0" "${page_dir}" check Main.zsharp)
endif()
string(FIND "${native_app_output}" "${native_expected_version}"
       native_version_position)
if(NOT native_app_result EQUAL 0 OR native_expected_version STREQUAL "" OR
   native_version_position LESS 0)
    message(FATAL_ERROR
        "native startup launch failed (${native_app_result})\n"
        "stdout: ${native_app_output}\nstderr: ${native_app_error}")
endif()

execute_process(
    COMMAND "${ZSHARP_BIN}" run Main.zsharp
    WORKING_DIRECTORY "${MATH_DIR}"
    RESULT_VARIABLE math_result
    OUTPUT_VARIABLE math_output
    ERROR_VARIABLE math_error
)
foreach(math_marker
        "sin alive" "cos alive" "tan alive" "trig residue alive"
        "camera yaw alive" "sqrt alive" "abs alive"
        "min alive" "max alive" "conversion alive" "normalization alive")
    if(NOT math_output MATCHES "${math_marker}")
        message(FATAL_ERROR
            "native Math test missed '${math_marker}' (${math_result})\n"
            "stdout: ${math_output}\nstderr: ${math_error}")
    endif()
endforeach()
if(NOT math_result EQUAL 0)
    message(FATAL_ERROR
        "native Math test failed (${math_result})\n"
        "stdout: ${math_output}\nstderr: ${math_error}")
endif()

set(old_math_project "${CMAKE_CURRENT_BINARY_DIR}/old-math-project")
set(regex_dir "${CMAKE_CURRENT_BINARY_DIR}/regex-project")
file(MAKE_DIRECTORY "${regex_dir}")
file(COPY "${PROJECT_ROOT}/tests/fixtures/regex/" DESTINATION "${regex_dir}")
foreach(mode run run-bytecode)
    if(mode STREQUAL "run-bytecode")
        execute_process(COMMAND "${ZSHARP_BIN}" compile Main.zsharp -o Main.zbc
            WORKING_DIRECTORY "${regex_dir}" RESULT_VARIABLE regex_compile ERROR_VARIABLE regex_error)
        if(NOT regex_compile EQUAL 0)
            message(FATAL_ERROR "Regex compilation failed: ${regex_error}")
        endif()
        set(regex_file Main.zbc)
    else()
        set(regex_file Main.zsharp)
    endif()
    execute_process(COMMAND "${ZSHARP_BIN}" ${mode} ${regex_file}
        WORKING_DIRECTORY "${regex_dir}" RESULT_VARIABLE regex_result OUTPUT_VARIABLE regex_output ERROR_VARIABLE regex_error)
    foreach(marker "REGEX TEST" "REGEX MATCHES" "REGEX EMPTY" "REGEX REPLACE" "REGEX FLAGS")
        if(NOT regex_result EQUAL 0 OR NOT regex_output MATCHES "${marker}")
            message(FATAL_ERROR "Regex ${mode} failed: ${regex_output}\n${regex_error}")
        endif()
    endforeach()
endforeach()
expect_failure("invalid regex pattern" "Regex failed" "${regex_dir}" run Invalid.zsharp)
expect_failure("invalid regex type" "Regex arguments must be text" "${regex_dir}" run Type.zsharp)
expect_failure("invalid regex flags" "Regex failed" "${regex_dir}" run Flags.zsharp)
file(READ "${regex_dir}/project.zsettings" regex_settings)
string(REPLACE "ZSharp: [1.2.1.0]:" "ZSharp: [1.2.0.1]:" regex_settings "${regex_settings}")
file(WRITE "${regex_dir}/project.zsettings" "${regex_settings}")
expect_failure("old project Regex gate" "Regex requires ZSharp: [1.2.1.0]:" "${regex_dir}" check Main.zsharp)
set(power_dir "${CMAKE_CURRENT_BINARY_DIR}/power-project")
file(MAKE_DIRECTORY "${power_dir}")
file(COPY "${PROJECT_ROOT}/tests/fixtures/math_power/" DESTINATION "${power_dir}")
execute_process(COMMAND "${ZSHARP_BIN}" run Main.zsharp WORKING_DIRECTORY "${power_dir}"
    RESULT_VARIABLE power_result OUTPUT_VARIABLE power_output ERROR_VARIABLE power_error)
foreach(marker "power nested alive" "power fractional alive" "power signed alive" "power decimal alive")
    if(NOT power_result EQUAL 0 OR NOT power_output MATCHES "${marker}")
        message(FATAL_ERROR "Math.pow failed: ${power_output}\n${power_error}")
    endif()
endforeach()
execute_process(COMMAND "${ZSHARP_BIN}" compile Main.zsharp -o "${power_dir}/Main.zbc"
    WORKING_DIRECTORY "${power_dir}" RESULT_VARIABLE power_result ERROR_VARIABLE power_error)
if(NOT power_result EQUAL 0)
    message(FATAL_ERROR "Math.pow bytecode compilation failed: ${power_error}")
endif()
execute_process(COMMAND "${ZSHARP_BIN}" run-bytecode "${power_dir}/Main.zbc"
    WORKING_DIRECTORY "${power_dir}" RESULT_VARIABLE power_result OUTPUT_VARIABLE power_output ERROR_VARIABLE power_error)
if(NOT power_result EQUAL 0 OR NOT power_output MATCHES "power nested alive" OR NOT power_output MATCHES "power decimal alive")
    message(FATAL_ERROR "Math.pow bytecode failed: ${power_output}\n${power_error}")
endif()
expect_failure("Math.pow overflow" "Math.pow result exceeds" "${power_dir}" run Overflow.zsharp)
expect_failure("Math.pow domain" "negative bases require" "${power_dir}" run Domain.zsharp)
expect_failure("Math.pow zero negative" "zero cannot have" "${power_dir}" run Zero.zsharp)
file(READ "${power_dir}/project.zsettings" power_settings)
string(REPLACE "ZSharp: [1.2.1.0]:" "ZSharp: [1.2.0.1]:" power_settings "${power_settings}")
file(WRITE "${power_dir}/project.zsettings" "${power_settings}")
expect_failure("old project Math.pow gate" "Math.pow requires ZSharp: [1.2.1.0]:" "${power_dir}" check Main.zsharp)
set(inverse_trig_dir "${CMAKE_CURRENT_BINARY_DIR}/inverse-trig-project")
file(COPY "${PROJECT_ROOT}/tests/fixtures/math_inverse_trig/" DESTINATION "${inverse_trig_dir}")
execute_process(COMMAND "${ZSHARP_BIN}" compile Main.zsharp -o Main.zbc
    WORKING_DIRECTORY "${inverse_trig_dir}" RESULT_VARIABLE angle_result ERROR_VARIABLE angle_error)
if(NOT angle_result EQUAL 0)
    message(FATAL_ERROR "Inverse trig bytecode compilation failed: ${angle_error}")
endif()
foreach(mode run run-bytecode)
    if(mode STREQUAL "run")
        set(angle_file Main.zsharp)
    else()
        set(angle_file Main.zbc)
    endif()
    execute_process(COMMAND "${ZSHARP_BIN}" ${mode} ${angle_file}
        WORKING_DIRECTORY "${inverse_trig_dir}" RESULT_VARIABLE angle_result
        OUTPUT_VARIABLE angle_output ERROR_VARIABLE angle_error)
    foreach(marker "inverse trig angles alive" "inverse trig quadrants alive" "inverse trig zero alive")
        if(NOT angle_result EQUAL 0 OR NOT angle_output MATCHES "${marker}")
            message(FATAL_ERROR "Inverse trig ${mode} failed: ${angle_output}\n${angle_error}")
        endif()
    endforeach()
endforeach()
expect_failure("Math.asin domain" "Math.asin requires a number between -1 and 1" "${inverse_trig_dir}" run AsinDomain.zsharp)
expect_failure("Math.acos domain" "Math.acos requires a number between -1 and 1" "${inverse_trig_dir}" run AcosDomain.zsharp)
file(REMOVE_RECURSE "${old_math_project}")
file(COPY "${MATH_DIR}/" DESTINATION "${old_math_project}")
file(READ "${old_math_project}/project.zsettings" old_math_settings)
string(REPLACE "ZSharp: [1.1.2.3]:" "ZSharp: [1.1.2.1]:"
       old_math_settings "${old_math_settings}")
file(WRITE "${old_math_project}/project.zsettings"
     "${old_math_settings}")
expect_failure("old project native Math gate"
               "native Math functions require ZSharp: [1.1.2.2]:"
               "${old_math_project}" check Main.zsharp)

expect_success("native 3D game packaging" "${PROJECT_ROOT}"
               package game "${TEST_3D_GAME_PROJECT}" Native3DRegression)

set(python_marker "${TEST_OUTPUT}.python-worker.pid")
file(REMOVE "${python_marker}" "${python_marker}.closed")
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env "ZSHARP_PYTHON_TEST_MARKER=${python_marker}"
            "${ZSHARP_BIN}" run Main.zsharp
    WORKING_DIRECTORY "${PROJECT_ROOT}/tests/fixtures/python_project"
    RESULT_VARIABLE python_result
    OUTPUT_VARIABLE python_output
    ERROR_VARIABLE python_error
)
if(NOT python_result EQUAL 0 OR
   NOT python_output MATCHES "Hello, Tester!" OR
   NOT python_output MATCHES "42" OR
   NOT python_output MATCHES "Python status alive" OR
   NOT python_output MATCHES "Python persistent state alive" OR
   NOT python_output MATCHES "Python shutdown state alive")
    message(FATAL_ERROR
        "Python interoperability test failed (${python_result})\n"
        "stdout: ${python_output}\nstderr: ${python_error}")
endif()

if(NOT EXISTS "${python_marker}.closed")
    message(FATAL_ERROR "Python worker did not perform graceful interpreter cleanup")
endif()
foreach(blocking IN ITEMS 0 1)
    if(blocking)
        file(REMOVE "${python_marker}" "${python_marker}.closed")
        execute_process(
            COMMAND "${CMAKE_COMMAND}" -E env
                    "ZSHARP_PYTHON_TEST_MARKER=${python_marker}"
                    "ZSHARP_PYTHON_TEST_BLOCKING=1"
                    "${ZSHARP_BIN}" run Main.zsharp
            WORKING_DIRECTORY "${PROJECT_ROOT}/tests/fixtures/python_project"
            RESULT_VARIABLE worker_result OUTPUT_VARIABLE worker_output
            ERROR_VARIABLE worker_error TIMEOUT 15)
        if(NOT worker_result EQUAL 0 OR NOT worker_output MATCHES "Python persistent state alive")
            message(FATAL_ERROR "Python blocking-thread shutdown failed: ${worker_result}\n${worker_error}")
        endif()
    endif()
    file(READ "${python_marker}" worker_pid)
    if(WIN32)
        execute_process(COMMAND powershell -NoProfile -Command
            "if (Get-Process -Id ${worker_pid} -ErrorAction SilentlyContinue) { exit 1 }"
            RESULT_VARIABLE worker_alive)
    else()
        execute_process(COMMAND kill -0 "${worker_pid}" RESULT_VARIABLE worker_alive
                        ERROR_QUIET)
        if(worker_alive EQUAL 0)
            set(worker_alive 1)
        else()
            set(worker_alive 0)
        endif()
    endif()
    if(NOT worker_alive EQUAL 0)
        message(FATAL_ERROR "Python worker ${worker_pid} remained alive after ZVM exit")
    endif()
endforeach()

execute_process(
    COMMAND "${ZSHARP_BIN}" run Main.zsharp
    WORKING_DIRECTORY "${PROJECT_ROOT}/tests/fixtures/javascript_project"
    RESULT_VARIABLE javascript_result
    OUTPUT_VARIABLE javascript_output
    ERROR_VARIABLE javascript_error
)
if(NOT javascript_result EQUAL 0 OR
   NOT javascript_output MATCHES "Hello from JavaScript, Tester!" OR
   NOT javascript_output MATCHES "42" OR
   NOT javascript_output MATCHES "JavaScript status alive" OR
   NOT javascript_output MATCHES "JavaScript Unicode round trip alive" OR
   NOT javascript_output MATCHES "the word export stays intact" OR
   NOT javascript_output MATCHES "Async bridge" OR
   NOT javascript_output MATCHES "Default export works" OR
   NOT javascript_output MATCHES "\\[internal helper\\]" OR
   NOT javascript_output MATCHES "日本語" OR
   NOT javascript_output MATCHES "42" OR
   NOT javascript_output MATCHES "null")
    message(FATAL_ERROR
        "JavaScript interoperability test failed (${javascript_result})\n"
        "stdout: ${javascript_output}\nstderr: ${javascript_error}")
endif()

execute_process(
    COMMAND "${ZSHARP_BIN}" run Failure.zsharp
    WORKING_DIRECTORY "${PROJECT_ROOT}/tests/fixtures/javascript_project"
    RESULT_VARIABLE javascript_failure_result
    OUTPUT_VARIABLE javascript_failure_output
    ERROR_VARIABLE javascript_failure_error
)
if(javascript_failure_result EQUAL 0 OR
   NOT javascript_failure_error MATCHES "intentional JavaScript regression failure" OR
   NOT javascript_failure_error MATCHES "at Failure[.]Start [(]Failure[.]zsharp:[0-9]+:[0-9]+[)]")
    message(FATAL_ERROR
        "JavaScript diagnostic test failed (${javascript_failure_result})\n"
        "stdout: ${javascript_failure_output}\nstderr: ${javascript_failure_error}")
endif()

execute_process(
    COMMAND "${ZSHARP_BIN}" run Main.zsharp
    WORKING_DIRECTORY "${PROJECT_ROOT}/tests/fixtures/lua_project"
    RESULT_VARIABLE lua_result
    OUTPUT_VARIABLE lua_output
    ERROR_VARIABLE lua_error
)
if(NOT lua_result EQUAL 0 OR
   NOT lua_output MATCHES "Hello from Lua, Tester!" OR
   NOT lua_output MATCHES "42" OR
   NOT lua_output MATCHES "Lua status alive" OR
   NOT lua_output MATCHES "\\[first\\]" OR
   NOT lua_output MATCHES "日本語" OR
   NOT lua_output MATCHES "null")
    message(FATAL_ERROR
        "Lua interoperability test failed (${lua_result})\n"
        "stdout: ${lua_output}\nstderr: ${lua_error}")
endif()

execute_process(
    COMMAND "${ZSHARP_BIN}" run Failure.zsharp
    WORKING_DIRECTORY "${PROJECT_ROOT}/tests/fixtures/lua_project"
    RESULT_VARIABLE lua_failure_result
    OUTPUT_VARIABLE lua_failure_output
    ERROR_VARIABLE lua_failure_error
)
if(lua_failure_result EQUAL 0 OR
   NOT lua_failure_error MATCHES "intentional Lua regression failure" OR
   NOT lua_failure_error MATCHES "at Failure[.]Start [(]Failure[.]zsharp:[0-9]+:[0-9]+[)]")
    message(FATAL_ERROR
        "Lua diagnostic test failed (${lua_failure_result})\n"
        "stdout: ${lua_failure_output}\nstderr: ${lua_failure_error}")
endif()

set(old_lua_project "${CMAKE_CURRENT_BINARY_DIR}/old-lua-project")
file(REMOVE_RECURSE "${old_lua_project}")
file(COPY "${PROJECT_ROOT}/tests/fixtures/lua_project/"
     DESTINATION "${old_lua_project}")
file(READ "${old_lua_project}/project.zsettings" old_lua_settings)
string(REPLACE "ZSharp: [1.1.2.0]:" "ZSharp: [1.1.1.0]:"
       old_lua_settings "${old_lua_settings}")
file(WRITE "${old_lua_project}/project.zsettings" "${old_lua_settings}")
expect_failure("Lua version gate" "Lua imports require ZSharp"
               "${PROJECT_ROOT}" check "${old_lua_project}/Main.zsharp")

set(old_javascript_project "${CMAKE_CURRENT_BINARY_DIR}/old-javascript-project")
file(REMOVE_RECURSE "${old_javascript_project}")
file(COPY "${PROJECT_ROOT}/tests/fixtures/javascript_project/"
     DESTINATION "${old_javascript_project}")
file(READ "${old_javascript_project}/project.zsettings" old_js_settings)
string(REPLACE "ZSharp: [1.1.1.0]:" "ZSharp: [1.1.0.0]:"
       old_js_settings "${old_js_settings}")
file(WRITE "${old_javascript_project}/project.zsettings" "${old_js_settings}")
expect_failure("JavaScript version gate"
               "JavaScript imports require ZSharp"
               "${PROJECT_ROOT}" check "${old_javascript_project}/Main.zsharp")

execute_process(
    COMMAND "${ZSHARP_BIN}" run RoomState.zsharp
    WORKING_DIRECTORY "${PROJECT_ROOT}/tests/fixtures/syntax"
    RESULT_VARIABLE room_state_result
    OUTPUT_VARIABLE room_state_output
    ERROR_VARIABLE room_state_error
)
if(NOT room_state_result EQUAL 0 OR
   NOT room_state_output MATCHES "AAA" OR
   NOT room_state_output MATCHES "3")
    message(FATAL_ERROR
        "persistent room state test failed (${room_state_result})\n"
        "stdout: ${room_state_output}\nstderr: ${room_state_error}")
endif()

expect_success("window settings" "${WINDOW_DIR}"
               check project.zsettings)
expect_success("file I/O settings" "${FILE_IO_DIR}"
               check project.zsettings)
expect_success("file I/O source" "${FILE_IO_DIR}"
               check Main.zsharp)
set(old_file_io_project "${CMAKE_CURRENT_BINARY_DIR}/old-file-io-project")
file(REMOVE_RECURSE "${old_file_io_project}")
file(COPY "${PROJECT_ROOT}/tests/fixtures/file_io/"
     DESTINATION "${old_file_io_project}")
file(READ "${old_file_io_project}/project.zsettings" old_file_io_settings)
string(REPLACE "ZSharp: [1.1.2.0]:" "ZSharp: [1.1.1.0]:"
       old_file_io_settings "${old_file_io_settings}")
file(WRITE "${old_file_io_project}/project.zsettings"
     "${old_file_io_settings}")
expect_failure("file I/O version gate" "File I/O requires ZSharp"
               "${PROJECT_ROOT}" check "${old_file_io_project}/Main.zsharp")
execute_process(
    COMMAND "${ZSHARP_BIN}" run Main.zsharp
    WORKING_DIRECTORY "${FILE_IO_DIR}"
    RESULT_VARIABLE file_io_result
    OUTPUT_VARIABLE file_io_output
    ERROR_VARIABLE file_io_error
)
if(NOT file_io_result EQUAL 0 OR
   NOT file_io_output MATCHES "first second" OR
   NOT file_io_output MATCHES "alive")
    message(FATAL_ERROR
        "file I/O runtime test failed (${file_io_result})\n"
        "stdout: ${file_io_output}\nstderr: ${file_io_error}")
endif()
expect_failure("missing project icon" "project Icon"
               "${ICON_INVALID_PROJECT}" check project.zsettings)
expect_failure("settings cannot run directly"
               "project.zsettings cannot be run directly"
               "${WINDOW_DIR}" run project.zsettings)
expect_success("window source" "${WINDOW_DIR}"
               check Main.zsharp)
expect_success("window bytecode compilation" "${WINDOW_DIR}"
               compile Main.zsharp -o "${TEST_OUTPUT}")
expect_success("window bytecode validation" "${WINDOW_DIR}"
               check-bytecode "${TEST_OUTPUT}")
expect_success("window mutation bytecode compilation" "${WINDOW_DIR}"
               compile Mutations.zsharp -o "${TEST_OUTPUT}.mutation")
expect_success("window mutation bytecode validation" "${WINDOW_DIR}"
               check-bytecode "${TEST_OUTPUT}.mutation")
expect_success("Window namespace wildcard import" "${WINDOW_DIR}"
               check WildcardImport.zsharp)
expect_success("global official wildcard import" "${WINDOW_DIR}"
               check GlobalWildcardImport.zsharp)
if(WIN32)
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E env
                ZSHARP_WINDOW_AUTOCLOSE_MS=100
                ZSHARP_DISABLE_PROJECT_STARTS=1
                ZSHARP_WINDOW_AUTORUN_CALLBACK=Mutations:Actions:Theme
                "${ZSHARP_BIN}" run-bytecode "${TEST_OUTPUT}"
        WORKING_DIRECTORY "${WINDOW_DIR}"
        RESULT_VARIABLE window_result
        OUTPUT_VARIABLE window_output
        ERROR_VARIABLE window_error
    )
    if(NOT window_result EQUAL 0)
        message(FATAL_ERROR
            "native window smoke test failed (${window_result})\n"
            "stdout: ${window_output}\nstderr: ${window_error}")
    endif()
    string(FIND "${window_output}" "\n0\n1\n1\n1\n"
           input_metrics_index)
    if(input_metrics_index EQUAL -1)
        message(FATAL_ERROR
            "live text-input metrics returned unexpected values\n"
            "stdout: ${window_output}\nstderr: ${window_error}")
    endif()
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E env
                ZSHARP_WINDOW_AUTOCLOSE_MS=100
                "${ZSHARP_BIN}" run
                "${PROJECT_ROOT}/tests/fixtures/window_autostart/Main.zsharp"
        WORKING_DIRECTORY "${PROJECT_ROOT}/tests/fixtures/window_autostart"
        RESULT_VARIABLE auto_start_result
        OUTPUT_VARIABLE auto_start_output
        ERROR_VARIABLE auto_start_error
    )
    if(NOT auto_start_result EQUAL 0 OR
       NOT auto_start_output MATCHES "automatic start ran" OR
       NOT auto_start_output MATCHES "constructor-only module initialized" OR
       auto_start_output MATCHES "DR start ran")
        message(FATAL_ERROR
            "automatic project Start test failed (${auto_start_result})\n"
            "stdout: ${auto_start_output}\nstderr: ${auto_start_error}")
    endif()
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E env
                ZSHARP_WINDOW_AUTOCLOSE_MS=200
                "${ZSHARP_BIN}" run
                "${PROJECT_ROOT}/tests/fixtures/window_multitask/Main.zsharp"
        WORKING_DIRECTORY "${PROJECT_ROOT}/tests/fixtures/window_multitask"
        RESULT_VARIABLE multitask_result
        OUTPUT_VARIABLE multitask_output
        ERROR_VARIABLE multitask_error
    )
    if(NOT multitask_result EQUAL 0 OR
       NOT multitask_output MATCHES "multitask A ran" OR
       NOT multitask_output MATCHES "multitask B ran")
        message(FATAL_ERROR
            "window multitasking test failed (${multitask_result})\n"
            "stdout: ${multitask_output}\nstderr: ${multitask_error}")
    endif()
endif()
expect_failure("invalid window color" "exactly #RRGGBB"
               "${WINDOW_DIR}" check InvalidColor.zsharp)
expect_failure("gradient requires two colors" "at least two colors"
               "${WINDOW_DIR}" check InvalidGradient.zsharp)
expect_failure("wait/delay duration unit" "expected 'ms' or 's'"
               "${WINDOW_DIR}" check InvalidDelay.zsharp)
expect_failure("statements cannot be direct room members"
               "executable statements must be inside a brain function"
               "${WINDOW_DIR}" check InvalidRoomStatement.zsharp)
expect_failure("loops do not use a closing colon"
               "a loop closes with ')' and does not use ':' after it"
               "${WINDOW_DIR}" check InvalidLoopColon.zsharp)
expect_failure("misspelled UI field" "use 'height'"
               "${WINDOW_DIR}" check InvalidField.zsharp)
expect_failure("image inputs cannot be multiline"
               "multiline and wrap are only valid for a text textInput"
               "${WINDOW_DIR}" check InvalidImageMultiline.zsharp)
expect_failure("wrap requires multiline input"
               "textInput wrap requires multiline: alive"
               "${WINDOW_DIR}" check InvalidWrap.zsharp)
expect_failure("missing window feature import" "ZSharp.Window.Text"
               "${WINDOW_DIR}" check MissingFeatureImport.zsharp)
expect_success("project wildcard import" "${PROJECT_ROOT}"
               check tests/fixtures/imports/WildcardImport.zsharp)
expect_failure("wildcard import must be final"
               "'*' must be the final name in an import path"
               "${PROJECT_ROOT}"
               check tests/fixtures/imports/InvalidWildcardPosition.zsharp)
expect_failure("removed 2D script header" "expected 'window'"
               "${PROJECT_ROOT}" check tests/fixtures/syntax/Game2DHeader.zsharp)
expect_failure("removed 3D script header" "expected 'window'"
               "${PROJECT_ROOT}" check tests/fixtures/syntax/Game3DHeader.zsharp)
expect_success("SDL/Vulkan game runtime build" "${PROJECT_ROOT}"
               game-info)
expect_success("developer experience syntax" "${PROJECT_ROOT}"
               check tests/fixtures/syntax/DeveloperExperience.zsharp)
expect_success("custom JSON schema syntax" "${PROJECT_ROOT}"
               check tests/fixtures/syntax/JsonSchema.zsharp)
set(nested_json_dir "${CMAKE_CURRENT_BINARY_DIR}/nested-json-project")
file(COPY "${PROJECT_ROOT}/tests/fixtures/nested-json/" DESTINATION "${nested_json_dir}")
expect_success("compile nested JSON schemas" "${nested_json_dir}"
               compile Main.zsharp -o Main.zbc)
foreach(mode run run-bytecode)
    if(mode STREQUAL "run")
        set(nested_json_input Main.zsharp)
    else()
        set(nested_json_input Main.zbc)
    endif()
    execute_process(
        COMMAND "${ZSHARP_BIN}" ${mode} ${nested_json_input}
        WORKING_DIRECTORY "${nested_json_dir}"
        RESULT_VARIABLE nested_json_result
        OUTPUT_VARIABLE nested_json_output
        ERROR_VARIABLE nested_json_error)
    string(STRIP "${nested_json_output}" nested_json_output)
    string(REGEX REPLACE "\r\n" "\n" nested_json_output "${nested_json_output}")
    if(NOT nested_json_result EQUAL 0 OR
       NOT nested_json_output STREQUAL "localhost\ndead\n4d\n900719925474099312345\n900719925474099398765\n0\n25566\nfrom text\n42\n12/40\n7/20")
        message(FATAL_ERROR "Nested JSON ${mode} failed: ${nested_json_output}\n${nested_json_error}")
    endif()
endforeach()
file(READ "${nested_json_dir}/status.json" nested_json_content)
string(REPLACE "\"4d\"" "4" nested_json_content "${nested_json_content}")
file(WRITE "${nested_json_dir}/status.json" "${nested_json_content}")
expect_failure("mixed types in nested JSON text array" "schema"
               "${nested_json_dir}" run Main.zsharp)
expect_failure("new syntax requires declared project version"
               "requires ZSharp: [1.0.2.3]: or newer"
               "${PROJECT_ROOT}"
               check tests/fixtures/version_gate/Feature.zsharp)
execute_process(
    COMMAND "${ZSHARP_BIN}" run
            "${PROJECT_ROOT}/tests/fixtures/syntax/DeveloperExperience.zsharp"
    WORKING_DIRECTORY "${PROJECT_ROOT}"
    RESULT_VARIABLE developer_experience_result
    OUTPUT_VARIABLE developer_experience_output
    ERROR_VARIABLE developer_experience_error
)
if(NOT developer_experience_result EQUAL 0 OR
   NOT developer_experience_output MATCHES "L5:alive" OR
   NOT developer_experience_output MATCHES "random number accepted" OR
   NOT developer_experience_output MATCHES "random decimal accepted" OR
   NOT developer_experience_output MATCHES "random chance accepted")
    message(FATAL_ERROR
        "developer experience runtime test failed (${developer_experience_result})\n"
        "stdout: ${developer_experience_output}\n"
        "stderr: ${developer_experience_error}")
endif()
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env
            ZSHARP_WINDOW_FORCE_FAILURE=1
            "ZSHARP_PROJECT_REGISTRY=${TEST_PROJECT_REGISTRY}"
            "${ZSHARP_BIN}" project "${TEST_PACKAGE_PROJECT}/project.zsettings"
    WORKING_DIRECTORY "${PROJECT_ROOT}"
    RESULT_VARIABLE project_result
    OUTPUT_VARIABLE project_output
    ERROR_VARIABLE project_error
)
if(NOT project_result EQUAL 0 OR
   NOT project_output MATCHES "registered Z# project" OR
   NOT EXISTS "${TEST_PROJECT_REGISTRY}")
    message(FATAL_ERROR
        "project registration failed or attempted to launch (${project_result})\n"
        "stdout: ${project_output}\nstderr: ${project_error}")
endif()
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env
            ZSHARP_WINDOW_FORCE_FAILURE=1
            "ZSHARP_PROJECT_REGISTRY=${TEST_PROJECT_REGISTRY}"
            "${ZSHARP_BIN}" project "${TEST_PACKAGE_PROJECT}"
    WORKING_DIRECTORY "${PROJECT_ROOT}"
    RESULT_VARIABLE reregister_result
    OUTPUT_VARIABLE reregister_output
    ERROR_VARIABLE reregister_error
)
file(READ "${TEST_PROJECT_REGISTRY}" registry_contents)
string(REGEX MATCHALL "package_test" registry_entries
       "${registry_contents}")
list(LENGTH registry_entries registry_entry_count)
if(NOT reregister_result EQUAL 0 OR NOT registry_entry_count EQUAL 1)
    message(FATAL_ERROR
        "project re-registration was not idempotent (${reregister_result}, "
        "${registry_entry_count} entries)\n"
        "stdout: ${reregister_output}\nstderr: ${reregister_error}")
endif()
expect_success("application packaging" "${PROJECT_ROOT}"
               package app "${TEST_PACKAGE_PROJECT}" PackageTest
               --unbytecode)
execute_process(
    COMMAND "${ZSHARP_BIN}" hub add "${TEST_PACKAGE}"
    WORKING_DIRECTORY "${PROJECT_ROOT}"
    RESULT_VARIABLE hub_add_result
    OUTPUT_VARIABLE hub_add_output
    ERROR_VARIABLE hub_add_error
)
execute_process(
    COMMAND "${ZSHARP_BIN}" hub list
    WORKING_DIRECTORY "${PROJECT_ROOT}"
    RESULT_VARIABLE hub_list_result
    OUTPUT_VARIABLE hub_list_output
    ERROR_VARIABLE hub_list_error
)
if(NOT hub_add_result EQUAL 0 OR NOT hub_list_result EQUAL 0 OR
   NOT hub_list_output MATCHES "package_test" OR
   NOT hub_list_output MATCHES "Packaged Window Test")
    message(FATAL_ERROR
        "Hub package registration failed\n"
        "add: ${hub_add_output}${hub_add_error}\n"
        "list: ${hub_list_output}${hub_list_error}")
endif()
execute_process(
    COMMAND "${ZSHARP_BIN}" hub remove package_test
    WORKING_DIRECTORY "${PROJECT_ROOT}"
    RESULT_VARIABLE hub_remove_result
    ERROR_VARIABLE hub_remove_error
)
execute_process(
    COMMAND "${ZSHARP_BIN}" hub list
    WORKING_DIRECTORY "${PROJECT_ROOT}"
    RESULT_VARIABLE hub_empty_result
    OUTPUT_VARIABLE hub_empty_output
    ERROR_VARIABLE hub_empty_error
)
if(NOT hub_remove_result EQUAL 0 OR NOT hub_empty_result EQUAL 0 OR
   NOT hub_empty_output MATCHES "0 installed packages")
    message(FATAL_ERROR
        "Hub package removal failed\n${hub_remove_error}\n"
        "${hub_empty_output}${hub_empty_error}")
endif()
expect_success("game packaging" "${PROJECT_ROOT}"
               package game "${TEST_GAME_PROJECT}" PackageTest --unbytecode)
if(NOT EXISTS "${TEST_PACKAGE}" OR NOT EXISTS "${TEST_SOURCE_PACKAGE}")
    message(FATAL_ERROR
        "--unbytecode did not create both application packages")
endif()
if(NOT EXISTS "${TEST_GAME_PACKAGE}" OR
   NOT EXISTS "${TEST_GAME_SOURCE_PACKAGE}")
    message(FATAL_ERROR
        "game --unbytecode did not create both game packages")
endif()
set(future_game_project "${CMAKE_CURRENT_BINARY_DIR}/future-game-project")
file(REMOVE_RECURSE "${future_game_project}")
file(COPY "${PROJECT_ROOT}/tests/fixtures/game_package/"
     DESTINATION "${future_game_project}")
file(READ "${future_game_project}/project.zsettings" future_settings)
string(REGEX MATCH "([0-9]+)\\.([0-9]+)\\.([0-9]+)\\.([0-9]+)" ignored "${native_expected_version}")
math(EXPR future_revision "${CMAKE_MATCH_4} + 1")
set(future_version "${CMAKE_MATCH_1}.${CMAKE_MATCH_2}.${CMAKE_MATCH_3}.${future_revision}")
string(REPLACE "ZSharp: [1.0.2.1]:" "ZSharp: [${future_version}]:"
       future_settings "${future_settings}")
file(WRITE "${future_game_project}/project.zsettings" "${future_settings}")
expect_success("future-version game packaging" "${PROJECT_ROOT}"
               package game "${future_game_project}" FutureVersion)
set(ENV{ZSHARP_HUB_CONSOLE_ONLY} "1")
expect_failure("future-version package launch"
               "Update to at least ${future_version}!"
               "${PROJECT_ROOT}"
               open "${future_game_project}/Packages/FutureVersion.zgame")
unset(ENV{ZSHARP_HUB_CONSOLE_ONLY})
file(REMOVE_RECURSE "${future_game_project}")
set(source_zip "${CMAKE_CURRENT_BINARY_DIR}/PackageTest-unbytecoded.zip")
file(REMOVE "${source_zip}")
file(RENAME "${TEST_SOURCE_PACKAGE}" "${source_zip}")
file(READ "${source_zip}" source_zip_hex HEX)
file(RENAME "${source_zip}" "${TEST_SOURCE_PACKAGE}")
string(FIND "${source_zip_hex}" "504b0304" source_zip_signature)
string(FIND "${source_zip_hex}" "4d61696e2e7a7368617270" source_main_name)
string(FIND "${source_zip_hex}"
       "7a7368617270203d20747970652e7363726970743a77696e646f77"
       source_main_contents)
string(FIND "${source_zip_hex}" "2e7a73686172702d62797465636f6465"
       source_bytecode_name)
if(NOT source_zip_signature EQUAL 0 OR source_main_name EQUAL -1 OR
   source_main_contents EQUAL -1 OR NOT source_bytecode_name EQUAL -1)
    message(FATAL_ERROR
        "renamed unbytecoded package did not expose the original source tree")
endif()
expect_failure("package filename extension guard"
               "use the filename without .zapp or .zgame"
               "${PROJECT_ROOT}"
               package app "${TEST_PACKAGE_PROJECT}" Invalid.zapp)
expect_failure("package filename path guard"
               "contains an invalid character"
               "${PROJECT_ROOT}"
               package app "${TEST_PACKAGE_PROJECT}" ../Invalid)
expect_failure("invalid game object field"
               "unknown game object field"
               "${PROJECT_ROOT}/tests/fixtures/settings/game_invalid_object"
               package game
               "${PROJECT_ROOT}/tests/fixtures/settings/game_invalid_object" Invalid)
if(WIN32)
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E env
                ZSHARP_WINDOW_AUTOCLOSE_MS=100
                ZSHARP_DISABLE_PROJECT_STARTS=1
                ZSHARP_SKIP_DESKTOP_INTEGRATION=1
                "ZSHARP_PACKAGE_CACHE=${TEST_PACKAGE_CACHE}"
                "${ZSHARP_BIN}" run "${TEST_PACKAGE}"
        WORKING_DIRECTORY "${PROJECT_ROOT}"
        RESULT_VARIABLE package_result
        OUTPUT_VARIABLE package_output
        ERROR_VARIABLE package_error
    )
    if(NOT package_result EQUAL 0)
        message(FATAL_ERROR
            "package run smoke test failed (${package_result})\n"
            "stdout: ${package_output}\nstderr: ${package_error}")
    endif()
    if(NOT package_output MATCHES "running bytecoded startup")
        message(FATAL_ERROR
            "normal application package did not use bytecode\n${package_output}")
    endif()
    if(NOT EXISTS "${TEST_PROJECT_REGISTRY}.playtime")
        message(FATAL_ERROR "package launch did not create Hub playtime data")
    endif()
    file(READ "${TEST_PROJECT_REGISTRY}.playtime" playtime_contents)
    if(NOT playtime_contents MATCHES "package_test")
        message(FATAL_ERROR "Hub playtime data did not contain package_test")
    endif()
    set(stale_package "${CMAKE_CURRENT_BINARY_DIR}/StalePackage.zapp")
    file(COPY_FILE "${TEST_PACKAGE}" "${stale_package}" ONLY_IF_DIFFERENT)
    execute_process(
        COMMAND "${ZSHARP_BIN}" hub add "${stale_package}"
        RESULT_VARIABLE stale_add_result
        ERROR_VARIABLE stale_add_error
    )
    file(REMOVE "${stale_package}")
    execute_process(
        COMMAND "${ZSHARP_BIN}" hub list
        RESULT_VARIABLE stale_list_result
        OUTPUT_VARIABLE stale_list_output
        ERROR_VARIABLE stale_list_error
    )
    file(READ "${TEST_PROJECT_REGISTRY}.packages" pruned_registry)
    file(READ "${TEST_PROJECT_REGISTRY}.playtime" preserved_playtime)
    if(NOT stale_add_result EQUAL 0 OR NOT stale_list_result EQUAL 0 OR
       pruned_registry MATCHES "StalePackage.zapp" OR
       NOT preserved_playtime MATCHES "package_test")
        message(FATAL_ERROR
            "Hub did not prune a missing package while preserving its data\n"
            "add: ${stale_add_error}\nlist: ${stale_list_output}${stale_list_error}")
    endif()
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E env
                ZSHARP_WINDOW_AUTOCLOSE_MS=100
                ZSHARP_DISABLE_PROJECT_STARTS=1
                ZSHARP_SKIP_DESKTOP_INTEGRATION=1
                "ZSHARP_PACKAGE_CACHE=${TEST_PACKAGE_CACHE}"
                "${ZSHARP_BIN}" open-desktop "${TEST_PACKAGE}"
        WORKING_DIRECTORY "${PROJECT_ROOT}"
        RESULT_VARIABLE desktop_open_result
        ERROR_VARIABLE desktop_open_error
    )
    if(NOT desktop_open_result EQUAL 0)
        message(FATAL_ERROR
            "desktop package launch failed (${desktop_open_result})\n"
            "stderr: ${desktop_open_error}")
    endif()
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E env
                ZSHARP_WINDOW_AUTOCLOSE_MS=100
                ZSHARP_DISABLE_PROJECT_STARTS=1
                ZSHARP_SKIP_DESKTOP_INTEGRATION=1
                "ZSHARP_PACKAGE_CACHE=${TEST_PACKAGE_CACHE}"
                "${ZSHARP_BIN}" run "${TEST_SOURCE_PACKAGE}"
        WORKING_DIRECTORY "${PROJECT_ROOT}"
        RESULT_VARIABLE source_package_result
        OUTPUT_VARIABLE source_package_output
        ERROR_VARIABLE source_package_error
    )
    if(NOT source_package_result EQUAL 0 OR
       NOT source_package_output MATCHES "running unbytecoded source startup")
        message(FATAL_ERROR
            "unbytecoded package run failed (${source_package_result})\n"
            "stdout: ${source_package_output}\n"
            "stderr: ${source_package_error}")
    endif()
    file(MAKE_DIRECTORY "${TEST_DESKTOP}")
    set(shortcut_answer "${CMAKE_CURRENT_BINARY_DIR}/shortcut-answer.txt")
    file(WRITE "${shortcut_answer}" "yes\n")
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E env
                ZSHARP_WINDOW_AUTOCLOSE_MS=100
                ZSHARP_DISABLE_PROJECT_STARTS=1
                ZSHARP_SKIP_ASSOCIATION_INSTALL=1
                "ZSHARP_DESKTOP_DIRECTORY=${TEST_DESKTOP}"
                "ZSHARP_PACKAGE_CACHE=${TEST_SHORTCUT_CACHE}"
                "${ZSHARP_BIN}" open "${TEST_PACKAGE}"
        WORKING_DIRECTORY "${PROJECT_ROOT}"
        INPUT_FILE "${shortcut_answer}"
        RESULT_VARIABLE shortcut_result
        OUTPUT_VARIABLE shortcut_output
        ERROR_VARIABLE shortcut_error
    )
    if(NOT shortcut_result EQUAL 0 OR
       NOT EXISTS "${TEST_DESKTOP}/Packaged Window Test.lnk" OR
       NOT shortcut_output MATCHES "Desktop shortcut created")
        message(FATAL_ERROR
            "desktop shortcut prompt failed (${shortcut_result})\n"
            "stdout: ${shortcut_output}\nstderr: ${shortcut_error}")
    endif()
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E env
                ZSHARP_WINDOW_AUTOCLOSE_MS=100
                ZSHARP_DISABLE_PROJECT_STARTS=1
                ZSHARP_SKIP_ASSOCIATION_INSTALL=1
                "ZSHARP_DESKTOP_DIRECTORY=${TEST_DESKTOP}"
                "ZSHARP_PACKAGE_CACHE=${TEST_SHORTCUT_CACHE}"
                "${ZSHARP_BIN}" open "${TEST_PACKAGE}"
        WORKING_DIRECTORY "${PROJECT_ROOT}"
        RESULT_VARIABLE shortcut_refresh_result
        ERROR_VARIABLE shortcut_refresh_error
    )
    if(NOT shortcut_refresh_result EQUAL 0 OR
       NOT EXISTS "${TEST_DESKTOP}/Packaged Window Test.lnk")
        message(FATAL_ERROR
            "desktop shortcut refresh failed (${shortcut_refresh_result})\n"
            "stderr: ${shortcut_refresh_error}")
    endif()
    set(uninstall_package "${CMAKE_CURRENT_BINARY_DIR}/UninstallTest.zapp")
    file(COPY_FILE "${TEST_PACKAGE}" "${uninstall_package}" ONLY_IF_DIFFERENT)
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E env
                "ZSHARP_DESKTOP_DIRECTORY=${TEST_DESKTOP}"
                "ZSHARP_PACKAGE_CACHE=${TEST_SHORTCUT_CACHE}"
                "${ZSHARP_BIN}" uninstall "${uninstall_package}"
        WORKING_DIRECTORY "${PROJECT_ROOT}"
        INPUT_FILE "${shortcut_answer}"
        RESULT_VARIABLE uninstall_result
        OUTPUT_VARIABLE uninstall_output
        ERROR_VARIABLE uninstall_error
    )
    if(NOT uninstall_result EQUAL 0 OR EXISTS "${uninstall_package}" OR
       EXISTS "${TEST_DESKTOP}/Packaged Window Test.lnk" OR
       NOT uninstall_output MATCHES "Uninstall completed")
        message(FATAL_ERROR
            "desktop shortcut uninstall cleanup failed (${uninstall_result})\n"
            "stdout: ${uninstall_output}\nstderr: ${uninstall_error}")
    endif()
endif()
if(WIN32)
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E env
                ZSHARP_GAME_AUTOCLOSE_MS=250
                ZSHARP_SKIP_DESKTOP_INTEGRATION=1
                "ZSHARP_PACKAGE_CACHE=${TEST_PACKAGE_CACHE}"
                "${ZSHARP_BIN}" open "${TEST_GAME_PACKAGE}"
        WORKING_DIRECTORY "${PROJECT_ROOT}"
        RESULT_VARIABLE game_result
        OUTPUT_VARIABLE game_output
        ERROR_VARIABLE game_error
    )
    if(NOT game_result EQUAL 0 OR
       NOT game_output MATCHES "running bytecoded startup" OR
       NOT game_output MATCHES "game start ran" OR
       NOT game_output MATCHES "mouse edge properties resolved" OR
       NOT game_output MATCHES "game shutdown ran: started" OR
       NOT game_output MATCHES "other file shutdown ran" OR
       NOT game_output MATCHES "cancelled task cleanup: running" OR
       game_output MATCHES "DISABLED CLEANUP RAN")
        message(FATAL_ERROR
            "Vulkan game package smoke test failed (${game_result})\n"
            "stdout: ${game_output}\nstderr: ${game_error}")
    endif()
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E env
                ZSHARP_GAME_AUTOCLOSE_MS=250
                ZSHARP_SKIP_DESKTOP_INTEGRATION=1
                "ZSHARP_PACKAGE_CACHE=${TEST_PACKAGE_CACHE}"
                "${ZSHARP_BIN}" open "${TEST_GAME_SOURCE_PACKAGE}"
        WORKING_DIRECTORY "${PROJECT_ROOT}"
        RESULT_VARIABLE game_source_result
        OUTPUT_VARIABLE game_source_output
        ERROR_VARIABLE game_source_error
    )
    if(NOT game_source_result EQUAL 0 OR
       NOT game_source_output MATCHES "running unbytecoded source startup" OR
       NOT game_source_output MATCHES "game start ran" OR
       NOT game_source_output MATCHES "game shutdown ran: started" OR
       NOT game_source_output MATCHES "other file shutdown ran" OR
       NOT game_source_output MATCHES "cancelled task cleanup: running" OR
       game_source_output MATCHES "DISABLED CLEANUP RAN")
        message(FATAL_ERROR
            "source game package smoke test failed (${game_source_result})\n"
            "stdout: ${game_source_output}\n"
            "stderr: ${game_source_error}")
    endif()
endif()
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env
            ZSHARP_HUB_CONSOLE_ONLY=1
            ZSHARP_SKIP_DESKTOP_INTEGRATION=1
            ZSHARP_WINDOW_FORCE_FAILURE=1
            "ZSHARP_PACKAGE_CACHE=${TEST_PACKAGE_CACHE}"
            "${ZSHARP_BIN}" open "${TEST_PACKAGE}"
    WORKING_DIRECTORY "${PROJECT_ROOT}"
    RESULT_VARIABLE failure_result
    OUTPUT_VARIABLE failure_output
    ERROR_VARIABLE failure_error
)
string(CONCAT failure_combined "${failure_output}" "${failure_error}")
if(failure_result EQUAL 0 OR
   NOT failure_output MATCHES "Packaged Window Test failed to launch!" OR
   NOT failure_output MATCHES "forced window launch failure")
    message(FATAL_ERROR
        "failed app Hub routing did not preserve its reason (${failure_result})\n"
        "${failure_combined}")
endif()
expect_failure("Window settings dependency guard"
               "require the zsharpwindow dependency"
               "${PROJECT_ROOT}/tests/fixtures/settings/window_missing_dependency"
               check project.zsettings)
expect_failure("Window settings script-type guard"
               "must use zsharp = type.script:window"
               "${PROJECT_ROOT}/tests/fixtures/settings/window_wrong_type"
               check project.zsettings)
expect_failure("window ZSS declaration guard"
               "unsupported or invalid ZSS declaration"
               "${PROJECT_ROOT}/tests/fixtures/settings/window_invalid_zss"
               check project.zsettings)
expect_failure("game dependency guard"
               "require zsharpgame:1.0.0.1"
               "${PROJECT_ROOT}/tests/fixtures/settings/game_missing_dependency"
               package game
               "${PROJECT_ROOT}/tests/fixtures/settings/game_missing_dependency" Missing)

file(REMOVE "${TEST_OUTPUT}")
file(REMOVE "${TEST_PACKAGE}" "${TEST_SOURCE_PACKAGE}"
            "${TEST_GAME_PACKAGE}" "${TEST_GAME_SOURCE_PACKAGE}")
file(REMOVE_RECURSE "${TEST_PACKAGE_CACHE}")
file(REMOVE_RECURSE "${TEST_SHORTCUT_CACHE}" "${TEST_DESKTOP}")
file(REMOVE_RECURSE "${TEST_PACKAGE_PROJECT}")
file(REMOVE_RECURSE "${TEST_GAME_PROJECT}")
file(REMOVE_RECURSE "${ICON_INVALID_PROJECT}")
file(REMOVE "${TEST_PROJECT_REGISTRY}")
file(REMOVE "${TEST_PROJECT_REGISTRY}.playtime")
if(DEFINED shortcut_answer)
    file(REMOVE "${shortcut_answer}")
endif()
