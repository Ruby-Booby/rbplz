#ifndef RBPLZ_CORE_H
#define RBPLZ_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef _WIN32
#define RB_PATH_SEPARATOR '\\'
#else
#define RB_PATH_SEPARATOR '/'
#endif

#define RB_MAX_ALLOCATION_BYTES (512U * 1024U * 1024U)
#define RB_MAX_BUFFER_BYTES (256U * 1024U * 1024U)
#define RB_MAX_FILE_BYTES (256U * 1024U * 1024U)
#define RB_MAX_STRING_BYTES (64U * 1024U * 1024U)
#define RB_MAX_ARRAY_ITEMS 1000000U
#define RB_MAX_STACK_ITEMS 1000000U
#define RB_MAX_VARIABLES 1000000U
#define RB_MAX_FUNCTIONS 100000U
#define RB_MAX_CONSTANTS 1000000U
#define RB_MAX_INSTRUCTIONS 10000000U
#define RB_MAX_SOURCE_FILES 4096U
#define RB_MAX_SOURCE_TOKENS 1000000U
#define RB_MAX_DIAGNOSTICS 1000U
#define RB_DEFAULT_SOURCE_BYTES (16U * 1024U * 1024U)
#define RB_DEFAULT_TOTAL_SOURCE_BYTES (64U * 1024U * 1024U)
#define RB_DEFAULT_PARSE_DEPTH 256U
#define RB_DEFAULT_IMPORT_DEPTH 64U
#define RB_DEFAULT_EXECUTION_INSTRUCTIONS 100000000ULL
#define RB_DEFAULT_CALL_DEPTH 1024U

typedef enum RbOpCode {
    RB_OP_PUSH_CONSTANT,
    RB_OP_PUSH_NULL,
    RB_OP_LOAD_LOCAL,
    RB_OP_STORE_LOCAL,
    RB_OP_LOAD_GLOBAL,
    RB_OP_STORE_GLOBAL,
    RB_OP_LOAD_FUNCTION,
    RB_OP_POP,
    RB_OP_ADD,
    RB_OP_SUBTRACT,
    RB_OP_MULTIPLY,
    RB_OP_DIVIDE,
    RB_OP_CONCAT,
    RB_OP_NEGATE,
    RB_OP_LESS,
    RB_OP_GREATER,
    RB_OP_LESS_EQUAL,
    RB_OP_GREATER_EQUAL,
    RB_OP_EQUAL,
    RB_OP_NOT_EQUAL,
    RB_OP_AND,
    RB_OP_OR,
    RB_OP_NOT,
    RB_OP_MAKE_ARRAY,
    RB_OP_MAKE_RANGE,
    RB_OP_GET_INDEX,
    RB_OP_SET_INDEX_SLOT,
    RB_OP_LENGTH,
    RB_OP_CALL_KNOWN,
    RB_OP_CALL_DYNAMIC,
    RB_OP_PRINT,
    RB_OP_SPLIT_SLOT,
    RB_OP_SPLIT_SLOT_AT,
    RB_OP_JUMP,
    RB_OP_JUMP_IF_FALSE,
    RB_OP_RETURN,
    RB_OP_CALL_INTRINSIC
} RbOpCode;

typedef enum RbConstantKind {
    RB_CONSTANT_INTEGER,
    RB_CONSTANT_FLOAT,
    RB_CONSTANT_STRING,
    RB_CONSTANT_BOOLEAN,
    RB_CONSTANT_OPAQUE_ID
} RbConstantKind;

typedef struct RbSourcePoint {
    int32_t file_id;
    int32_t line;
    int32_t column;
} RbSourcePoint;

typedef struct RbConstant {
    RbConstantKind kind;
    char *text;
    double number;
    bool boolean;
} RbConstant;

typedef struct RbInstruction {
    RbOpCode code;
    int32_t a;
    int32_t b;
    RbSourcePoint source;
} RbInstruction;

typedef struct RbFunction {
    char *id;
    int32_t parameter_count;
    int32_t local_count;
    RbConstant *constants;
    size_t constant_count;
    size_t constant_capacity;
    RbInstruction *instructions;
    size_t instruction_count;
    size_t instruction_capacity;
    int reference_count;
} RbFunction;

typedef struct RbProgram {
    char *program_id;
    char *entry_function_id;
    int32_t global_count;
    RbFunction **functions;
    size_t function_count;
    size_t function_capacity;
} RbProgram;

typedef struct RbBuffer {
    uint8_t *data;
    size_t length;
    size_t capacity;
    size_t position;
} RbBuffer;

typedef struct RbStringList {
    char **items;
    size_t count;
    size_t capacity;
} RbStringList;

typedef struct RbDiagnostic {
    char *path;
    int file_id;
    int line;
    int column;
    char *message;
} RbDiagnostic;

typedef struct RbDiagnosticList {
    RbDiagnostic *items;
    size_t count;
    size_t capacity;
} RbDiagnosticList;

