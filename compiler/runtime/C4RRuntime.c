#include "C4RRuntime.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <math.h>

struct C4RList {
    size_t references;
    size_t size;
    size_t capacity;
    size_t element_size;
    unsigned char* elements;
    C4RValueCopy copy_value;
    C4RValueDrop drop_value;
};

static void c4r_list_fail(void) {
    abort();
}

static unsigned char* c4r_list_element(C4RList* list, size_t index) {
    return list->elements + index * list->element_size;
}

static const unsigned char* c4r_list_const_element(const C4RList* list, size_t index) {
    return list->elements + index * list->element_size;
}

static size_t c4r_list_next_capacity(size_t current, size_t required) {
    size_t capacity = current;
    if (capacity == 0) {
        capacity = 4;
    }
    while (capacity < required) {
        if (capacity > SIZE_MAX / 2) {
            capacity = required;
            break;
        }
        capacity *= 2;
    }
    return capacity;
}

static void c4r_list_reserve(C4RList* list, size_t required) {
    if (required <= list->capacity) {
        return;
    }
    size_t capacity = c4r_list_next_capacity(list->capacity, required);
    if (list->element_size != 0 && capacity > SIZE_MAX / list->element_size) {
        c4r_list_fail();
    }
    void* allocation = realloc(list->elements, capacity * list->element_size);
    if (allocation == NULL) {
        c4r_list_fail();
    }
    list->elements = allocation;
    list->capacity = capacity;
}

C4RList* c4r_list_create(size_t element_size, C4RValueCopy copy_value, C4RValueDrop drop_value) {
    if (element_size == 0) {
        c4r_list_fail();
    }
    C4RList* list = malloc(sizeof(*list));
    if (list == NULL) {
        c4r_list_fail();
    }
    list->references = 1;
    list->size = 0;
    list->capacity = 0;
    list->element_size = element_size;
    list->elements = NULL;
    list->copy_value = copy_value;
    list->drop_value = drop_value;
    return list;
}

void c4r_list_retain(C4RList* list) {
    if (list == NULL) {
        return;
    }
    if (list->references == SIZE_MAX) {
        c4r_list_fail();
    }
    ++list->references;
}

void c4r_list_release(C4RList* list) {
    if (list == NULL) {
        return;
    }
    if (list->references == 0) {
        c4r_list_fail();
    }
    --list->references;
    if (list->references != 0) {
        return;
    }
    if (list->drop_value != NULL) {
        for (size_t index = 0; index < list->size; ++index) {
            list->drop_value(c4r_list_element(list, index));
        }
    }
    free(list->elements);
    free(list);
}

void c4r_list_copy_handle(void* destination, const void* source) {
    C4RList* list = *(C4RList* const*)source;
    c4r_list_retain(list);
    *(C4RList**)destination = list;
}

void c4r_list_drop_handle(void* value) {
    C4RList* list = *(C4RList**)value;
    c4r_list_release(list);
}

void c4r_list_append_codepoint(C4RList* destination, uint32_t value) {
    if (destination == NULL || destination->element_size != sizeof(C4RList*) ||
        destination->copy_value != c4r_list_copy_handle) {
        c4r_list_fail();
    }
    C4RList* character = c4r_list_create(sizeof(unsigned char), NULL, NULL);
    unsigned char bytes[4];
    size_t count = 0;
    if (value <= 0x7F) {
        bytes[0] = (unsigned char)value;
        count = 1;
    }
    else if (value <= 0x7FF) {
        bytes[0] = (unsigned char)(0xC0 | (value >> 6));
        bytes[1] = (unsigned char)(0x80 | (value & 0x3F));
        count = 2;
    }
    else if (value <= 0xFFFF && !(value >= 0xD800 && value <= 0xDFFF)) {
        bytes[0] = (unsigned char)(0xE0 | (value >> 12));
        bytes[1] = (unsigned char)(0x80 | ((value >> 6) & 0x3F));
        bytes[2] = (unsigned char)(0x80 | (value & 0x3F));
        count = 3;
    }
    else if (value <= 0x10FFFF) {
        bytes[0] = (unsigned char)(0xF0 | (value >> 18));
        bytes[1] = (unsigned char)(0x80 | ((value >> 12) & 0x3F));
        bytes[2] = (unsigned char)(0x80 | ((value >> 6) & 0x3F));
        bytes[3] = (unsigned char)(0x80 | (value & 0x3F));
        count = 4;
    }
    else {
        c4r_list_release(character);
        c4r_list_fail();
    }
    for (size_t index = 0; index < count; ++index) {
        c4r_list_push(character, &bytes[index]);
    }
    c4r_list_push(destination, &character);
    c4r_list_release(character);
}

