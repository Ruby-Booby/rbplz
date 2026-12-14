#include "rbplz_core.h"

#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#include <sddl.h>
#else
#include <errno.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>
#endif

typedef enum ValueKind { V_UNINITIALIZED, V_NONE, V_BOOLEAN, V_INTEGER, V_DECIMAL, V_STRING, V_ARRAY, V_RANGE, V_FUNCTION } ValueKind;
typedef struct Object { int references; } Object;
typedef struct TextObject { Object base; char *text; } TextObject;
typedef struct Value Value;
typedef struct ArrayObject { Object base; Value *items; size_t count; } ArrayObject;
typedef struct RangeObject { Object base; TextObject *start; TextObject *end; } RangeObject;

struct Value {
    ValueKind kind;
    union { bool boolean; double number; Object *object; } as;
};

typedef struct Runtime {
    RbProgram *program;
    Value *globals;
    char *error;
    RbSourcePoint error_source;
    RbRuntimeLimits limits;
    uint64_t executed_instructions;
    uint32_t call_depth;
    uint8_t update_token[32];
#ifdef _WIN32
    CRITICAL_SECTION function_lock;
    HANDLE reload_thread;
#else
    pthread_mutex_t function_lock;
    pthread_t reload_thread;
#endif
    bool reload_started;
    atomic_bool reload_ready;
    atomic_bool reload_failed;
    atomic_bool stopping;
} Runtime;

typedef struct Frame {
    Runtime *runtime;
    RbFunction *function;
    Value *locals;
    Value *stack;
    size_t stack_count, stack_capacity;
    int instruction;
} Frame;

static Value value_none(void) { return (Value) { V_NONE, {0} }; }
static Value value_uninitialized(void) { return (Value) { V_UNINITIALIZED, {0} }; }
static Value value_boolean(bool value) { Value result = { V_BOOLEAN, {0} }; result.as.boolean = value; return result; }
static Value value_decimal(double value) { Value result = { V_DECIMAL, {0} }; result.as.number = value; return result; }

static TextObject *text_create(const char *text) {
    TextObject *object = rb_allocate(sizeof(TextObject)); object->base.references = 1; object->text = rb_duplicate_string(text); return object;
}

static Value value_object(ValueKind kind, Object *object) { Value result = { kind, {0} }; result.as.object = object; return result; }
static Value value_integer(const char *text) { return value_object(V_INTEGER, (Object *)text_create(text)); }
static Value value_string(const char *text) { return value_object(V_STRING, (Object *)text_create(text)); }
static Value value_function(const char *text) { return value_object(V_FUNCTION, (Object *)text_create(text)); }
static const char *value_text(Value value) { return ((TextObject *)value.as.object)->text; }

static void object_retain(Object *object) { if (object) object->references++; }
static Value value_clone(Value value) { if (value.kind == V_INTEGER || value.kind == V_STRING || value.kind == V_ARRAY || value.kind == V_RANGE || value.kind == V_FUNCTION) object_retain(value.as.object); return value; }

static void value_release(Value value) {
    if (value.kind != V_INTEGER && value.kind != V_STRING && value.kind != V_ARRAY && value.kind != V_RANGE && value.kind != V_FUNCTION) return;
    Object *object = value.as.object; if (!object || --object->references) return;
    if (value.kind == V_INTEGER || value.kind == V_STRING || value.kind == V_FUNCTION) {
        TextObject *text = (TextObject *)object; free(text->text);
    } else if (value.kind == V_ARRAY) {
        ArrayObject *array = (ArrayObject *)object; for (size_t i = 0; i < array->count; i++) value_release(array->items[i]); free(array->items);
    } else {
        RangeObject *range = (RangeObject *)object;
        value_release(value_object(V_INTEGER, (Object *)range->start)); value_release(value_object(V_INTEGER, (Object *)range->end));
    }
    free(object);
}

static Value value_array(Value *items, size_t count) {
    ArrayObject *array = rb_allocate(sizeof(ArrayObject)); array->base.references = 1; array->items = items; array->count = count; return value_object(V_ARRAY, (Object *)array);
}

static Value value_range(Value start, Value end) {
    RangeObject *range = rb_allocate(sizeof(RangeObject)); range->base.references = 1;
    range->start = (TextObject *)start.as.object; range->end = (TextObject *)end.as.object; return value_object(V_RANGE, (Object *)range);
}

static const char *type_name(Value value) {
    switch (value.kind) {
        case V_UNINITIALIZED: return "uninitialized value"; case V_NONE: return "none"; case V_BOOLEAN: return "boolean";
        case V_INTEGER: return "integer"; case V_DECIMAL: return "decimal"; case V_STRING: return "string";
        case V_ARRAY: return "array"; case V_RANGE: return "range"; case V_FUNCTION: return "function";
    }
    return "value";
}

static void runtime_error(Runtime *runtime, const char *message) { if (!runtime->error) runtime->error = rb_duplicate_string(message); }
static void runtime_error_format(Runtime *runtime, const char *format, const char *left, const char *right) {
    if (runtime->error) return; runtime->error = rb_format(format, left, right);
}

static char *integer_normalize(const char *input) {
    bool negative = *input == '-'; const char *digits = input + (negative ? 1 : 0);
    while (digits[0] == '0' && digits[1]) digits++;
    if (!strcmp(digits, "0")) negative = false;
    size_t length = strlen(digits); char *result = rb_allocate(rb_checked_add_size(length, negative ? 2U : 1U));
    if (negative) { result[0] = '-'; memcpy(result + 1, digits, length + 1); } else memcpy(result, digits, length + 1);
    return result;
}

static int magnitude_compare(const char *left, const char *right) {
    size_t ll = strlen(left), rl = strlen(right); if (ll != rl) return ll < rl ? -1 : 1; int result = strcmp(left, right); return result < 0 ? -1 : result > 0 ? 1 : 0;
}

