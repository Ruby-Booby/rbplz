#include "rbplz_core.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static const char *program_id = "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA";
static const char *entry_id = "BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB";
static const char *other_id = "CCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCC";

static RbInstruction instruction(RbOpCode code, int32_t a, int32_t b) {
    return (RbInstruction) { code, a, b, {0, 1, 1} };
}

static void reset_code(RbFunction *function) {
    free(function->instructions);
    function->instructions = NULL;
    function->instruction_count = 0;
    function->instruction_capacity = 0;
    for (size_t i = 0; i < function->constant_count; i++) free(function->constants[i].text);
    free(function->constants);
    function->constants = NULL;
    function->constant_count = 0;
    function->constant_capacity = 0;
}

static RbProgram *make_program(void) {
    RbProgram *program = rb_allocate(sizeof(*program));
    program->program_id = rb_duplicate_string(program_id);
    program->entry_function_id = rb_duplicate_string(entry_id);
    program->function_count = program->function_capacity = 1;
    program->functions = rb_allocate_array(1, sizeof(*program->functions));
    RbFunction *entry = rb_function_create(entry_id, 0);
    rb_function_emit(entry, instruction(RB_OP_PUSH_NULL, 0, 0));
    rb_function_emit(entry, instruction(RB_OP_RETURN, 0, 0));
    program->functions[0] = entry;
    return program;
}

static int expect_invalid(RbProgram *program, const char *fragment) {
    char *error = NULL;
    bool accepted = rb_validate_program(program, &error);
    int failed = accepted || !error || !strstr(error, fragment);
    if (failed) fprintf(stderr, "expected rejection containing '%s', got: %s\n", fragment, accepted ? "accepted" : (error ? error : "no error"));
    free(error);
    rb_program_free(program);
    return failed;
}

