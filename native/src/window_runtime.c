#include "window_runtime.h"
#include "window_layout.h"

#include "paint.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int zsharp_window_draggable(const ZSharpWindow *window, const ZSharpUIElement *element) {
    /* Keep interactive children usable over a draggable background. An
     * explicit value on the nearest element wins, including draggable: dead. */
    if (!window || !element) return 0;
    size_t limit = window->element_count + 1;
    while (element->type != ZUI_DESIGN) {
        for (size_t i = 0; i < element->property_count; i++) {
            const ZSharpUIProperty *p = &element->properties[i];
            if (!strcmp(p->name, "draggable")) return p->status_value != 0;
        }
        if (element->type == ZUI_BUTTON || element->type == ZUI_TEXT_INPUT ||
            element->type == ZUI_DROPDOWN) return 0;
        size_t parent = zsharp_window_parent(element);
        if (!parent || parent >= limit) return 0;
        element = &window->elements[parent - 1];
        limit = parent;
    }
    return 0;
}

static const char *source_stem(const char *source, size_t *length) {
    const char *name = source == NULL ? "" : source;
    const char *cursor;
    const char *dot;
    for (cursor = name; *cursor != '\0'; cursor++) {
        if (*cursor == '/' || *cursor == '\\') name = cursor + 1;
    }
    dot = strrchr(name, '.');
    *length = dot == NULL ? strlen(name) : (size_t)(dot - name);
    return name;
}

static int input_field(const char *name, ZSharpWindowInputField *field) {
    if (strcmp(name, "contents") == 0 || strcmp(name, "selected") == 0)
        *field = ZWINDOW_INPUT_CONTENTS;
    else if (strcmp(name, "totalcharacters") == 0)
        *field = ZWINDOW_INPUT_TOTAL_CHARACTERS;
    else if (strcmp(name, "currentcolumn") == 0)
        *field = ZWINDOW_INPUT_CURRENT_COLUMN;
    else if (strcmp(name, "totallines") == 0)
        *field = ZWINDOW_INPUT_TOTAL_LINES;
    else if (strcmp(name, "currentline") == 0)
        *field = ZWINDOW_INPUT_CURRENT_LINE;
    else
        return 0;
    return 1;
}

int zsharp_window_model_resolve_input(
    ZSharpProgram *program, const char *path, ZSharpUIElement **element_output,
    ZSharpWindowInputField *field_output, char *error, size_t error_size) {
    char *copy;
    char *parts[3] = {0};
    size_t count = 1;
    char *cursor;
    const char *element_name;
    ZSharpWindowInputField field;
    size_t index;
    if (program == NULL || path == NULL) {
        snprintf(error, error_size, "text input property target is missing");
        return 0;
    }
    copy = zsharp_copy_text(path, strlen(path));
    if (copy == NULL) {
        snprintf(error, error_size, "out of memory");
        return 0;
    }
    parts[0] = copy;
    for (cursor = copy; *cursor != '\0'; cursor++) {
        if (*cursor == '.') {
            *cursor = '\0';
            if (count == 3 || cursor[1] == '\0') {
                snprintf(error, error_size,
                         "text input reads use Input.property or "
                         "File.Input.property");
                free(copy);
                return 0;
            }
            parts[count++] = cursor + 1;
        }
    }
    if ((count != 2 && count != 3) ||
        !input_field(parts[count - 1], &field)) {
        snprintf(error, error_size,
                 "text input reads use Input.contents, "
                 "Input.totalcharacters, Input.currentcolumn, "
                 "Input.totallines, or Input.currentline");
        free(copy);
        return 0;
    }
    if (count == 3) {
        size_t stem_length;
        const char *stem = source_stem(program->source_name, &stem_length);
        if (strlen(parts[0]) != stem_length ||
            memcmp(parts[0], stem, stem_length) != 0) {
            snprintf(error, error_size,
                     "active window file is '%.*s', not '%s'",
                     (int)stem_length, stem, parts[0]);
            free(copy);
            return 0;
        }
    }
    element_name = parts[count - 2];
    for (index = 0; index < program->window.element_count; index++) {
        ZSharpUIElement *element = &program->window.elements[index];
        if (strcmp(element->name, element_name) != 0) continue;
        if (element->type != ZUI_TEXT_INPUT &&
            element->type != ZUI_DROPDOWN) {
            snprintf(error, error_size,
                     "UI element '%s' is not a textInput or dropdown",
                     element_name);
            free(copy);
            return 0;
        }
        if (element->type == ZUI_DROPDOWN) {
            if (strcmp(parts[count - 1], "selected") != 0) {
                snprintf(error, error_size,
                         "dropdown reads use Dropdown.selected");
                free(copy);
                return 0;
            }
            *element_output = element;
            *field_output = ZWINDOW_INPUT_CONTENTS;
            free(copy);
            return 1;
        }
        if (field != ZWINDOW_INPUT_CONTENTS) {
            ZSharpUIProperty *type = NULL;
            size_t property_index;
            for (property_index = 0;
                 property_index < element->property_count; property_index++) {
                if (strcmp(element->properties[property_index].name,
                           "type") == 0) {
                    type = &element->properties[property_index];
                    break;
                }
            }
            if (type == NULL || type->text_value == NULL ||
                strcmp(type->text_value, "text") != 0) {
                snprintf(error, error_size,
                         "%s is only available on text textInputs",
                         parts[count - 1]);
                free(copy);
                return 0;
            }
        }
        *element_output = element;
        *field_output = field;
        free(copy);
        return 1;
    }
    snprintf(error, error_size, "active window has no textInput named '%s'",
             element_name);
    free(copy);
    return 0;
}