static char *magnitude_add(const char *left, const char *right) {
    size_t ll = strlen(left), rl = strlen(right), size = rb_checked_add_size(ll > rl ? ll : rl, 1); char *result = rb_allocate(rb_checked_add_size(size, 1)); result[size] = 0;
    int carry = 0; size_t li = ll, ri = rl, out = size;
    while (out) { int a = li ? left[--li] - '0' : 0, b = ri ? right[--ri] - '0' : 0, sum = a + b + carry; result[--out] = (char)('0' + sum % 10); carry = sum / 10; }
    if (result[0] == '0') memmove(result, result + 1, size); return result;
}

static char *magnitude_subtract(const char *left, const char *right) {
    size_t ll = strlen(left), rl = strlen(right); char *result = rb_allocate(rb_checked_add_size(ll, 1)); result[ll] = 0; int borrow = 0; size_t li = ll, ri = rl;
    while (li) { int a = left[--li] - '0' - borrow, b = ri ? right[--ri] - '0' : 0; if (a < b) { a += 10; borrow = 1; } else borrow = 0; result[li] = (char)('0' + a - b); }
    size_t skip = 0; while (result[skip] == '0' && result[skip + 1]) skip++; if (skip) memmove(result, result + skip, ll - skip + 1); return result;
}

static char *integer_add_text(const char *left_input, const char *right_input) {
    bool ln = *left_input == '-', rn = *right_input == '-'; const char *left = left_input + ln, *right = right_input + rn; char *magnitude; bool negative;
    if (ln == rn) { magnitude = magnitude_add(left, right); negative = ln; }
    else { int comparison = magnitude_compare(left, right); if (!comparison) return rb_duplicate_string("0"); if (comparison > 0) { magnitude = magnitude_subtract(left, right); negative = ln; } else { magnitude = magnitude_subtract(right, left); negative = rn; } }
    if (!negative) return magnitude; char *result = rb_format("-%s", magnitude); free(magnitude); return result;
}

static char *integer_negate_text(const char *text) { if (!strcmp(text, "0")) return rb_duplicate_string("0"); return *text == '-' ? rb_duplicate_string(text + 1) : rb_format("-%s", text); }

static char *integer_multiply_text(const char *left_input, const char *right_input) {
    bool negative = (*left_input == '-') != (*right_input == '-'); const char *left = left_input + (*left_input == '-'), *right = right_input + (*right_input == '-');
    if (!strcmp(left, "0") || !strcmp(right, "0")) return rb_duplicate_string("0");
    size_t ll = strlen(left), rl = strlen(right), size = rb_checked_add_size(ll, rl); int *digits = rb_allocate_array(size, sizeof(int));
    for (size_t i = ll; i-- > 0;) for (size_t j = rl; j-- > 0;) digits[i + j + 1] += (left[i] - '0') * (right[j] - '0');
    for (size_t i = size; i-- > 1;) { digits[i - 1] += digits[i] / 10; digits[i] %= 10; }
    size_t first = digits[0] ? 0 : 1, length = size - first; char *result = rb_allocate(rb_checked_add_size(length, negative ? 2U : 1U)); size_t out = 0;
    if (negative) result[out++] = '-'; for (size_t i = first; i < size; i++) result[out++] = (char)('0' + digits[i]); result[out] = 0; free(digits); return result;
}

static int integer_compare_text(const char *left, const char *right) {
    bool ln = *left == '-', rn = *right == '-'; if (ln != rn) return ln ? -1 : 1; int result = magnitude_compare(left + ln, right + rn); return ln ? -result : result;
}

static bool integer_to_size(const char *text, size_t *result) {
    if (*text == '-') return false; size_t value = 0;
    for (; *text; text++) { unsigned digit = (unsigned)(*text - '0'); if (value > (SIZE_MAX - digit) / 10) return false; value = value * 10 + digit; }
    *result = value; return true;
}

static char *integer_abs_difference_plus_one(const char *left, const char *right) {
    int compare = integer_compare_text(left, right); const char *large = compare >= 0 ? left : right, *small = compare >= 0 ? right : left;
    char *negative_small = integer_negate_text(small); char *difference = integer_add_text(large, negative_small); free(negative_small);
    if (*difference == '-') { char *positive = integer_negate_text(difference); free(difference); difference = positive; }
    char *result = integer_add_text(difference, "1"); free(difference); return result;
}

static bool is_number(Value value) { return value.kind == V_INTEGER || value.kind == V_DECIMAL; }
static double as_number(Runtime *runtime, Value value, const char *operation) {
    if (value.kind == V_DECIMAL) return value.as.number; if (value.kind == V_INTEGER) return strtod(value_text(value), NULL);
    char *message = rb_format("%s requires a number, but received %s.", operation, type_name(value)); runtime_error(runtime, message); free(message); return 0;
}

static bool as_boolean(Runtime *runtime, Value value, const char *operation) {
    if (value.kind == V_BOOLEAN) return value.as.boolean; char *message = rb_format("%s requires true or false, but received %s.", operation, type_name(value)); runtime_error(runtime, message); free(message); return false;
}

static bool require_numbers(Runtime *runtime, Value left, Value right, const char *operation) {
    if (is_number(left) && is_number(right)) return true; runtime_error_format(runtime, "'%s' requires two numbers, but received %s.", operation, type_name(left)); return false;
}

static Value numeric_binary(Runtime *runtime, Value left, Value right, RbOpCode operation) {
    const char *symbol = operation == RB_OP_ADD ? "+" : operation == RB_OP_SUBTRACT ? "-" : operation == RB_OP_MULTIPLY ? "*" : "/";
    if (!require_numbers(runtime, left, right, symbol)) return value_none();
    if (operation != RB_OP_DIVIDE && left.kind == V_INTEGER && right.kind == V_INTEGER) {
        char *result;
        if (operation == RB_OP_ADD) result = integer_add_text(value_text(left), value_text(right));
        else if (operation == RB_OP_SUBTRACT) { char *negated = integer_negate_text(value_text(right)); result = integer_add_text(value_text(left), negated); free(negated); }
        else result = integer_multiply_text(value_text(left), value_text(right));
        Value value = value_integer(result); free(result); return value;
    }
    double divisor = as_number(runtime, right, symbol); if (operation == RB_OP_DIVIDE && divisor == 0) { runtime_error(runtime, "Division by zero."); return value_none(); }
    double a = as_number(runtime, left, symbol), result = operation == RB_OP_ADD ? a + divisor : operation == RB_OP_SUBTRACT ? a - divisor : operation == RB_OP_MULTIPLY ? a * divisor : a / divisor;
    return value_decimal(result);
}