typedef struct RbCompilation {
    RbProgram *program;
    RbStringList source_files;
    RbDiagnosticList diagnostics;
    void *internal;
} RbCompilation;

typedef struct RbCompileOptions {
    const char *import_root;
    size_t max_source_bytes;
    size_t max_total_source_bytes;
    uint32_t max_parse_depth;
    uint32_t max_import_depth;
} RbCompileOptions;

typedef struct RbRuntimeLimits {
    uint64_t instruction_limit;
    uint32_t call_depth_limit;
    uint32_t stack_item_limit;
} RbRuntimeLimits;

void *rb_allocate(size_t size);
void *rb_reallocate(void *pointer, size_t size);
void *rb_allocate_array(size_t count, size_t element_size);
void *rb_reallocate_array(void *pointer, size_t count, size_t element_size);
size_t rb_checked_add_size(size_t left, size_t right);
size_t rb_grow_capacity(size_t current, size_t required, size_t minimum);
char *rb_duplicate_string(const char *text);
char *rb_duplicate_bytes(const char *text, size_t length);
char *rb_format(const char *format, ...);
bool rb_string_equal(const char *left, const char *right);
bool rb_string_equal_path(const char *left, const char *right);
char *rb_full_path(const char *path);
char *rb_canonical_existing_path(const char *path);
char *rb_directory_name(const char *path);
char *rb_join_path(const char *left, const char *right);
uint8_t *rb_read_file(const char *path, size_t *length);
uint8_t *rb_read_file_limited(const char *path, size_t maximum, size_t *length);
bool rb_write_file(const char *path, const uint8_t *data, size_t length);
bool rb_make_parent_directories(const char *path);
uint64_t rb_file_timestamp(const char *path);
void rb_sleep_milliseconds(unsigned milliseconds);

void rb_buffer_free(RbBuffer *buffer);
void rb_buffer_write(RbBuffer *buffer, const void *data, size_t length);
void rb_buffer_write_u8(RbBuffer *buffer, uint8_t value);
void rb_buffer_write_i32(RbBuffer *buffer, int32_t value);
void rb_buffer_write_i64(RbBuffer *buffer, int64_t value);
void rb_buffer_write_f64(RbBuffer *buffer, double value);
void rb_buffer_write_7bit(RbBuffer *buffer, uint32_t value);
void rb_buffer_write_string(RbBuffer *buffer, const char *text);
bool rb_buffer_read(RbBuffer *buffer, void *output, size_t length);
bool rb_buffer_read_u8(RbBuffer *buffer, uint8_t *value);
bool rb_buffer_read_i32(RbBuffer *buffer, int32_t *value);
bool rb_buffer_read_f64(RbBuffer *buffer, double *value);
bool rb_buffer_read_7bit(RbBuffer *buffer, uint32_t *value);
bool rb_buffer_read_string(RbBuffer *buffer, char **value);

void rb_sha256(const uint8_t *data, size_t length, uint8_t output[32]);
char *rb_opaque_id(const char *text);
int rb_intrinsic_arity(const char *name);
bool rb_parse_update_token(const char *text, uint8_t output[32]);
bool rb_constant_time_equal(const uint8_t *left, const uint8_t *right, size_t length);
void rb_update_endpoint_tag(const char *program_id, const uint8_t token[32], char output[33]);

RbFunction *rb_function_create(const char *id, int parameter_count);
void rb_function_retain(RbFunction *function);
void rb_function_release(RbFunction *function);
int rb_function_add_constant(RbFunction *function, RbConstant constant);
int rb_function_emit(RbFunction *function, RbInstruction instruction);
void rb_program_free(RbProgram *program);
RbFunction *rb_program_find_function(const RbProgram *program, const char *id);

bool rb_encode_program(const RbProgram *program, RbBuffer *output, char **error);
RbProgram *rb_decode_program(const uint8_t *data, size_t length, char **error);
bool rb_validate_program(const RbProgram *program, char **error);
bool rb_validate_function(const RbProgram *program, const RbFunction *function, char **error);
bool rb_encode_update(const char *program_id, RbFunction **functions, const char *const *expected_fingerprints, size_t count, RbBuffer *output, char **error);
bool rb_decode_update(const uint8_t *data, size_t length, char **program_id, RbFunction ***functions, char ***expected_fingerprints, size_t *count, char **error);
char *rb_function_fingerprint(const RbFunction *function);

RbCompilation rb_compile_file(const char *main_path);
RbCompilation rb_compile_file_with_options(const char *main_path, const RbCompileOptions *options);
void rb_compilation_free(RbCompilation *compilation);
void rb_print_diagnostics(const RbDiagnosticList *diagnostics);

int rb_run_program(RbProgram *program, bool enable_hot_reload);
int rb_run_program_with_limits(RbProgram *program, bool enable_hot_reload, const RbRuntimeLimits *limits);

#endif
