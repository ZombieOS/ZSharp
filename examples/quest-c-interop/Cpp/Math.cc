#include "zsharp_cpp.h"

#include <cstdio>
#include <string_view>

extern "C" ZSHARP_CPP_EXPORT int zsharp_cpp_call_v1(
    uint32_t abi_version, const char *function,
    const ZSharpCppValue *arguments, size_t argument_count,
    ZSharpCppValue *result, char *error, size_t error_size) {
    if (abi_version == ZSHARP_CPP_ABI_VERSION && std::string_view(function) == "triple" &&
        argument_count == 1 && arguments[0].type == ZSHARP_CPP_NUMBER) {
        *result = {ZSHARP_CPP_NUMBER, arguments[0].number * 3.0, nullptr};
        return 1;
    }
    std::snprintf(error, error_size, "triple expects one number");
    return 0;
}