static bool values_equal(Value left, Value right);
static bool arrays_equal(ArrayObject *left, ArrayObject *right) {
    if (left == right) return true; if (left->count != right->count) return false;
    for (size_t i = 0; i < left->count; i++) if (!values_equal(left->items[i], right->items[i])) return false; return true;
}

static bool values_equal(Value left, Value right) {
    if (is_number(left) && is_number(right)) return left.kind == V_INTEGER && right.kind == V_INTEGER ? !integer_compare_text(value_text(left), value_text(right)) : (left.kind == V_DECIMAL ? left.as.number : strtod(value_text(left), NULL)) == (right.kind == V_DECIMAL ? right.as.number : strtod(value_text(right), NULL));
    if (left.kind != right.kind) return false;
    switch (left.kind) {
        case V_UNINITIALIZED: return left.as.object == right.as.object; case V_NONE: return true; case V_BOOLEAN: return left.as.boolean == right.as.boolean;
        case V_INTEGER: return !integer_compare_text(value_text(left), value_text(right)); case V_DECIMAL: return left.as.number == right.as.number;
        case V_STRING: case V_FUNCTION: return !strcmp(value_text(left), value_text(right));
        case V_ARRAY: return arrays_equal((ArrayObject *)left.as.object, (ArrayObject *)right.as.object);
        case V_RANGE: { RangeObject *a = (RangeObject *)left.as.object, *b = (RangeObject *)right.as.object; return !integer_compare_text(a->start->text, b->start->text) && !integer_compare_text(a->end->text, b->end->text); }
    }
    return false;
}

static Value compare_values(Runtime *runtime, Value left, Value right, RbOpCode operation) {
    int comparison;
    if (is_number(left) && is_number(right)) comparison = left.kind == V_INTEGER && right.kind == V_INTEGER ? integer_compare_text(value_text(left), value_text(right)) : (as_number(runtime, left, "comparison") < as_number(runtime, right, "comparison") ? -1 : as_number(runtime, left, "comparison") > as_number(runtime, right, "comparison"));
    else if (left.kind == V_STRING && right.kind == V_STRING) comparison = strcmp(value_text(left), value_text(right));
    else { runtime_error_format(runtime, "Values of type %s and %s cannot be ordered.", type_name(left), type_name(right)); return value_none(); }
    return value_boolean(operation == RB_OP_LESS ? comparison < 0 : operation == RB_OP_GREATER ? comparison > 0 : operation == RB_OP_LESS_EQUAL ? comparison <= 0 : comparison >= 0);
}

static void display_value(Runtime *runtime, Value value, bool quoted);
static void display_value(Runtime *runtime, Value value, bool quoted) {
    switch (value.kind) {
        case V_UNINITIALIZED: runtime_error(runtime, "An uninitialized variable was used."); break;
        case V_NONE: fputs("none", stdout); break; case V_BOOLEAN: fputs(value.as.boolean ? "true" : "false", stdout); break;
        case V_INTEGER: fputs(value_text(value), stdout); break; case V_DECIMAL: printf("%.17g", value.as.number); break;
        case V_STRING: if (quoted) putchar('"'); fputs(value_text(value), stdout); if (quoted) putchar('"'); break;
        case V_FUNCTION: fputs("<function>", stdout); break;
        case V_RANGE: { RangeObject *range = (RangeObject *)value.as.object; printf("%s..%s", range->start->text, range->end->text); break; }
        case V_ARRAY: { ArrayObject *array = (ArrayObject *)value.as.object; putchar('['); for (size_t i = 0; i < array->count; i++) { if (i) fputs(", ", stdout); display_value(runtime, array->items[i], array->items[i].kind == V_STRING); } putchar(']'); break; }
    }
}

static void stack_push(Frame *frame, Value value) {
    if (frame->stack_count >= frame->runtime->limits.stack_item_limit) { runtime_error(frame->runtime, "The bytecode stack limit was exceeded."); value_release(value); return; }
    if (frame->stack_count == frame->stack_capacity) { frame->stack_capacity = rb_grow_capacity(frame->stack_capacity, rb_checked_add_size(frame->stack_count, 1), 16); frame->stack = rb_reallocate_array(frame->stack, frame->stack_capacity, sizeof(Value)); }
    frame->stack[frame->stack_count++] = value;
}

static Value stack_pop(Frame *frame) { if (!frame->stack_count) { runtime_error(frame->runtime, "The bytecode stack is empty."); return value_none(); } return frame->stack[--frame->stack_count]; }

static Value read_initialized(Runtime *runtime, Value value) { if (value.kind == V_UNINITIALIZED) { runtime_error(runtime, "An uninitialized variable was used."); return value_none(); } return value_clone(value); }
static Value *slot_pointer(Frame *frame, int encoded) { return encoded < 0 ? &frame->runtime->globals[~encoded] : &frame->locals[encoded]; }
static void write_slot(Frame *frame, int encoded, Value value) { Value *slot = slot_pointer(frame, encoded); value_release(*slot); *slot = value; }