static size_t utf8_width(unsigned char first) {
    if ((first & 0x80u) == 0) return 1;
    if ((first & 0xe0u) == 0xc0u) return 2;
    if ((first & 0xf0u) == 0xe0u) return 3;
    if ((first & 0xf8u) == 0xf0u) return 4;
    return 1;
}

size_t zsharp_window_utf8_byte_offset(const char *text,
                                      size_t character_offset) {
    size_t byte = 0;
    size_t character = 0;
    size_t length = text == NULL ? 0 : strlen(text);
    while (byte < length && character < character_offset) {
        size_t width = utf8_width((unsigned char)text[byte]);
        if (width > length - byte) width = 1;
        byte += width;
        character++;
    }
    return byte;
}

void zsharp_window_text_metrics(const char *text, size_t cursor_byte_offset,
                                size_t *total_characters,
                                size_t *total_lines, size_t *current_line,
                                size_t *current_column) {
    size_t byte = 0;
    size_t length = text == NULL ? 0 : strlen(text);
    size_t characters = 0;
    size_t lines = 1;
    size_t line = 1;
    size_t column = 1;
    if (cursor_byte_offset > length) cursor_byte_offset = length;
    while (byte < length) {
        size_t width = utf8_width((unsigned char)text[byte]);
        int before_cursor = byte < cursor_byte_offset;
        if (text[byte] == '\r' && byte + 1 < length && text[byte + 1] == '\n')
            width = 2;
        else if (width > length - byte)
            width = 1;
        characters++;
        if (text[byte] == '\r' || text[byte] == '\n') {
            lines++;
            if (before_cursor) {
                line++;
                column = 1;
            }
        } else if (before_cursor) {
            column++;
        }
        byte += width;
    }
    *total_characters = characters;
    *total_lines = lines;
    *current_line = line;
    *current_column = column;
}

char *zsharp_window_copy_size(size_t value) {
    char buffer[32];
    snprintf(buffer, sizeof(buffer), "%zu", value);
    return zsharp_copy_text(buffer, strlen(buffer));
}