static int targeted_tests(void) {
    char *error = NULL;
    RbProgram *program = make_program();
    if (!rb_validate_program(program, &error)) { fprintf(stderr, "valid baseline: %s\n", error ? error : "no error"); free(error); rb_program_free(program); return 1; }
    rb_program_free(program);

    program = make_program();
    program->functions[0]->instructions[0] = instruction(RB_OP_LOAD_LOCAL, 0, 0);
    if (expect_invalid(program, "invalid operands")) { fputs("invalid local case failed\n", stderr); return 1; }

    program = make_program();
    program->functions[0]->instructions[0] = instruction(RB_OP_JUMP, 99, 0);
    if (expect_invalid(program, "invalid operands")) { fputs("invalid jump case failed\n", stderr); return 1; }

    program = make_program();
    program->functions[0]->instructions[0] = instruction(RB_OP_POP, 0, 0);
    if (expect_invalid(program, "underflows")) { fputs("stack underflow case failed\n", stderr); return 1; }

    program = make_program();
    RbFunction *entry = program->functions[0];
    reset_code(entry);
    rb_function_emit(entry, instruction(RB_OP_PUSH_NULL, 0, 0));
    rb_function_emit(entry, instruction(RB_OP_JUMP_IF_FALSE, 5, 0));
    rb_function_emit(entry, instruction(RB_OP_PUSH_NULL, 0, 0));
    rb_function_emit(entry, instruction(RB_OP_PUSH_NULL, 0, 0));
    rb_function_emit(entry, instruction(RB_OP_JUMP, 7, 0));
    rb_function_emit(entry, instruction(RB_OP_PUSH_NULL, 0, 0));
    rb_function_emit(entry, instruction(RB_OP_JUMP, 7, 0));
    rb_function_emit(entry, instruction(RB_OP_RETURN, 0, 0));
    if (expect_invalid(program, "inconsistent stack depth")) { fputs("stack merge case failed\n", stderr); return 1; }

    program = make_program();
    entry = program->functions[0];
    reset_code(entry);
    int reference = rb_function_add_constant(entry, (RbConstant) { RB_CONSTANT_OPAQUE_ID, rb_duplicate_string(other_id), 0, false });
    rb_function_emit(entry, instruction(RB_OP_LOAD_FUNCTION, reference, 0));
    rb_function_emit(entry, instruction(RB_OP_RETURN, 0, 0));
    if (expect_invalid(program, "invalid operands")) { fputs("invalid function reference case failed\n", stderr); return 1; }

    program = make_program();
    entry = program->functions[0];
    reset_code(entry);
    int bad_integer = rb_function_add_constant(entry, (RbConstant) { RB_CONSTANT_INTEGER, rb_duplicate_string("12x"), 0, false });
    rb_function_emit(entry, instruction(RB_OP_PUSH_CONSTANT, bad_integer, 0));
    rb_function_emit(entry, instruction(RB_OP_RETURN, 0, 0));
    if (expect_invalid(program, "invalid integer")) { fputs("invalid integer case failed\n", stderr); return 1; }

    program = make_program();
    entry = program->functions[0];
    reset_code(entry);
    int bad_intrinsic = rb_function_add_constant(entry, (RbConstant) { RB_CONSTANT_STRING, rb_duplicate_string("untrusted_operation"), 0, false });
    rb_function_emit(entry, instruction(RB_OP_CALL_INTRINSIC, bad_intrinsic, 0));
    rb_function_emit(entry, instruction(RB_OP_RETURN, 0, 0));
    if (expect_invalid(program, "invalid operands")) { fputs("invalid intrinsic case failed\n", stderr); return 1; }

    program = make_program();
    program->functions[0]->instructions[0].source.line = 0;
    if (expect_invalid(program, "invalid source metadata")) { fputs("source metadata case failed\n", stderr); return 1; }

    program = make_program();
    program->functions[0]->instructions[0].a = 1;
    if (expect_invalid(program, "invalid operands")) { fputs("unused operand case failed\n", stderr); return 1; }

    program = make_program();
    program->functions = rb_reallocate_array(program->functions, 2, sizeof(*program->functions));
    program->function_count = program->function_capacity = 2;
    program->functions[1] = rb_function_create(entry_id, 0);
    rb_function_emit(program->functions[1], instruction(RB_OP_PUSH_NULL, 0, 0));
    rb_function_emit(program->functions[1], instruction(RB_OP_RETURN, 0, 0));
    if (expect_invalid(program, "duplicated or not in canonical order")) { fputs("duplicate function case failed\n", stderr); return 1; }

    program = make_program();
    program->functions[0]->parameter_count = 1;
    program->functions[0]->local_count = 1;
    if (expect_invalid(program, "entry function is missing or requires arguments")) { fputs("entry arity case failed\n", stderr); return 1; }

    program = make_program();
    entry = program->functions[0];
    reset_code(entry);
    reference = rb_function_add_constant(entry, (RbConstant) { RB_CONSTANT_OPAQUE_ID, rb_duplicate_string(other_id), 0, false });
    rb_function_emit(entry, instruction(RB_OP_CALL_KNOWN, reference, 0));
    rb_function_emit(entry, instruction(RB_OP_RETURN, 0, 0));
    program->functions = rb_reallocate_array(program->functions, 2, sizeof(*program->functions));
    program->function_count = program->function_capacity = 2;
    RbFunction *other = rb_function_create(other_id, 0);
    rb_function_emit(other, instruction(RB_OP_PUSH_NULL, 0, 0));
    rb_function_emit(other, instruction(RB_OP_RETURN, 0, 0));
    program->functions[1] = other;
    error = NULL;
    bool valid = rb_validate_program(program, &error);
    if (!valid) fprintf(stderr, "valid call case: %s\n", error ? error : "no error");
    free(error);
    rb_program_free(program);
    return valid ? 0 : 1;
}

static uint32_t next_random(uint32_t *state) {
    uint32_t value = *state;
    value ^= value << 13;
    value ^= value >> 17;
    value ^= value << 5;
    *state = value;
    return value;
}

static int decode_program_bytes(const uint8_t *data, size_t length, bool should_accept) {
    char *error = NULL;
    RbProgram *decoded = rb_decode_program(data, length, &error);
    bool accepted = decoded != NULL;
    rb_program_free(decoded);
    free(error);
    return accepted == should_accept ? 0 : 1;
}