static Value read_constant(Runtime *runtime, RbFunction *function, int index) {
    if (index < 0 || (size_t)index >= function->constant_count) { runtime_error(runtime, "Corrupt constant reference."); return value_none(); }
    RbConstant *constant = &function->constants[index];
    if (constant->kind == RB_CONSTANT_INTEGER) { char *normal = integer_normalize(constant->text); Value result = value_integer(normal); free(normal); return result; }
    if (constant->kind == RB_CONSTANT_FLOAT) return value_decimal(constant->number);
    if (constant->kind == RB_CONSTANT_STRING) return value_string(constant->text);
    if (constant->kind == RB_CONSTANT_BOOLEAN) return value_boolean(constant->boolean);
    return value_function(constant->text);
}

static Value get_index(Runtime *runtime, Value target, Value index_value) {
    if (index_value.kind != V_INTEGER) { runtime_error(runtime, "Index requires an integer."); return value_none(); }
    size_t index; if (!integer_to_size(value_text(index_value), &index)) { runtime_error(runtime, "Index is outside the supported range."); return value_none(); }
    if (target.kind == V_ARRAY) { ArrayObject *array = (ArrayObject *)target.as.object; if (index >= array->count) { runtime_error(runtime, "Array index is outside its bounds."); return value_none(); } return value_clone(array->items[index]); }
    if (target.kind == V_STRING) { const char *text = value_text(target); if (index >= strlen(text)) { runtime_error(runtime, "String index is outside its bounds."); return value_none(); } char character[2] = { text[index], 0 }; return value_string(character); }
    if (target.kind == V_RANGE) {
        RangeObject *range = (RangeObject *)target.as.object; char *count = integer_abs_difference_plus_one(range->start->text, range->end->text);
        if (integer_compare_text(value_text(index_value), count) >= 0) { free(count); runtime_error(runtime, "Range index is outside its bounds."); return value_none(); } free(count);
        char *offset = rb_duplicate_string(value_text(index_value)); if (integer_compare_text(range->start->text, range->end->text) > 0) { char *negative = integer_negate_text(offset); free(offset); offset = negative; }
        char *result = integer_add_text(range->start->text, offset); free(offset); Value value = value_integer(result); free(result); return value;
    }
    char *message = rb_format("A %s cannot be indexed.", type_name(target)); runtime_error(runtime, message); free(message); return value_none();
}

static Value set_array_index(Runtime *runtime, Value target, Value index_value, Value replacement) {
    if (target.kind != V_ARRAY) { runtime_error(runtime, "Indexed assignment requires an array."); return value_none(); }
    if (index_value.kind != V_INTEGER) { runtime_error(runtime, "Array index requires an integer."); return value_none(); }
    size_t index; ArrayObject *source = (ArrayObject *)target.as.object;
    if (!integer_to_size(value_text(index_value), &index) || index >= source->count) { runtime_error(runtime, "Array index is outside its bounds."); return value_none(); }
    Value *items = rb_allocate_array(source->count, sizeof(Value)); for (size_t i = 0; i < source->count; i++) items[i] = value_clone(source->items[i]);
    value_release(items[index]); items[index] = value_clone(replacement); return value_array(items, source->count);
}

static Value length_value(Runtime *runtime, Value target) {
    if (target.kind == V_ARRAY) { char buffer[32]; snprintf(buffer, sizeof(buffer), "%zu", ((ArrayObject *)target.as.object)->count); return value_integer(buffer); }
    if (target.kind == V_STRING) { char buffer[32]; snprintf(buffer, sizeof(buffer), "%zu", strlen(value_text(target))); return value_integer(buffer); }
    if (target.kind == V_RANGE) { RangeObject *range = (RangeObject *)target.as.object; char *count = integer_abs_difference_plus_one(range->start->text, range->end->text); Value result = value_integer(count); free(count); return result; }
    char *message = rb_format("A %s does not have a length.", type_name(target)); runtime_error(runtime, message); free(message); return value_none();
}

static Value run_call(Runtime *runtime, const char *id, Value *arguments, size_t argument_count);

static void binary_instruction(Frame *frame, RbOpCode code) {
    Value right = stack_pop(frame), left = stack_pop(frame), result = value_none();
    if (frame->runtime->error) goto done;
    if (code == RB_OP_ADD || code == RB_OP_SUBTRACT || code == RB_OP_MULTIPLY || code == RB_OP_DIVIDE) result = numeric_binary(frame->runtime, left, right, code);
    else if (code == RB_OP_CONCAT) {
        if (left.kind != V_STRING || right.kind != V_STRING) runtime_error_format(frame->runtime, "'++' requires two strings, but received %s and %s.", type_name(left), type_name(right));
        else {
            size_t left_length = strlen(value_text(left)), right_length = strlen(value_text(right));
            if (left_length > RB_MAX_STRING_BYTES - right_length) runtime_error(frame->runtime, "String concatenation exceeds the maximum string size.");
            else { char *joined = rb_format("%s%s", value_text(left), value_text(right)); result = value_string(joined); free(joined); }
        }
    } else if (code == RB_OP_LESS || code == RB_OP_GREATER || code == RB_OP_LESS_EQUAL || code == RB_OP_GREATER_EQUAL) result = compare_values(frame->runtime, left, right, code);
    else if (code == RB_OP_EQUAL || code == RB_OP_NOT_EQUAL) result = value_boolean(code == RB_OP_EQUAL ? values_equal(left, right) : !values_equal(left, right));
    else if (code == RB_OP_AND || code == RB_OP_OR) { bool a = as_boolean(frame->runtime, left, code == RB_OP_AND ? "@" : "$"), b = as_boolean(frame->runtime, right, code == RB_OP_AND ? "@" : "$"); result = value_boolean(code == RB_OP_AND ? a && b : a || b); }
done:
    value_release(left); value_release(right); stack_push(frame, result);
}

