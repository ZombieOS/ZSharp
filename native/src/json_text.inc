/* JSON text primitives shared by the native and browser runtimes. */
static int json_valid_utf8(const char *source, size_t length) {
    size_t index = 0;
    while (index < length) {
        unsigned char first = (unsigned char)source[index++];
        unsigned char second;
        size_t continuation;
        if (first < 0x80) continue;
        if (first >= 0xc2 && first <= 0xdf) continuation = 1;
        else if (first >= 0xe0 && first <= 0xef) continuation = 2;
        else if (first >= 0xf0 && first <= 0xf4) continuation = 3;
        else return 0;
        if (continuation > length - index) return 0;
        second = (unsigned char)source[index];
        if ((first == 0xe0 && second < 0xa0) || (first == 0xed && second >= 0xa0) ||
            (first == 0xf0 && second < 0x90) || (first == 0xf4 && second >= 0x90))
            return 0;
        while (continuation--)
            if (((unsigned char)source[index++] & 0xc0u) != 0x80u) return 0;
    }
    return 1;
}

static int json_is_digit(char digit) {
    return digit >= '0' && digit <= '9';
}

enum {
    JSON_MAX_SIZE = 16 * 1024 * 1024,
    JSON_MAX_ARRAY_ITEMS = 65536,
    JSON_MAX_OBJECT_FIELDS = 4096,
    JSON_MAX_NUMBER_DIGITS = 65536,
    JSON_MAX_VALUES = 262144,
    JSON_MAX_KEY_WORK = 64 * 1024 * 1024
};

typedef struct JsonBudget {
    size_t values;
    size_t key_work;
    size_t number_bytes;
} JsonBudget;

static int json_take_budget(size_t *remaining, size_t count) {
    if (count > *remaining) return 0;
    *remaining -= count;
    return 1;
}

static int json_key_budget(JsonBudget *budget, const char *key,
                           size_t candidates) {
    size_t length = strlen(key) + 1;
    if (candidates > budget->key_work / length) return 0;
    return json_take_budget(&budget->key_work, candidates * length);
}

static char *json_parse_number_value(const char **cursor, JsonBudget *budget) {
    const char *start = *cursor;
    const char *end = start;
    const char *first_digit;
    const char *integer_end;
    const char *fraction = NULL;
    size_t integer_length, fraction_length = 0, exponent = 0;
    int negative = *end == '-';
    int exponent_negative = 0;
    char *raw, *result = NULL, *out;
    char ignored[1] = {0};
    if (negative) end++;
    first_digit = end;
    if (*end == '0') end++;
    else {
        if (!json_is_digit(*end)) return NULL;
        do { end++; } while (json_is_digit(*end));
    }
    integer_end = end;
    if (*end == '.') {
        fraction = ++end;
        if (!json_is_digit(*end)) return NULL;
        do { end++; } while (json_is_digit(*end));
        fraction_length = (size_t)(end - fraction);
    }
    if (*end == 'e' || *end == 'E') {
        end++;
        if (*end == '-' || *end == '+') exponent_negative = *end++ == '-';
        if (!json_is_digit(*end)) return NULL;
        do {
            if (exponent > JSON_MAX_NUMBER_DIGITS) return NULL;
            exponent = exponent * 10 + (size_t)(*end++ - '0');
        } while (json_is_digit(*end));
    }
    integer_length = (size_t)(integer_end - first_digit);
    if (integer_length + fraction_length > JSON_MAX_NUMBER_DIGITS ||
        exponent > JSON_MAX_NUMBER_DIGITS) return NULL;
    /* Z# arithmetic consumes ordinary decimal strings. Expand the exponent
       before exposing the number, without passing through a floating point value. */
    {
        ptrdiff_t point = (ptrdiff_t)integer_length +
                          (exponent_negative ? -(ptrdiff_t)exponent : (ptrdiff_t)exponent);
        size_t digits = integer_length + fraction_length;
        size_t leading = point <= 0 ? (size_t)-point : 0;
        size_t trailing = point > (ptrdiff_t)digits ? (size_t)point - digits : 0;
        size_t index;
        if (digits + leading + trailing > JSON_MAX_NUMBER_DIGITS ||
            !json_take_budget(&budget->number_bytes, digits + leading + trailing + 5))
            return NULL;
        raw = malloc(digits + leading + trailing + 5);
        if (!raw) return NULL;
        out = raw;
        if (negative) *out++ = '-';
        if (point <= 0) {
            *out++ = '0';
            *out++ = '.';
            memset(out, '0', leading);
            out += leading;
        }
        for (index = 0; index < digits; index++) {
            if (point > 0 && (size_t)point == index) *out++ = '.';
            *out++ = index < integer_length ? first_digit[index]
                                            : fraction[index - integer_length];
        }
        memset(out, '0', trailing);
        out[trailing] = '\0';
    }
    if (!zsharp_decimal_normalize(raw, &result, ignored, sizeof(ignored))) result = NULL;
    free(raw);
    if (!result) return NULL;
    *cursor = end;
    return result;
}

