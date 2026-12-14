#include "rbplz_core.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static const char *runtime_program_id = "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA";
static const char *runtime_entry_id = "BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB";

static RbProgram *runtime_program(void) {
    RbProgram *program = rb_allocate(sizeof(*program));
    program->program_id = rb_duplicate_string(runtime_program_id);
    program->entry_function_id = rb_duplicate_string(runtime_entry_id);
    program->function_count = program->function_capacity = 1;
    program->functions = rb_allocate_array(1, sizeof(*program->functions));
    program->functions[0] = rb_function_create(runtime_entry_id, 0);
    return program;
}

static int check_directory_name(void) {
    char *plain = rb_directory_name("program.rbplz");
    char *windows = rb_directory_name("C:\\work\\program.rbplz");
    char *unix_path = rb_directory_name("/work/program.rbplz");
    int failed = strcmp(plain, ".") || strcmp(windows, "C:\\work") || strcmp(unix_path, "/work");
    free(plain);
    free(windows);
    free(unix_path);
    return failed;
}

static int check_atomic_write(const char *path) {
    static const uint8_t first[] = "first";
    static const uint8_t second[] = "second";
    if (!rb_write_file(path, first, sizeof(first) - 1) || !rb_write_file(path, second, sizeof(second) - 1)) return 1;
    size_t length = 0;
    uint8_t *actual = rb_read_file(path, &length);
    int failed = !actual || length != sizeof(second) - 1 || memcmp(actual, second, sizeof(second) - 1);
    free(actual);
    remove(path);
    return failed;
}

static int check_oversized_runtime_array(void) {
    RbProgram *program = runtime_program();
    RbFunction *entry = program->functions[0];
    rb_function_emit(entry, (RbInstruction) { RB_OP_MAKE_ARRAY, (int32_t)RB_MAX_ARRAY_ITEMS + 1, 0, {0, 1, 1} });
    rb_function_emit(entry, (RbInstruction) { RB_OP_RETURN, 0, 0, {0, 1, 1} });
    program->functions[0] = entry;
    int result = rb_run_program(program, false);
    rb_program_free(program);
    return result == 1 ? 0 : 1;
}

static int check_runtime_limit(const char *kind) {
    RbProgram *program = runtime_program();
    RbFunction *entry = program->functions[0];
    RbRuntimeLimits limits = { 32, 8, 2 };
    if (!strcmp(kind, "instruction-limit")) {
        rb_function_emit(entry, (RbInstruction) { RB_OP_JUMP, 0, 0, {0, 1, 1} });
    } else if (!strcmp(kind, "call-depth-limit")) {
        int reference = rb_function_add_constant(entry, (RbConstant) { RB_CONSTANT_OPAQUE_ID, rb_duplicate_string(runtime_entry_id), 0, false });
        rb_function_emit(entry, (RbInstruction) { RB_OP_CALL_KNOWN, reference, 0, {0, 1, 1} });
        rb_function_emit(entry, (RbInstruction) { RB_OP_RETURN, 0, 0, {0, 1, 1} });
    } else if (!strcmp(kind, "stack-limit")) {
        rb_function_emit(entry, (RbInstruction) { RB_OP_PUSH_NULL, 0, 0, {0, 1, 1} });
        rb_function_emit(entry, (RbInstruction) { RB_OP_PUSH_NULL, 0, 0, {0, 1, 1} });
        rb_function_emit(entry, (RbInstruction) { RB_OP_PUSH_NULL, 0, 0, {0, 1, 1} });
        rb_function_emit(entry, (RbInstruction) { RB_OP_RETURN, 0, 0, {0, 1, 1} });
    } else {
        rb_function_emit(entry, (RbInstruction) { RB_OP_PUSH_NULL, 0, 0, {0, 1, 1} });
        rb_function_emit(entry, (RbInstruction) { RB_OP_RETURN, 0, 0, {0, 1, 1} });
        limits.instruction_limit = 0;
    }
    int result = rb_run_program_with_limits(program, false, &limits);
    rb_program_free(program);
    return result == 1 ? 0 : 1;
}

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    if (!strcmp(argv[1], "normal")) {
        if (argc != 3 || check_directory_name() || check_atomic_write(argv[2])) return 1;
        RbBuffer buffer = {0};
        rb_buffer_write(&buffer, "abc", 3);
        if (buffer.length != 3 || memcmp(buffer.data, "abc", 3)) return 1;
        rb_buffer_free(&buffer);
        return 0;
    }
    if (argc != 2) return 2;
    if (!strcmp(argv[1], "overflow-add")) {
        (void)rb_checked_add_size(SIZE_MAX, 1);
        return 3;
    }
    if (!strcmp(argv[1], "overflow-array")) {
        free(rb_allocate_array(SIZE_MAX, 2));
        return 3;
    }
    if (!strcmp(argv[1], "oversized-buffer")) {
        RbBuffer buffer = {0};
        rb_buffer_write(&buffer, NULL, (size_t)RB_MAX_BUFFER_BYTES + 1U);
        return 3;
    }
    if (!strcmp(argv[1], "oversized-string")) {
        free(rb_duplicate_bytes("", (size_t)RB_MAX_STRING_BYTES + 1U));
        return 3;
    }
    if (!strcmp(argv[1], "oversized-runtime-array")) return check_oversized_runtime_array();
    if (!strcmp(argv[1], "instruction-limit") || !strcmp(argv[1], "call-depth-limit") || !strcmp(argv[1], "stack-limit") || !strcmp(argv[1], "invalid-limits")) return check_runtime_limit(argv[1]);
    return 2;
}
