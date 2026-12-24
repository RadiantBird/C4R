#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct C4RList C4RList;
typedef void (*C4RValueCopy)(void* destination, const void* source);
typedef void (*C4RValueDrop)(void* value);

C4RList* c4r_list_create(size_t element_size, C4RValueCopy copy_value, C4RValueDrop drop_value);
void c4r_list_retain(C4RList* list);
void c4r_list_release(C4RList* list);
void c4r_list_copy_handle(void* destination, const void* source);
void c4r_list_drop_handle(void* value);
void c4r_list_append_list(C4RList* destination, const C4RList* source);
void c4r_list_append_i64(C4RList* destination, int64_t value);
void c4r_list_append_u64(C4RList* destination, uint64_t value);
void c4r_list_append_f64(C4RList* destination, double value);
void c4r_list_append_bool(C4RList* destination, int value);
void c4r_list_append_codepoint(C4RList* destination, uint32_t value);
bool c4r_list_equal_bytes(const C4RList* left, const C4RList* right);
size_t c4r_list_size(const C4RList* list);
size_t c4r_list_capacity(const C4RList* list);
void c4r_list_push(C4RList* list, const void* value);
bool c4r_list_pop(C4RList* list, void* value);
bool c4r_list_remove(C4RList* list, size_t index);
void* c4r_list_at(C4RList* list, size_t index);
const void* c4r_list_at_const(const C4RList* list, size_t index);
void c4r_print_i64(int64_t value);
void c4r_print_u64(uint64_t value);
void c4r_print_f64(double value);
void c4r_print_bool(int value);
void c4r_print_codepoint(uint32_t value);
void c4r_print_unichar(const C4RList* value);
void c4r_print_bytes(const char* value, size_t length);
void c4r_print_codepoint_list(const C4RList* value);
void c4r_print_value(int kind, int64_t integer, double floating, void* pointer);
int64_t c4r_input_i64(int64_t minimum, int64_t maximum);
uint64_t c4r_input_u64(uint64_t maximum);
double c4r_input_f64(void);
C4RList* c4r_input_string(void);

#ifdef __cplusplus
}
#endif