static Value execute_function(Runtime *runtime, RbFunction *function, Value *arguments, size_t argument_count) {
    if ((size_t)function->parameter_count != argument_count) { runtime_error(runtime, "A function received the wrong number of arguments."); return value_none(); }
    Frame frame = { runtime, function, NULL, NULL, 0, 0, 0 }; frame.locals = rb_allocate_array((size_t)function->local_count, sizeof(Value));
    for (int i = 0; i < function->local_count; i++) frame.locals[i] = value_uninitialized(); for (size_t i = 0; i < argument_count; i++) frame.locals[i] = value_clone(arguments[i]);
    Value returned = value_none(); bool did_return = false;
    while (!runtime->error && frame.instruction >= 0 && (size_t)frame.instruction < function->instruction_count) {
        if (runtime->executed_instructions >= runtime->limits.instruction_limit) { runtime_error(runtime, "The instruction execution limit was exceeded."); break; }
        runtime->executed_instructions++;
        RbInstruction instruction = function->instructions[frame.instruction]; runtime->error_source = instruction.source;
        switch (instruction.code) {
            case RB_OP_PUSH_CONSTANT: stack_push(&frame, read_constant(runtime, function, instruction.a)); break;
            case RB_OP_PUSH_NULL: stack_push(&frame, value_none()); break;
            case RB_OP_LOAD_LOCAL: stack_push(&frame, read_initialized(runtime, frame.locals[instruction.a])); break;
            case RB_OP_STORE_LOCAL: { Value value = stack_pop(&frame); write_slot(&frame, instruction.a, value); break; }
            case RB_OP_LOAD_GLOBAL: stack_push(&frame, read_initialized(runtime, runtime->globals[instruction.a])); break;
            case RB_OP_STORE_GLOBAL: { Value value = stack_pop(&frame); write_slot(&frame, ~instruction.a, value); break; }
            case RB_OP_LOAD_FUNCTION: stack_push(&frame, read_constant(runtime, function, instruction.a)); break;
            case RB_OP_POP: value_release(stack_pop(&frame)); break;
            case RB_OP_ADD: case RB_OP_SUBTRACT: case RB_OP_MULTIPLY: case RB_OP_DIVIDE: case RB_OP_CONCAT:
            case RB_OP_LESS: case RB_OP_GREATER: case RB_OP_LESS_EQUAL: case RB_OP_GREATER_EQUAL: case RB_OP_EQUAL:
            case RB_OP_NOT_EQUAL: case RB_OP_AND: case RB_OP_OR: binary_instruction(&frame, instruction.code); break;
            case RB_OP_NEGATE: { Value old = stack_pop(&frame), result = value_none(); if (old.kind == V_INTEGER) { char *text = integer_negate_text(value_text(old)); result = value_integer(text); free(text); } else if (old.kind == V_DECIMAL) result = value_decimal(-old.as.number); else runtime_error(runtime, "Unary '-' requires a number."); value_release(old); stack_push(&frame, result); break; }
            case RB_OP_NOT: { Value old = stack_pop(&frame); bool result = as_boolean(runtime, old, "#"); value_release(old); stack_push(&frame, value_boolean(!result)); break; }
            case RB_OP_MAKE_ARRAY: {
                if (instruction.a < 0 || (uint32_t)instruction.a > RB_MAX_ARRAY_ITEMS || (size_t)instruction.a > frame.stack_count) { runtime_error(runtime, "Invalid or oversized array instruction."); break; }
                size_t count = (size_t)instruction.a; Value *items = rb_allocate_array(count, sizeof(Value)); for (size_t i = count; i-- > 0;) items[i] = stack_pop(&frame); stack_push(&frame, value_array(items, count)); break;
            }
            case RB_OP_MAKE_RANGE: { Value end = stack_pop(&frame), start = stack_pop(&frame); if (start.kind != V_INTEGER || end.kind != V_INTEGER) { runtime_error(runtime, "Range endpoints require integers."); value_release(start); value_release(end); stack_push(&frame, value_none()); } else stack_push(&frame, value_range(start, end)); break; }
            case RB_OP_GET_INDEX: { Value index = stack_pop(&frame), target = stack_pop(&frame), result = get_index(runtime, target, index); value_release(index); value_release(target); stack_push(&frame, result); break; }
            case RB_OP_SET_INDEX_SLOT: { Value replacement = stack_pop(&frame), index = stack_pop(&frame); Value *slot = slot_pointer(&frame, instruction.a); Value changed = set_array_index(runtime, *slot, index, replacement); value_release(index); value_release(replacement); if (!runtime->error) write_slot(&frame, instruction.a, changed); else value_release(changed); break; }
            case RB_OP_LENGTH: { Value target = stack_pop(&frame), result = length_value(runtime, target); value_release(target); stack_push(&frame, result); break; }
            case RB_OP_CALL_KNOWN: case RB_OP_CALL_DYNAMIC: {
                int encoded_count = instruction.code == RB_OP_CALL_KNOWN ? instruction.b : instruction.a;
                if (encoded_count < 0 || (uint32_t)encoded_count > RB_MAX_ARRAY_ITEMS || (size_t)encoded_count > frame.stack_count) { runtime_error(runtime, "Invalid or oversized call instruction."); break; }
                size_t count = (size_t)encoded_count; Value *args = rb_allocate_array(count, sizeof(Value)); for (size_t i = count; i-- > 0;) args[i] = stack_pop(&frame);
                Value target = value_none(); const char *id;
                if (instruction.code == RB_OP_CALL_KNOWN) { RbConstant *constant = &function->constants[instruction.a]; id = constant->text; }
                else { target = stack_pop(&frame); if (target.kind != V_FUNCTION) { runtime_error(runtime, "Only a function value can be called."); id = ""; } else id = value_text(target); }
                Value result = run_call(runtime, id, args, count); for (size_t i = 0; i < count; i++) value_release(args[i]); free(args); value_release(target); stack_push(&frame, result); break;
            }
            case RB_OP_PRINT: {
                if (instruction.a < 0 || (uint32_t)instruction.a > RB_MAX_ARRAY_ITEMS || (size_t)instruction.a > frame.stack_count) { runtime_error(runtime, "Invalid or oversized print instruction."); break; }
                size_t count = (size_t)instruction.a; Value *values = rb_allocate_array(count, sizeof(Value)); for (size_t i = count; i-- > 0;) values[i] = stack_pop(&frame); for (size_t i = 0; i < count; i++) { if (i) putchar(' '); display_value(runtime, values[i], false); value_release(values[i]); } free(values); putchar('\n'); stack_push(&frame, value_none()); break;
            }
            case RB_OP_SPLIT_SLOT: case RB_OP_SPLIT_SLOT_AT: {
                Value position = value_none(); if (instruction.code == RB_OP_SPLIT_SLOT_AT) position = stack_pop(&frame); Value *left_slot = slot_pointer(&frame, instruction.a);
                if (left_slot->kind != V_STRING) runtime_error(runtime, "'--' requires a string on the left.");
                else { const char *text = value_text(*left_slot); size_t length = strlen(text), boundary = (length + 1) / 2;
                    if (instruction.code == RB_OP_SPLIT_SLOT_AT) { if (position.kind != V_INTEGER || !integer_to_size(value_text(position), &boundary) || boundary >= length) runtime_error(runtime, "Split position is outside the string."); else boundary++; }
                    if (!runtime->error) { char *left = rb_duplicate_bytes(text, boundary); Value a = value_string(left), b = value_string(text + boundary); free(left); write_slot(&frame, instruction.a, a); write_slot(&frame, instruction.b, b); }
                }
                value_release(position); break;
            }
            case RB_OP_JUMP: frame.instruction = instruction.a; continue;
            case RB_OP_JUMP_IF_FALSE: { Value condition = stack_pop(&frame); bool result = as_boolean(runtime, condition, "condition"); value_release(condition); if (!result && !runtime->error) { frame.instruction = instruction.a; continue; } break; }
            case RB_OP_RETURN: returned = stack_pop(&frame); did_return = true; goto finished;
            case RB_OP_CALL_INTRINSIC: runtime_error(runtime, "This built-in is only available inside the controlled agent runtime."); stack_push(&frame, value_none()); break;
            default: runtime_error(runtime, "Unknown bytecode instruction."); break;
        }
        frame.instruction++;
    }
finished:
    if (!did_return) returned = value_none();
    for (int i = 0; i < function->local_count; i++) value_release(frame.locals[i]); free(frame.locals);
    for (size_t i = 0; i < frame.stack_count; i++) value_release(frame.stack[i]); free(frame.stack); return returned;
}