static const char *json_skip_space(const char *cursor) {
    while (*cursor == ' ' || *cursor == '\t' || *cursor == '\r' ||
           *cursor == '\n') cursor++;
    return cursor;
}

static int json_read_hex_quad(const char **cursor, const char *end,
                              uint32_t *value) {
    size_t index;
    if (end - *cursor < 4) return 0;
    *value = 0;
    for (index = 0; index < 4; index++) {
        unsigned char digit = (unsigned char)*(*cursor)++;
        if (digit >= '0' && digit <= '9') digit -= '0';
        else if (digit >= 'a' && digit <= 'f') digit -= 'a' - 10;
        else if (digit >= 'A' && digit <= 'F') digit -= 'A' - 10;
        else return 0;
        *value = (*value << 4) | digit;
    }
    return 1;
}

static char *json_write_utf8(char *output, uint32_t code) {
    if (code <= 0x7F) {
        *output++ = (char)code;
        return output;
    }
    if (code <= 0x7FF) {
        *output++ = (char)(0xC0 | (code >> 6));
    } else {
        if (code <= 0xFFFF) {
            *output++ = (char)(0xE0 | (code >> 12));
        } else {
            *output++ = (char)(0xF0 | (code >> 18));
            *output++ = (char)(0x80 | ((code >> 12) & 0x3F));
        }
        *output++ = (char)(0x80 | ((code >> 6) & 0x3F));
    }
    *output++ = (char)(0x80 | (code & 0x3F));
    return output;
}

static char *json_parse_text_value(const char **cursor) {
    const char *start;
    const char *scan;
    char *result;
    char *write;
    if (**cursor != '"') return NULL;
    scan = start = ++*cursor;
    while (*scan != '\0' && *scan != '"') {
        if (*scan == '\\' && scan[1] != '\0') scan++;
        scan++;
    }
    if (*scan != '"') return NULL;
    result = (char *)malloc((size_t)(scan - start) + 1);
    if (result == NULL) return NULL;
    write = result;
    while (start < scan) {
        unsigned char byte = (unsigned char)*start++;
        if (byte < 0x20) goto invalid;
        if (byte != '\\') {
            *write++ = (char)byte;
            continue;
        }
        if (start == scan) goto invalid;
        switch (*start++) {
            case '"': *write++ = '"'; break;
            case '\\': *write++ = '\\'; break;
            case '/': *write++ = '/'; break;
            case 'b': *write++ = '\b'; break;
            case 'f': *write++ = '\f'; break;
            case 'n': *write++ = '\n'; break;
            case 'r': *write++ = '\r'; break;
            case 't': *write++ = '\t'; break;
            case 'u': {
                uint32_t code;
                if (!json_read_hex_quad(&start, scan, &code) || code == 0)
                    goto invalid;
                if (code >= 0xD800 && code <= 0xDBFF) {
                    uint32_t low;
                    if (scan - start < 2 || start[0] != '\\' || start[1] != 'u')
                        goto invalid;
                    start += 2;
                    if (!json_read_hex_quad(&start, scan, &low) ||
                        low < 0xDC00 || low > 0xDFFF) goto invalid;
                    code = 0x10000 + ((code - 0xD800) << 10) + low - 0xDC00;
                } else if (code >= 0xDC00 && code <= 0xDFFF) goto invalid;
                write = json_write_utf8(write, code);
                break;
            }
            default: goto invalid;
        }
    }
    *write = '\0';
    *cursor = scan + 1;
    return result;

invalid:
    free(result);
    return NULL;
}

typedef struct JsonOutput {
    char *text;
    size_t length;
    size_t capacity;
} JsonOutput;

static int json_output_add(JsonOutput *output, const char *text, size_t size) {
    size_t need;
    if (size > JSON_MAX_SIZE - output->length) return 0;
    need = output->length + size + 1;
    if (need > output->capacity) {
        size_t capacity = output->capacity ? output->capacity : 64;
        char *resized;
        while (capacity < need) capacity *= 2;
        if (capacity > JSON_MAX_SIZE + 1u) capacity = JSON_MAX_SIZE + 1u;
        resized = realloc(output->text, capacity);
        if (!resized) return 0;
        output->text = resized;
        output->capacity = capacity;
    }
    memcpy(output->text + output->length, text, size);
    output->length += size;
    output->text[output->length] = '\0';
    return 1;
}

static int json_output_string(JsonOutput *output, const char *text) {
    const char *start = text, *cursor = text;
    if (!json_valid_utf8(text, strlen(text)) || !json_output_add(output, "\"", 1)) return 0;
    while (*cursor) {
        unsigned char byte = (unsigned char)*cursor;
        if (byte < 0x20 || byte == '"' || byte == '\\') {
            char escape[7] = {'\\', (char)byte, 0};
            if (byte < 0x20) snprintf(escape, sizeof(escape), "\\u%04x", (unsigned)byte);
            if (!json_output_add(output, start, (size_t)(cursor - start)) ||
                !json_output_add(output, escape, strlen(escape))) return 0;
            start = cursor + 1;
        }
        cursor++;
    }
    return json_output_add(output, start, (size_t)(cursor - start)) &&
           json_output_add(output, "\"", 1);
}