static ZSharpUIPropertyType expected_property_type(
    ZSharpUIElementType element, const char *name) {
    int measurement = strcmp(name, "width") == 0 ||
        strcmp(name, "height") == 0 || strcmp(name, "locationX") == 0 ||
        strcmp(name, "locationY") == 0;
    if (measurement) return ZUI_PROPERTY_MEASUREMENT;
    if (element != ZUI_DESIGN &&
        (strcmp(name, "anchorX") == 0 || strcmp(name, "anchorY") == 0))
        return ZUI_PROPERTY_IDENTIFIER;
    if (element == ZUI_DESIGN) {
        if (strcmp(name, "title") == 0 || strcmp(name, "icon") == 0)
            return ZUI_PROPERTY_TEXT;
        if (strcmp(name, "scalable") == 0) return ZUI_PROPERTY_STATUS;
        if (strcmp(name, "background") == 0) return ZUI_PROPERTY_COLOR;
    } else if (element == ZUI_CONTAINER) {
        if (strcmp(name, "background") == 0) return ZUI_PROPERTY_COLOR;
        if (strcmp(name, "visible") == 0) return ZUI_PROPERTY_STATUS;
        if (strcmp(name, "scrollTop") == 0 || strcmp(name, "scrollLeft") == 0)
            return ZUI_PROPERTY_MEASUREMENT;
        if (strcmp(name, "scrollTo") == 0) return ZUI_PROPERTY_IDENTIFIER;
    } else if (element == ZUI_TEXT) {
        if (strcmp(name, "content") == 0) return ZUI_PROPERTY_TEXT;
        if (strcmp(name, "color") == 0) return ZUI_PROPERTY_COLOR;
        if (strcmp(name, "textAlign") == 0)
            return ZUI_PROPERTY_IDENTIFIER;
    } else if (element == ZUI_BUTTON) {
        if (strcmp(name, "text") == 0) return ZUI_PROPERTY_TEXT;
        if (strcmp(name, "textColor") == 0 ||
            strcmp(name, "buttonColor") == 0) return ZUI_PROPERTY_COLOR;
    } else if (element == ZUI_IMAGE) {
        if (strcmp(name, "file") == 0) return ZUI_PROPERTY_TEXT;
    } else if (element == ZUI_TEXT_INPUT) {
        if (strcmp(name, "display") == 0 || strcmp(name, "contents") == 0)
            return ZUI_PROPERTY_TEXT;
        if (strcmp(name, "focus") == 0) return ZUI_PROPERTY_STATUS;
        if (strcmp(name, "textAlign") == 0) return ZUI_PROPERTY_IDENTIFIER;
    } else if (element == ZUI_DROPDOWN) {
        if (strcmp(name, "selected") == 0) return ZUI_PROPERTY_TEXT;
        if (strcmp(name, "textColor") == 0 ||
            strcmp(name, "dropdownColor") == 0) return ZUI_PROPERTY_COLOR;
    }
    return 0;
}

static const char *type_name(ZSharpUIPropertyType type) {
    switch (type) {
        case ZUI_PROPERTY_TEXT: return "quoted text";
        case ZUI_PROPERTY_STATUS: return "alive or dead";
        case ZUI_PROPERTY_COLOR: return "a color or gradient";
        case ZUI_PROPERTY_MEASUREMENT: return "a measurement";
        case ZUI_PROPERTY_IDENTIFIER: return "an option name";
        default: return "a compatible value";
    }
}