static void lock_functions(Runtime *runtime) {
#ifdef _WIN32
    EnterCriticalSection(&runtime->function_lock);
#else
    pthread_mutex_lock(&runtime->function_lock);
#endif
}

static void unlock_functions(Runtime *runtime) {
#ifdef _WIN32
    LeaveCriticalSection(&runtime->function_lock);
#else
    pthread_mutex_unlock(&runtime->function_lock);
#endif
}

static Value run_call(Runtime *runtime, const char *id, Value *arguments, size_t argument_count) {
    if (runtime->call_depth >= runtime->limits.call_depth_limit) { runtime_error(runtime, "The function call-depth limit was exceeded."); return value_none(); }
    lock_functions(runtime); RbFunction *function = rb_program_find_function(runtime->program, id); if (function) rb_function_retain(function); unlock_functions(runtime);
    if (!function) { runtime_error(runtime, "The requested function does not exist."); return value_none(); }
    runtime->call_depth++;
    Value result = execute_function(runtime, function, arguments, argument_count);
    runtime->call_depth--;
    lock_functions(runtime); rb_function_release(function); unlock_functions(runtime); return result;
}

static int apply_updates(Runtime *runtime, RbFunction **updates, size_t count) {
    int applied = 0; lock_functions(runtime);
    for (size_t i = 0; i < count; i++) {
        RbFunction *replacement = updates[i];
        for (size_t j = 0; j < runtime->program->function_count; j++) {
            RbFunction *current = runtime->program->functions[j];
            if (strcmp(replacement->id, runtime->program->entry_function_id) && !strcmp(current->id, replacement->id) && current->parameter_count == replacement->parameter_count) {
                runtime->program->functions[j] = replacement; updates[i] = NULL; rb_function_release(current); applied++; break;
            }
        }
    }
    unlock_functions(runtime); return applied;
}

static bool read_exact_connection(
#ifdef _WIN32
    HANDLE connection,
#else
    int connection,
#endif
    void *data, size_t length) {
    size_t offset = 0;
#ifdef _WIN32
    ULONGLONG deadline = GetTickCount64() + 5000U;
#endif
    while (offset < length) {
#ifdef _WIN32
        DWORD amount = 0;
        BOOL succeeded = ReadFile(connection, (uint8_t *)data + offset, (DWORD)(length - offset), &amount, NULL);
        if (succeeded && amount) { offset += (size_t)amount; continue; }
        DWORD error = succeeded ? ERROR_NO_DATA : GetLastError();
        if ((error != ERROR_NO_DATA && error != ERROR_PIPE_LISTENING) || GetTickCount64() >= deadline) return false;
        rb_sleep_milliseconds(10); continue;
#else
        ssize_t amount = read(connection, (uint8_t *)data + offset, length - offset); if (amount <= 0) return false;
#endif
        offset += (size_t)amount;
    }
    return true;
}

static bool write_exact_connection(
#ifdef _WIN32
    HANDLE connection,
#else
    int connection,
#endif
    const void *data, size_t length) {
    size_t offset = 0;
#ifdef _WIN32
    ULONGLONG deadline = GetTickCount64() + 5000U;
#endif
    while (offset < length) {
#ifdef _WIN32
        DWORD amount = 0;
        BOOL succeeded = WriteFile(connection, (const uint8_t *)data + offset, (DWORD)(length - offset), &amount, NULL);
        if (succeeded && amount) { offset += (size_t)amount; continue; }
        DWORD error = succeeded ? ERROR_NO_DATA : GetLastError();
        if ((error != ERROR_NO_DATA && error != ERROR_PIPE_LISTENING) || GetTickCount64() >= deadline) return false;
        rb_sleep_milliseconds(10); continue;
#else
        ssize_t amount = write(connection, (const uint8_t *)data + offset, length - offset); if (amount <= 0) return false;
#endif
        offset += (size_t)amount;
    }
    return true;
}