void c4r_list_append_list(C4RList* destination, const C4RList* source) {
    if (destination == NULL || source == NULL || destination->element_size != source->element_size) {
        c4r_list_fail();
    }
    for (size_t index = 0; index < source->size; ++index) {
        c4r_list_push(destination, c4r_list_const_element(source, index));
    }
}

bool c4r_list_equal_bytes(const C4RList* left, const C4RList* right) {
    if (left == NULL || right == NULL || left->element_size != sizeof(unsigned char) ||
        right->element_size != sizeof(unsigned char) || left->size != right->size) {
        return false;
    }
    for (size_t index = 0; index < left->size; ++index) {
        if (*c4r_list_const_element(left, index) != *c4r_list_const_element(right, index)) {
            return false;
        }
    }
    return true;
}

static void c4r_list_append_ascii(C4RList* destination, const char* text) {
    if (destination == NULL || destination->element_size != sizeof(uint32_t)) {
        c4r_list_fail();
    }
    while (*text != '\0') {
        c4r_list_append_codepoint(destination, (unsigned char)*text);
        ++text;
    }
}

void c4r_list_append_i64(C4RList* destination, int64_t value) {
    char buffer[64];
    snprintf(buffer, sizeof(buffer), "%lld", (long long)value);
    c4r_list_append_ascii(destination, buffer);
}

void c4r_list_append_u64(C4RList* destination, uint64_t value) {
    char buffer[64];
    snprintf(buffer, sizeof(buffer), "%llu", (unsigned long long)value);
    c4r_list_append_ascii(destination, buffer);
}

void c4r_list_append_f64(C4RList* destination, double value) {
    char buffer[128];
    snprintf(buffer, sizeof(buffer), "%.17g", value);
    c4r_list_append_ascii(destination, buffer);
}

void c4r_list_append_bool(C4RList* destination, int value) {
    if (value != 0) { c4r_list_append_ascii(destination, "true"); }
    else { c4r_list_append_ascii(destination, "false"); }
}

size_t c4r_list_size(const C4RList* list) {
    if (list == NULL) {
        return 0;
    }
    return list->size;
}

size_t c4r_list_capacity(const C4RList* list) {
    if (list == NULL) {
        return 0;
    }
    return list->capacity;
}

void c4r_list_push(C4RList* list, const void* value) {
    if (list == NULL || value == NULL || list->size == SIZE_MAX) {
        c4r_list_fail();
    }
    void* temporary = malloc(list->element_size);
    if (temporary == NULL) {
        c4r_list_fail();
    }
    if (list->copy_value != NULL) {
        list->copy_value(temporary, value);
    }
    else {
        memcpy(temporary, value, list->element_size);
    }
    c4r_list_reserve(list, list->size + 1);
    memcpy(c4r_list_element(list, list->size), temporary, list->element_size);
    free(temporary);
    ++list->size;
}

bool c4r_list_pop(C4RList* list, void* value) {
    if (list == NULL || list->size == 0 || value == NULL) {
        return 0;
    }
    size_t index = list->size - 1;
    unsigned char* element = c4r_list_element(list, index);
    memcpy(value, element, list->element_size);
    --list->size;
    return 1;
}

