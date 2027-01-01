if(NOT DEFINED BIN OR NOT DEFINED TEST_DIR)
    message(FATAL_ERROR "JSON test paths were not supplied")
endif()

file(MAKE_DIRECTORY "${TEST_DIR}")
file(COPY "${CMAKE_CURRENT_LIST_DIR}/../fixtures/syntax/JsonDocument.zsharp" DESTINATION "${TEST_DIR}")
file(COPY "${CMAKE_CURRENT_LIST_DIR}/../fixtures/nested-json/" DESTINATION "${TEST_DIR}")
file(WRITE "${TEST_DIR}/Root.json" [=[{"loaded":[false,null]}]=])
file(WRITE "${TEST_DIR}/LoadDocument.zsharp" [=[
zsharp = type.script
noticed room Main[] (
 import ZSharp.JSON():
 noticed brain Start[] (
  JSON Document = JSON.load("Root.json"):
  Print(JSON.stringify(Document)):
 )
)
]=])

function(check_source_and_bytecode name expected)
    execute_process(COMMAND "${BIN}" compile "${name}.zsharp" -o "${name}.zbc"
        WORKING_DIRECTORY "${TEST_DIR}" RESULT_VARIABLE compile_result
        ERROR_VARIABLE compile_error OUTPUT_QUIET)
    if(NOT compile_result EQUAL 0)
        message(FATAL_ERROR "${name} compilation failed: ${compile_error}")
    endif()
    foreach(mode IN ITEMS run run-bytecode)
        if(mode STREQUAL "run")
            set(extension zsharp)
        else()
            set(extension zbc)
        endif()
        execute_process(COMMAND "${BIN}" ${mode} "${name}.${extension}"
            WORKING_DIRECTORY "${TEST_DIR}" RESULT_VARIABLE run_result
            OUTPUT_VARIABLE output ERROR_VARIABLE error OUTPUT_STRIP_TRAILING_WHITESPACE)
        string(REPLACE "\r\n" "\n" output "${output}")
        if(NOT run_result EQUAL 0 OR NOT output STREQUAL expected)
            message(FATAL_ERROR "${name} ${mode} failed: ${output}\n${error}")
        endif()
    endforeach()
endfunction()

check_source_and_bytecode(JsonDocument [=[900719925474099399003
alive
alive
2
alive
dead
123.4
{"key space":"line\u000aend"}
0.01
[[],[{"nested":-0.012}],true,null]
null
"quotes \" and slash \\"]=])
check_source_and_bytecode(Main [=[localhost
dead
4d
900719925474099312345
900719925474099398765
0
25566
from text
42
12/40
7/20]=])
check_source_and_bytecode(LoadDocument [=[{"loaded":[false,null]}]=])

function(check_invalid_json name payload)
    set(source [=[
zsharp = type.script
noticed room Main[] (
 import ZSharp.JSON():
 noticed brain Start[] ( JSON Invalid = JSON.parse('''@payload@'''): )
)
]=])
    string(CONFIGURE "${source}" source @ONLY)
    file(WRITE "${TEST_DIR}/InvalidJson.zsharp" "${source}")
    execute_process(COMMAND "${BIN}" run InvalidJson.zsharp
        WORKING_DIRECTORY "${TEST_DIR}" RESULT_VARIABLE invalid_result
        ERROR_VARIABLE error OUTPUT_QUIET)
    if(invalid_result EQUAL 0 OR NOT error MATCHES "invalid JSON")
        message(FATAL_ERROR "Expected ${name} to be rejected: ${error}")
    endif()
endfunction()

check_invalid_json("duplicate keys" [=[{"id":1,"id":2}]=])
check_invalid_json("trailing array comma" [=[[1,]]=])
check_invalid_json("escaped NUL" [=[["\u0000"]]=])
check_invalid_json("oversized exponent" "1e1000000")
string(REPEAT "1e65530," 260 oversized_numbers)
check_invalid_json("aggregate number expansion" "[${oversized_numbers}0]")