int zsharp_window_model_set_tracked(ZSharpProgram *program, const char *path,
                                    ZSharpWindowValueType value_type,
                                    const char *text_value, ZSharpUIUnit unit,
                                    ZSharpUIElement **element_output,
                                    ZSharpUIProperty **property_output,
                                    int *changed, char *error, size_t error_size) {
    char *copy;
    char *parts[3] = {0};
    size_t count = 1;
    char *cursor;
    const char *element_name;
    const char *property_name;
    ZSharpUIElement *element = NULL;
    ZSharpUIProperty *property = NULL;
    ZSharpUIPropertyType expected;
    size_t index;
    char *replacement;
    if (program == NULL || path == NULL) {
        snprintf(error, error_size, "window property target is missing");
        return 0;
    }
    copy = zsharp_copy_text(path, strlen(path));
    if (copy == NULL) {
        snprintf(error, error_size, "out of memory");
        return 0;
    }
    parts[0] = copy;
    for (cursor = copy; *cursor != '\0'; cursor++) {
        if (*cursor == '.') {
            *cursor = '\0';
            if (count == 3 || cursor[1] == '\0') {
                free(copy);
                snprintf(error, error_size,
                         "window property paths use Element.property or "
                         "File.Element.property");
                return 0;
            }
            parts[count++] = cursor + 1;
        }
    }
    if (count != 2 && count != 3) {
        free(copy);
        snprintf(error, error_size,
                 "window property paths use Element.property or "
                 "File.Element.property");
        return 0;
    }
    if (count == 3) {
        size_t stem_length;
        const char *stem = source_stem(program->source_name, &stem_length);
        if (strlen(parts[0]) != stem_length ||
            memcmp(parts[0], stem, stem_length) != 0) {
            snprintf(error, error_size,
                     "active window file is '%.*s', not '%s'",
                     (int)stem_length, stem, parts[0]);
            free(copy);
            return 0;
        }
    }
    element_name = parts[count - 2];
    property_name = parts[count - 1];
    for (index = 0; index < program->window.element_count; index++) {
        if (strcmp(program->window.elements[index].name, element_name) == 0) {
            element = &program->window.elements[index];
            break;
        }
    }
    if (element == NULL) {
        snprintf(error, error_size,
                 "active window has no element named '%s'", element_name);
        free(copy);
        return 0;
    }
    expected = expected_property_type(element->type, property_name);
    if (expected == 0) {
        snprintf(error, error_size, "UI element '%s' has no mutable '%s' field",
                 element_name, property_name);
        free(copy);
        return 0;
    }
    if ((int)expected != (int)value_type) {
        snprintf(error, error_size, "%s.%s requires %s", element_name,
                 property_name, type_name(expected));
        free(copy);
        return 0;
    }
    if (element->type == ZUI_DROPDOWN &&
        strcmp(property_name, "selected") == 0) {
        ZSharpUIProperty *options = NULL;
        int found = 0;
        size_t option_index;
        for (option_index = 0; option_index < element->property_count;
             option_index++)
            if (strcmp(element->properties[option_index].name, "options") == 0)
                options = &element->properties[option_index];
        for (option_index = 0; options != NULL &&
             option_index < options->item_count; option_index++)
            if (strcmp(options->items[option_index], text_value) == 0)
                found = 1;
        if (!found) {
            snprintf(error, error_size,
                     "dropdown '%s' has no option named '%s'",
                     element_name, text_value == NULL ? "" : text_value);
            free(copy);
            return 0;
        }
    }
    if (expected == ZUI_PROPERTY_COLOR) {
        ZSharpPaint paint;
        memset(&paint, 0, sizeof(paint));
        if (!zsharp_paint_parse(text_value, &paint, error, error_size)) {
            free(copy);
            return 0;
        }
        if (paint.kind != ZSHARP_PAINT_SOLID &&
            !((element->type == ZUI_DESIGN || element->type == ZUI_CONTAINER) &&
              strcmp(property_name, "background") == 0)) {
            zsharp_paint_free(&paint);
            snprintf(error, error_size,
                     "gradients are supported by design and container backgrounds");
            free(copy);
            return 0;
        }
        zsharp_paint_free(&paint);
    }
    if (expected == ZUI_PROPERTY_MEASUREMENT &&
        (strcmp(property_name, "width") == 0 ||
         strcmp(property_name, "height") == 0) &&
        strtod(text_value, NULL) <= 0.0) {
        snprintf(error, error_size,
                 "UI width and height must be greater than zero");
        free(copy);
        return 0;
    }
    for (index = 0; index < element->property_count; index++) {
        if (strcmp(element->properties[index].name, property_name) == 0) {
            property = &element->properties[index];
            break;
        }
    }
    if (changed != NULL) {
        *changed = property == NULL || property->text_value == NULL ||
            property->unit != unit ||
            strcmp(property->text_value, text_value == NULL ? "" : text_value) != 0;
        if (!*changed) {
            if (element_output != NULL) *element_output = element;
            if (property_output != NULL) *property_output = property;
            free(copy);
            return 1;
        }
    }
    if (property == NULL) {
        property = zsharp_ui_element_add_property(element);
        if (property == NULL) {
            snprintf(error, error_size, "out of memory");
            free(copy);
            return 0;
        }
        property->name = zsharp_copy_text(property_name, strlen(property_name));
        if (property->name == NULL) {
            snprintf(error, error_size, "out of memory");
            free(copy);
            return 0;
        }
        property->type = expected;
    }
    replacement = zsharp_copy_text(text_value == NULL ? "" : text_value,
                                   strlen(text_value == NULL ? "" : text_value));
    if (replacement == NULL) {
        snprintf(error, error_size, "out of memory");
        free(copy);
        return 0;
    }
    free(property->text_value);
    property->text_value = replacement;
    property->unit = unit;
    if (expected == ZUI_PROPERTY_STATUS)
        property->status_value = strcmp(replacement, "alive") == 0;
    if (element_output != NULL) *element_output = element;
    if (property_output != NULL) *property_output = property;
    free(copy);
    return 1;
}

int zsharp_window_model_set(ZSharpProgram *program, const char *path,
                            ZSharpWindowValueType value_type,
                            const char *text_value, ZSharpUIUnit unit,
                            ZSharpUIElement **element_output,
                            ZSharpUIProperty **property_output,
                            char *error, size_t error_size) {
    return zsharp_window_model_set_tracked(program, path, value_type, text_value,
        unit, element_output, property_output, NULL, error, error_size);
}