static void handle_update_connection(Runtime *runtime,
#ifdef _WIN32
    HANDLE connection
#else
    int connection
#endif
) {
    uint8_t supplied_token[32] = {0};
    uint8_t *packet = NULL;
    char *program_id = NULL, *error = NULL;
    char **expected_fingerprints = NULL;
    RbFunction **functions = NULL;
    size_t count = 0;
    int32_t length = 0, applied = -1;
    if (!read_exact_connection(connection, supplied_token, sizeof(supplied_token))
        || !rb_constant_time_equal(supplied_token, runtime->update_token, sizeof(supplied_token))) {
        goto respond;
    }
    applied = 0;
    if (!read_exact_connection(connection, &length, 4) || length <= 0 || length > 64 * 1024 * 1024) goto respond;
    packet = rb_allocate((size_t)length); if (!read_exact_connection(connection, packet, (size_t)length)) goto respond;
    bool valid = rb_decode_update(packet, (size_t)length, &program_id, &functions, &expected_fingerprints, &count, &error) && !strcmp(program_id, runtime->program->program_id);
    for (size_t i = 0; valid && i < count; i++) {
        const RbFunction *current = rb_program_find_function(runtime->program, functions[i]->id);
        if (!current || !strcmp(functions[i]->id, runtime->program->entry_function_id) || current->parameter_count != functions[i]->parameter_count) valid = false;
        char *current_fingerprint = valid ? rb_function_fingerprint(current) : NULL;
        if (valid && strcmp(current_fingerprint, expected_fingerprints[i])) valid = false;
        free(current_fingerprint);
        for (size_t j = 0; valid && j < i; j++) if (!strcmp(functions[j]->id, functions[i]->id)) valid = false;
        char *validation_error = NULL;
        if (valid && !rb_validate_function(runtime->program, functions[i], &validation_error)) valid = false;
        free(validation_error);
    }
    if (valid) applied = apply_updates(runtime, functions, count);
respond:
    { volatile uint8_t *clear = supplied_token; for (size_t i = 0; i < sizeof(supplied_token); i++) clear[i] = 0; }
    for (size_t i = 0; i < count; i++) { if (functions[i]) rb_function_release(functions[i]); free(expected_fingerprints[i]); }
    free(expected_fingerprints); free(functions); free(program_id); free(error); free(packet);
    write_exact_connection(connection, &applied, 4);
}

#ifdef _WIN32
static DWORD WINAPI reload_worker(LPVOID state) {
    Runtime *runtime = state; char endpoint_tag[33]; rb_update_endpoint_tag(runtime->program->program_id, runtime->update_token, endpoint_tag); char *name = rb_format("\\\\.\\pipe\\rbplz-%s-%s", runtime->program->program_id, endpoint_tag);
    PSECURITY_DESCRIPTOR security_descriptor = NULL;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorA("D:P(A;;GA;;;SY)(A;;GA;;;OW)", SDDL_REVISION_1, &security_descriptor, NULL)) {
        atomic_store_explicit(&runtime->reload_failed, true, memory_order_release); atomic_store_explicit(&runtime->reload_ready, true, memory_order_release); free(name); return 0;
    }
    SECURITY_ATTRIBUTES security_attributes = { sizeof(security_attributes), security_descriptor, FALSE };
    while (!atomic_load_explicit(&runtime->stopping, memory_order_acquire)) {
        HANDLE pipe = CreateNamedPipeA(name, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_NOWAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 64 * 1024, 64 * 1024, 0, &security_attributes);
        if (pipe == INVALID_HANDLE_VALUE) { atomic_store_explicit(&runtime->reload_failed, true, memory_order_release); atomic_store_explicit(&runtime->reload_ready, true, memory_order_release); break; }
        atomic_store_explicit(&runtime->reload_ready, true, memory_order_release);
        BOOL connected = FALSE;
        while (!connected && !atomic_load_explicit(&runtime->stopping, memory_order_acquire)) {
            if (ConnectNamedPipe(pipe, NULL)) connected = TRUE;
            else { DWORD error = GetLastError(); if (error == ERROR_PIPE_CONNECTED) connected = TRUE; else if (error != ERROR_PIPE_LISTENING) break; }
            if (!connected) rb_sleep_milliseconds(10);
        }
        if (connected && !atomic_load_explicit(&runtime->stopping, memory_order_acquire)) handle_update_connection(runtime, pipe);
        DisconnectNamedPipe(pipe); CloseHandle(pipe);
    }
    LocalFree(security_descriptor); free(name); return 0;
}
#else
static void *reload_worker(void *state) {
    Runtime *runtime = state; int listener = socket(AF_UNIX, SOCK_STREAM, 0);
    if (listener < 0) { atomic_store_explicit(&runtime->reload_failed, true, memory_order_release); atomic_store_explicit(&runtime->reload_ready, true, memory_order_release); return NULL; }
    char endpoint_tag[33]; rb_update_endpoint_tag(runtime->program->program_id, runtime->update_token, endpoint_tag);
    struct sockaddr_un address; memset(&address, 0, sizeof(address)); address.sun_family = AF_UNIX; snprintf(address.sun_path, sizeof(address.sun_path), "/tmp/rbplz-%s-%s.sock", runtime->program->program_id, endpoint_tag); unlink(address.sun_path);
    mode_t previous_mask = umask(0077); int bind_result = bind(listener, (struct sockaddr *)&address, sizeof(address)); umask(previous_mask);
    if (bind_result != 0 || chmod(address.sun_path, 0600) != 0 || listen(listener, 1) != 0) { atomic_store_explicit(&runtime->reload_failed, true, memory_order_release); atomic_store_explicit(&runtime->reload_ready, true, memory_order_release); close(listener); unlink(address.sun_path); return NULL; }
    atomic_store_explicit(&runtime->reload_ready, true, memory_order_release);
    while (!atomic_load_explicit(&runtime->stopping, memory_order_acquire)) { int connection = accept(listener, NULL, NULL); if (connection < 0) { if (atomic_load_explicit(&runtime->stopping, memory_order_acquire)) break; continue; } struct timeval timeout = {5, 0}; setsockopt(connection, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)); setsockopt(connection, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)); if (!atomic_load_explicit(&runtime->stopping, memory_order_acquire)) handle_update_connection(runtime, connection); close(connection); }
    close(listener); unlink(address.sun_path); return NULL;
}
#endif