bool c4r_list_remove(C4RList* list, size_t index) {
    if (list == NULL || index >= list->size) {
        return 0;
    }
    unsigned char* element = c4r_list_element(list, index);
    if (list->drop_value != NULL) {
        list->drop_value(element);
    }
    size_t trailing = list->size - index - 1;
    if (trailing != 0) {
        memmove(element, c4r_list_element(list, index + 1), trailing * list->element_size);
    }
    --list->size;
    return 1;
}

void* c4r_list_at(C4RList* list, size_t index) {
    if (list == NULL || index >= list->size) {
        return NULL;
    }
    return c4r_list_element(list, index);
}

const void* c4r_list_at_const(const C4RList* list, size_t index) {
    if (list == NULL || index >= list->size) {
        return NULL;
    }
    return c4r_list_const_element(list, index);
}

void c4r_print_i64(int64_t value) {
    printf("%lld", (long long)value);
}

void c4r_print_bytes(const char* value, size_t length) {
    if (value != NULL && length != 0) {
        fwrite(value, 1, length, stdout);
    }
}

void c4r_print_u64(uint64_t value) {
    printf("%llu", (unsigned long long)value);
}

void c4r_print_f64(double value) {
    printf("%.17g", value);
}

void c4r_print_bool(int value) {
    if (value != 0) {
        fputs("true", stdout);
    }
    else {
        fputs("false", stdout);
    }
}

void c4r_print_codepoint(uint32_t value) {
    if (value <= 0x7F) {
        putchar((int)value);
    }
    else if (value <= 0x7FF) {
        putchar((int)(0xC0 | (value >> 6)));
        putchar((int)(0x80 | (value & 0x3F)));
    }
    else if (value <= 0xFFFF && !(value >= 0xD800 && value <= 0xDFFF)) {
        putchar((int)(0xE0 | (value >> 12)));
        putchar((int)(0x80 | ((value >> 6) & 0x3F)));
        putchar((int)(0x80 | (value & 0x3F)));
    }
    else if (value <= 0x10FFFF) {
        putchar((int)(0xF0 | (value >> 18)));
        putchar((int)(0x80 | ((value >> 12) & 0x3F)));
        putchar((int)(0x80 | ((value >> 6) & 0x3F)));
        putchar((int)(0x80 | (value & 0x3F)));
    }
    else {
        putchar('?');
    }
}

void c4r_print_codepoint_list(const C4RList* value) {
    if (value == NULL || value->element_size != sizeof(C4RList*)) {
        return;
    }
    for (size_t index = 0; index < value->size; ++index) {
        C4RList* character = NULL;
        memcpy(&character, c4r_list_const_element(value, index), sizeof(character));
        c4r_print_unichar(character);
    }
}

void c4r_print_unichar(const C4RList* value) {
    if (value == NULL || value->element_size != sizeof(unsigned char)) {
        return;
    }
    for (size_t index = 0; index < value->size; ++index) {
        unsigned char byte = *c4r_list_const_element(value, index);
        putchar((int)byte);
    }
}

void c4r_print_value(int kind, int64_t integer, double floating, void* pointer) {
    if (kind == 1) { c4r_print_i64(integer); }
    else if (kind == 2) { c4r_print_u64((uint64_t)integer); }
    else if (kind == 3) { c4r_print_f64(floating); }
    else if (kind == 4) { c4r_print_bool((int)integer); }
    else if (kind == 5) { putchar((unsigned char)integer); }
    else if (kind == 6) { c4r_print_unichar((const C4RList*)pointer); }
    else if (kind == 7) { c4r_print_codepoint_list((const C4RList*)pointer); }
    else if (kind == 8) { c4r_print_codepoint((uint32_t)integer); }
}

static int c4r_input_read_line(char* buffer, size_t capacity) {
    if (fgets(buffer, (int)capacity, stdin) == NULL) {
        return 0;
    }
    size_t length = strlen(buffer);
    if (length != 0 && buffer[length - 1] != '\n') {
        int character = 0;
        while ((character = getchar()) != '\n' && character != EOF) {
        }
    }
    return 1;
}

