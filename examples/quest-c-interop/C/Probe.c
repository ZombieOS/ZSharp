#include "zsharp_c.h"

#include <stdio.h>
#include <string.h>

ZSHARP_C_EXPORT int zsharp_c_register_v1(ZSharpCSyntaxRegistry *registry,
                                         char *error, size_t error_size) {
    return registry != NULL && registry->abi_version == ZSHARP_C_ABI_VERSION &&
           registry->add_expression(registry->context, "QuestDouble({value})",
                                    "twice", error, error_size);
}

ZSHARP_C_EXPORT int zsharp_c_call_v1(uint32_t abi_version, const char *function,
                                      const ZSharpCValue *arguments, size_t argument_count,
                                      ZSharpCValue *result, char *error, size_t error_size) {
    if (abi_version == ZSHARP_C_ABI_VERSION && strcmp(function, "twice") == 0 &&
        argument_count == 1 && arguments[0].type == ZSHARP_C_NUMBER) {
        *result = (ZSharpCValue){
            .type = ZSHARP_C_NUMBER,
            .number = arguments[0].number * 2.0
        };
        return 1;
    }
    snprintf(error, error_size, "twice expects one number");
    return 0;
}