static int fuzz_tests(int iterations) {
    RbProgram *program = make_program();
    RbBuffer image = {0};
    char *error = NULL;
    if (!rb_encode_program(program, &image, &error)) { free(error); rb_program_free(program); return 1; }
    if (decode_program_bytes(image.data, image.length, true)) { rb_buffer_free(&image); rb_program_free(program); return 1; }

    uint8_t *changed = rb_allocate(rb_checked_add_size(image.length, 1));
    memcpy(changed, image.data, image.length);
    changed[0] ^= 1;
    if (decode_program_bytes(changed, image.length, false)) return 1;
    memcpy(changed, image.data, image.length);
    changed[8] ^= 1;
    if (decode_program_bytes(changed, image.length, false)) return 1;
    memcpy(changed, image.data, image.length);
    changed[13] ^= (uint8_t)'A';
    if (decode_program_bytes(changed, image.length, false)) return 1;
    memcpy(changed, image.data, image.length);
    changed[image.length] = 0;
    if (decode_program_bytes(changed, image.length + 1, false)) return 1;
    for (size_t length = 0; length < image.length; length++) if (decode_program_bytes(image.data, length, false)) return 1;

    uint32_t random = 0x5242504cU;
    for (int iteration = 0; iteration < iterations; iteration++) {
        size_t length = image.length;
        memcpy(changed, image.data, length);
        unsigned flips = 1U + next_random(&random) % 8U;
        for (unsigned flip = 0; flip < flips; flip++) {
            size_t position = (size_t)(next_random(&random) % (uint32_t)length);
            changed[position] ^= (uint8_t)(1U << (next_random(&random) % 8U));
        }
        if ((next_random(&random) & 7U) == 0) length = (size_t)(next_random(&random) % (uint32_t)(image.length + 1));
        (void)decode_program_bytes(changed, length, false);
    }

    RbBuffer update = {0};
    RbFunction *updates[] = { program->functions[0] };
    char *expected = rb_function_fingerprint(program->functions[0]);
    const char *expected_fingerprints[] = { expected };
    if (!rb_encode_update(program->program_id, updates, expected_fingerprints, 1, &update, &error)) return 1;
    uint8_t *update_changed = rb_allocate(update.length);
    for (int iteration = 0; iteration < iterations; iteration++) {
        size_t length = update.length;
        memcpy(update_changed, update.data, length);
        unsigned flips = 1U + next_random(&random) % 8U;
        for (unsigned flip = 0; flip < flips; flip++) {
            size_t position = (size_t)(next_random(&random) % (uint32_t)length);
            update_changed[position] ^= (uint8_t)(1U << (next_random(&random) % 8U));
        }
        if ((next_random(&random) & 7U) == 0) length = (size_t)(next_random(&random) % (uint32_t)(update.length + 1));
        char *decoded_id = NULL, *decode_error = NULL;
        RbFunction **decoded_functions = NULL;
        char **decoded_fingerprints = NULL;
        size_t decoded_count = 0;
        if (rb_decode_update(update_changed, length, &decoded_id, &decoded_functions, &decoded_fingerprints, &decoded_count, &decode_error)) {
            for (size_t i = 0; i < decoded_count; i++) { rb_function_release(decoded_functions[i]); free(decoded_fingerprints[i]); }
            free(decoded_functions);
            free(decoded_fingerprints);
            free(decoded_id);
        }
        free(decode_error);
    }

    free(update_changed);
    free(expected);
    rb_buffer_free(&update);
    free(changed);
    rb_buffer_free(&image);
    rb_program_free(program);
    return 0;
}

static int decode_file(const char *path) {
    size_t length = 0;
    uint8_t *data = rb_read_file(path, &length);
    if (!data) return 1;
    int result = decode_program_bytes(data, length, true);
    free(data);
    return result;
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "targeted")) return targeted_tests();
    if (argc == 3 && !strcmp(argv[1], "fuzz")) return fuzz_tests(atoi(argv[2]));
    if (argc == 3 && !strcmp(argv[1], "decode")) return decode_file(argv[2]);
    return 2;
}