static char* c4r_input_trim(char* value) {
    while (isspace((unsigned char)*value)) {
        ++value;
    }
    char* end = value + strlen(value);
    while (end > value && isspace((unsigned char)end[-1])) {
        --end;
    }
    *end = '\0';
    return value;
}

int64_t c4r_input_i64(int64_t minimum, int64_t maximum) {
    char buffer[4096];
    if (!c4r_input_read_line(buffer, sizeof(buffer))) {
        return 0;
    }
    char* text = c4r_input_trim(buffer);
    errno = 0;
    char* end = NULL;
    long long value = strtoll(text, &end, 10);
    if (text == end || *end != '\0' || errno == ERANGE || value < minimum || value > maximum) {
        return 0;
    }
    return (int64_t)value;
}

uint64_t c4r_input_u64(uint64_t maximum) {
    char buffer[4096];
    if (!c4r_input_read_line(buffer, sizeof(buffer))) {
        return 0;
    }
    char* text = c4r_input_trim(buffer);
    if (*text == '-') {
        return 0;
    }
    errno = 0;
    char* end = NULL;
    unsigned long long value = strtoull(text, &end, 10);
    if (text == end || *end != '\0' || errno == ERANGE || value > maximum) {
        return 0;
    }
    return (uint64_t)value;
}

double c4r_input_f64(void) {
    char buffer[4096];
    if (!c4r_input_read_line(buffer, sizeof(buffer))) {
        return 0;
    }
    char* text = c4r_input_trim(buffer);
    errno = 0;
    char* end = NULL;
    double value = strtod(text, &end);
    if (text == end || *end != '\0' || errno == ERANGE || !isfinite(value)) {
        return 0;
    }
    return value;
}

static uint32_t c4r_utf8_next(const unsigned char* bytes, size_t length, size_t* position) {
    unsigned char first = bytes[*position];
    size_t count = 0;
    uint32_t value = 0;
    if (first < 0x80) {
        ++*position;
        return first;
    }
    if (first >= 0xC2 && first <= 0xDF) {
        count = 2;
        value = first & 0x1F;
    }
    else if (first >= 0xE0 && first <= 0xEF) {
        count = 3;
        value = first & 0x0F;
    }
    else if (first >= 0xF0 && first <= 0xF4) {
        count = 4;
        value = first & 0x07;
    }
    else {
        ++*position;
        return 0xFFFD;
    }
    if (*position + count > length) {
        ++*position;
        return 0xFFFD;
    }
    for (size_t i = 1; i < count; ++i) {
        unsigned char next = bytes[*position + i];
        if ((next & 0xC0) != 0x80) {
            ++*position;
            return 0xFFFD;
        }
        value = (value << 6) | (next & 0x3F);
    }
    if ((count == 3 && value < 0x800) || (count == 4 && value < 0x10000) ||
        (value >= 0xD800 && value <= 0xDFFF) || value > 0x10FFFF) {
        ++*position;
        return 0xFFFD;
    }
    *position += count;
    return value;
}

C4RList* c4r_input_string(void) {
    char buffer[4096];
    if (!c4r_input_read_line(buffer, sizeof(buffer))) {
        return c4r_list_create(sizeof(C4RList*), c4r_list_copy_handle, c4r_list_drop_handle);
    }
    size_t length = strlen(buffer);
    while (length != 0 && (buffer[length - 1] == '\n' || buffer[length - 1] == '\r')) {
        --length;
    }
    C4RList* result = c4r_list_create(sizeof(C4RList*), c4r_list_copy_handle, c4r_list_drop_handle);
    size_t position = 0;
    while (position < length) {
        uint32_t codepoint = c4r_utf8_next((const unsigned char*)buffer, length, &position);
        c4r_list_append_codepoint(result, codepoint);
    }
    return result;
}