static void stop_reload(Runtime *runtime);

static bool start_reload(Runtime *runtime) {
#ifdef _WIN32
    runtime->reload_thread = CreateThread(NULL, 0, reload_worker, runtime, 0, NULL); runtime->reload_started = runtime->reload_thread != NULL;
#else
    runtime->reload_started = pthread_create(&runtime->reload_thread, NULL, reload_worker, runtime) == 0;
#endif
    for (int i = 0; runtime->reload_started && !atomic_load_explicit(&runtime->reload_ready, memory_order_acquire) && i < 100; i++) rb_sleep_milliseconds(10);
    if (!runtime->reload_started) return false;
    bool ready = atomic_load_explicit(&runtime->reload_ready, memory_order_acquire);
    bool failed = atomic_load_explicit(&runtime->reload_failed, memory_order_acquire);
    if (!ready || failed) { stop_reload(runtime); return false; }
    return true;
}

static void stop_reload(Runtime *runtime) {
    if (!runtime->reload_started) return; atomic_store_explicit(&runtime->stopping, true, memory_order_release);
#ifdef _WIN32
    char endpoint_tag[33]; rb_update_endpoint_tag(runtime->program->program_id, runtime->update_token, endpoint_tag); char *name = rb_format("\\\\.\\pipe\\rbplz-%s-%s", runtime->program->program_id, endpoint_tag); HANDLE wake = CreateFileA(name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL); if (wake != INVALID_HANDLE_VALUE) CloseHandle(wake); free(name);
    WaitForSingleObject(runtime->reload_thread, INFINITE); CloseHandle(runtime->reload_thread);
#else
    int wake = socket(AF_UNIX, SOCK_STREAM, 0); if (wake >= 0) { char endpoint_tag[33]; rb_update_endpoint_tag(runtime->program->program_id, runtime->update_token, endpoint_tag); struct sockaddr_un address; memset(&address, 0, sizeof(address)); address.sun_family = AF_UNIX; snprintf(address.sun_path, sizeof(address.sun_path), "/tmp/rbplz-%s-%s.sock", runtime->program->program_id, endpoint_tag); connect(wake, (struct sockaddr *)&address, sizeof(address)); close(wake); }
    pthread_join(runtime->reload_thread, NULL);
#endif
}

int rb_run_program_with_limits(RbProgram *program, bool enable_hot_reload, const RbRuntimeLimits *limits) {
    RbRuntimeLimits defaults = { RB_DEFAULT_EXECUTION_INSTRUCTIONS, RB_DEFAULT_CALL_DEPTH, RB_MAX_STACK_ITEMS };
    const RbRuntimeLimits *selected = limits ? limits : &defaults;
    if (!selected->instruction_limit || !selected->call_depth_limit || !selected->stack_item_limit || selected->stack_item_limit > RB_MAX_STACK_ITEMS) {
        fputs("rbplz runtime error: invalid runtime limits.\n", stderr);
        return 1;
    }
    char *validation_error = NULL;
    if (!rb_validate_program(program, &validation_error)) {
        fprintf(stderr, "rbplz runtime error: %s\n", validation_error ? validation_error : "invalid program image");
        free(validation_error);
        return 1;
    }
    Runtime runtime = {0}; runtime.program = program; runtime.limits = *selected;
    if (enable_hot_reload && !rb_parse_update_token(getenv("RBPLZ_UPDATE_TOKEN"), runtime.update_token)) {
        fputs("rbplz runtime error: hot reload requires RBPLZ_UPDATE_TOKEN with exactly 64 hexadecimal characters.\n", stderr);
        return 1;
    }
    atomic_init(&runtime.reload_ready, false); atomic_init(&runtime.reload_failed, false); atomic_init(&runtime.stopping, false);
#ifdef _WIN32
    InitializeCriticalSection(&runtime.function_lock);
#else
    pthread_mutex_init(&runtime.function_lock, NULL);
#endif
    if (enable_hot_reload && !start_reload(&runtime)) runtime_error(&runtime, "The authenticated local hot-reload endpoint could not be started.");
    runtime.globals = rb_allocate_array((size_t)program->global_count, sizeof(Value));
    for (int i = 0; i < program->global_count; i++) runtime.globals[i] = value_uninitialized();
    if (!runtime.error) { Value result = run_call(&runtime, program->entry_function_id, NULL, 0); value_release(result); }
    stop_reload(&runtime); for (int i = 0; i < program->global_count; i++) value_release(runtime.globals[i]); free(runtime.globals);
    volatile uint8_t *clear_token = runtime.update_token; for (size_t i = 0; i < sizeof(runtime.update_token); i++) clear_token[i] = 0;
#ifdef _WIN32
    DeleteCriticalSection(&runtime.function_lock);
#else
    pthread_mutex_destroy(&runtime.function_lock);
#endif
    if (runtime.error) { fprintf(stderr, "rbplz runtime error at source %d:%d:%d: %s\n", runtime.error_source.file_id, runtime.error_source.line, runtime.error_source.column, runtime.error); free(runtime.error); return 1; }
    return 0;
}

int rb_run_program(RbProgram *program, bool enable_hot_reload) {
    return rb_run_program_with_limits(program, enable_hot_reload, NULL);
}
