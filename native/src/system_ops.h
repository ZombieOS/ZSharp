#ifndef ZSHARP_SYSTEM_OPS_H
#define ZSHARP_SYSTEM_OPS_H

#include "bytecode.h"
#include <string.h>

/* Shared language metadata; this header deliberately has no OS dependencies. */
typedef struct ZSharpSystemOperation {
    const char *name;
    const char *family;
    unsigned minimum_arguments;
    unsigned maximum_arguments;
    int property;
    ZSharpValueType result; /* Zero denotes a statement. */
} ZSharpSystemOperation;

static const ZSharpSystemOperation *zsharp_system_operation(const char *name) {
    static const ZSharpSystemOperation operations[] = {
        {"Window.minimize", "Window", 0, 0, 0, 0},
        {"Window.maximize", "Window", 0, 0, 0, 0},
        {"Window.toggleMaximize", "Window", 0, 0, 0, 0},
        {"Window.restore", "Window", 0, 0, 0, 0},
        {"Window.close", "Window", 0, 0, 0, 0},
        {"Window.isMaximized", "Window", 0, 0, 0, ZVALUE_STATUS},
        {"Window.isMinimized", "Window", 0, 0, 0, ZVALUE_STATUS},
        {"Window.isFocused", "Window", 0, 0, 0, ZVALUE_STATUS},
        {"CLI.args", "CLI", 0, 0, 0, ZVALUE_TEXT_ARRAY},
        {"CLI.cwd", "CLI", 0, 0, 0, ZVALUE_TEXT},
        {"CLI.error", "CLI", 1, 1, 0, 0},
        {"CLI.exit", "CLI", 1, 1, 0, 0},
        {"Path.absolute", "CLI", 1, 1, 0, ZVALUE_TEXT},
        {"Path.join", "CLI", 2, 2, 0, ZVALUE_TEXT},
        {"Path.parent", "CLI", 1, 1, 0, ZVALUE_TEXT},
        {"Path.name", "CLI", 1, 1, 0, ZVALUE_TEXT},
        {"Path.relative", "CLI", 2, 2, 0, ZVALUE_TEXT},
        {"Path.inside", "CLI", 2, 2, 0, ZVALUE_STATUS},
        {"FS.exists", "CLI", 1, 1, 0, ZVALUE_STATUS},
        {"FS.isLink", "CLI", 1, 1, 0, ZVALUE_STATUS},
        {"FS.readText", "CLI", 1, 1, 0, ZVALUE_TEXT},
        {"FS.makeDirectories", "CLI", 1, 1, 0, 0},
        {"FS.writeNew", "CLI", 2, 2, 0, 0},
        {"Speech.createVoice", "Speech", 2, 2, 0, 0},
        {"Speech.prepare", "Speech", 1, 1, 0, 0},
        {"Speech.speak", "Speech", 1, 2, 0, 0},
        {"Speech.isSpeaking", "Speech", 0, 0, 1, ZVALUE_STATUS},
        {"Microphone.getInput", "Microphone", 0, 0, 1, ZVALUE_TEXT},
        {"Microphone.listen", "Microphone", 1, 1, 0, ZVALUE_TEXT},
        {"Microphone.getInputDevice", "Microphone", 0, 0, 1, ZVALUE_TEXT},
        {"Microphone.setInputDevice", "Microphone", 0, 1, 0, 0},
        {"Microphone.record", "Microphone", 2, 2, 0, 0},
        {"Microphone.level", "Microphone", 0, 0, 1, ZVALUE_NUMBER},
        {"Speaker.getOutputDevice", "Speaker", 0, 0, 1, ZVALUE_TEXT},
        {"Speaker.setOutputDevice", "Speaker", 0, 1, 0, 0},
        {"Desktop.closeApp", "Desktop", 1, 1, 0, 0},
        {"Desktop.openApp", "Desktop", 1, 1, 0, 0},
        {"Desktop.minimizeApp", "Desktop", 1, 1, 0, 0},
        {"Desktop.maximizeApp", "Desktop", 1, 1, 0, 0},
        {"Desktop.scaleApp", "Desktop", 3, 3, 0, 0},
        {"Desktop.moveApp", "Desktop", 2, 2, 0, 0},
        {"Desktop.focusWindow", "Desktop", 1, 1, 0, 0},
        {"Desktop.typeText", "Desktop", 2, 2, 0, 0},
        {"Desktop.sendKeys", "Desktop", 1, 1, 0, 0}
    };
    size_t i;
    if (name == NULL) return NULL;
    for (i = 0; i < sizeof(operations) / sizeof(operations[0]); i++)
        if (strcmp(operations[i].name, name) == 0) return &operations[i];
    return NULL;
}

#endif
