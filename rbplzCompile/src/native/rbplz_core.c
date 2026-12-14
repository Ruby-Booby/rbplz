#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
#endif

#include "rbplz_core.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

static const uint8_t rb_image_mask[32] = {
    0xf6, 0x18, 0xf6, 0x74, 0x92, 0xb9, 0x57, 0x83,
    0x9b, 0xfd, 0x8b, 0x3d, 0xd5, 0xe8, 0xa9, 0xb6,
    0x32, 0xfc, 0x7d, 0x1a, 0x2c, 0xdc, 0x14, 0x6a,
    0xa8, 0x3c, 0x7e, 0x15, 0x75, 0xdf, 0x08, 0x24
};

static void rb_allocation_failure(void) {
    fputs("rbplz: memory size limit exceeded or allocation failed.\n", stderr);
    exit(1);
}

void *rb_allocate(size_t size) {
    if (size > RB_MAX_ALLOCATION_BYTES) rb_allocation_failure();
    void *result = calloc(1, size == 0 ? 1 : size);
    if (!result) rb_allocation_failure();
    return result;
}

void *rb_reallocate(void *pointer, size_t size) {
    if (size > RB_MAX_ALLOCATION_BYTES) rb_allocation_failure();
    void *result = realloc(pointer, size == 0 ? 1 : size);
    if (!result) rb_allocation_failure();
    return result;
}

size_t rb_checked_add_size(size_t left, size_t right) {
    if (left > SIZE_MAX - right) rb_allocation_failure();
    return left + right;
}

static size_t rb_checked_multiply_size(size_t left, size_t right) {
    if (left && right > SIZE_MAX / left) rb_allocation_failure();
    return left * right;
}

void *rb_allocate_array(size_t count, size_t element_size) {
    return rb_allocate(rb_checked_multiply_size(count, element_size));
}

void *rb_reallocate_array(void *pointer, size_t count, size_t element_size) {
    return rb_reallocate(pointer, rb_checked_multiply_size(count, element_size));
}

size_t rb_grow_capacity(size_t current, size_t required, size_t minimum) {
    if (required > RB_MAX_ALLOCATION_BYTES) rb_allocation_failure();
    size_t capacity = current ? current : minimum;
    while (capacity < required) {
        if (capacity > RB_MAX_ALLOCATION_BYTES / 2) { capacity = required; break; }
        capacity *= 2;
    }
    return capacity;
}

char *rb_duplicate_bytes(const char *text, size_t length) {
    if (length > RB_MAX_STRING_BYTES) rb_allocation_failure();
    char *result = rb_allocate(rb_checked_add_size(length, 1));
    if (length) memcpy(result, text, length);
    result[length] = '\0';
    return result;
}

char *rb_duplicate_string(const char *text) {
    return rb_duplicate_bytes(text ? text : "", text ? strlen(text) : 0);
}

char *rb_format(const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    va_list copy;
    va_copy(copy, arguments);
    int length = vsnprintf(NULL, 0, format, copy);
    va_end(copy);
    if (length < 0) {
        va_end(arguments);
        return rb_duplicate_string("Formatting failed.");
    }
    size_t size = rb_checked_add_size((size_t)length, 1);
    if ((size_t)length > RB_MAX_STRING_BYTES) rb_allocation_failure();
    char *result = rb_allocate(size);
    vsnprintf(result, size, format, arguments);
    va_end(arguments);
    return result;
}

bool rb_string_equal(const char *left, const char *right) {
    return left && right && strcmp(left, right) == 0;
}

bool rb_string_equal_path(const char *left, const char *right) {
#ifdef _WIN32
    return left && right && _stricmp(left, right) == 0;
#else
    return rb_string_equal(left, right);
#endif
}

char *rb_full_path(const char *path) {
#ifdef _WIN32
    char *buffer = rb_allocate(32768);
    if (!_fullpath(buffer, path, 32768)) {
        free(buffer);
        return NULL;
    }
    return buffer;
#else
    char resolved[4096];
    if (path[0] == '/') return rb_duplicate_string(path);
    if (!getcwd(resolved, sizeof(resolved))) return NULL;
    return rb_join_path(resolved, path);
#endif
}

char *rb_canonical_existing_path(const char *path) {
#ifdef _WIN32
    DWORD attributes = GetFileAttributesA(path);
    if (attributes == INVALID_FILE_ATTRIBUTES) return NULL;
    DWORD flags = (attributes & FILE_ATTRIBUTE_DIRECTORY) ? FILE_FLAG_BACKUP_SEMANTICS : 0;
    HANDLE handle = CreateFileA(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL, OPEN_EXISTING, flags, NULL);
    if (handle == INVALID_HANDLE_VALUE) return NULL;
    char *result = rb_allocate(32768);
    DWORD length = GetFinalPathNameByHandleA(handle, result, 32768, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    CloseHandle(handle);
    if (!length || length >= 32768) { free(result); return NULL; }
    if (length >= 8 && !memcmp(result, "\\\\?\\UNC\\", 8)) {
        memmove(result + 2, result + 8, (size_t)length - 7);
        result[0] = '\\'; result[1] = '\\';
    } else if (length >= 4 && !memcmp(result, "\\\\?\\", 4)) {
        memmove(result, result + 4, (size_t)length - 3);
    }
    return result;
#else
    return realpath(path, NULL);
#endif
}

char *rb_directory_name(const char *path) {
    const char *slash = strrchr(path, '/');
    const char *backslash = strrchr(path, '\\');
    const char *last = slash;
    if (!last || (backslash && backslash > last)) last = backslash;
    if (!last) return rb_duplicate_string(".");
    if (last == path) return rb_duplicate_bytes(path, 1);
    return rb_duplicate_bytes(path, (size_t)(last - path));
}

char *rb_join_path(const char *left, const char *right) {
    if (!left || !*left) return rb_duplicate_string(right);
#ifdef _WIN32
    if ((strlen(right) > 2 && right[1] == ':') || right[0] == '/' || right[0] == '\\') return rb_full_path(right);
#else
    if (right[0] == '/') return rb_duplicate_string(right);
#endif
    size_t left_length = strlen(left);
    size_t right_length = strlen(right);
    bool separator = left[left_length - 1] != '/' && left[left_length - 1] != '\\';
    size_t result_size = rb_checked_add_size(rb_checked_add_size(left_length, right_length), separator ? 2 : 1);
    char *result = rb_allocate(result_size);
    memcpy(result, left, left_length);
    if (separator) result[left_length++] = RB_PATH_SEPARATOR;
    memcpy(result + left_length, right, right_length + 1);
    return result;
}

uint8_t *rb_read_file_limited(const char *path, size_t maximum, size_t *length) {
    *length = 0;
    if (!maximum || maximum > RB_MAX_FILE_BYTES) return NULL;
    FILE *file = fopen(path, "rb");
    if (!file) return NULL;
    if (fseek(file, 0, SEEK_END) != 0) { fclose(file); return NULL; }
    long end = ftell(file);
    if (end < 0 || (uint64_t)end > maximum || fseek(file, 0, SEEK_SET) != 0) { fclose(file); return NULL; }
    uint8_t *data = rb_allocate(rb_checked_add_size((size_t)end, 1));
    size_t read = fread(data, 1, (size_t)end, file);
    int close_result = fclose(file);
    if (read != (size_t)end || close_result != 0) { free(data); return NULL; }
    data[read] = 0;
    *length = read;
    return data;
}

uint8_t *rb_read_file(const char *path, size_t *length) {
    return rb_read_file_limited(path, RB_MAX_FILE_BYTES, length);
}

bool rb_make_parent_directories(const char *path) {
    char *parent = rb_directory_name(path);
    size_t length = strlen(parent);
    for (size_t i = 1; i <= length; i++) {
        if (i < length && parent[i] != '/' && parent[i] != '\\') continue;
        char saved = parent[i];
        parent[i] = '\0';
        if (*parent && !(i == 2 && parent[1] == ':')) {
#ifdef _WIN32
            if (!CreateDirectoryA(parent, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) { free(parent); return false; }
#else
            if (mkdir(parent, 0755) != 0 && errno != EEXIST) { free(parent); return false; }
#endif
        }
        parent[i] = saved;
    }
    free(parent);
    return true;
}

bool rb_write_file(const char *path, const uint8_t *data, size_t length) {
    if (!rb_make_parent_directories(path)) return false;
    static atomic_uint temporary_counter;
    unsigned counter = atomic_fetch_add_explicit(&temporary_counter, 1, memory_order_relaxed);
#ifdef _WIN32
    unsigned long process_id = GetCurrentProcessId();
#else
    unsigned long process_id = (unsigned long)getpid();
#endif
    char *temporary = rb_format("%s.rbplz-tmp-%lu-%u", path, process_id, counter);
    FILE *file = fopen(temporary, "wb");
    if (!file) { free(temporary); return false; }
    bool wrote = fwrite(data, 1, length, file) == length;
    bool flushed = wrote && fflush(file) == 0;
    bool closed = fclose(file) == 0;
    bool replaced = false;
    if (wrote && flushed && closed) {
#ifdef _WIN32
        replaced = MoveFileExA(temporary, path, MOVEFILE_REPLACE_EXISTING) != 0;
#else
        replaced = rename(temporary, path) == 0;
#endif
    }
    if (!replaced) remove(temporary);
    free(temporary);
    return replaced;
}

uint64_t rb_file_timestamp(const char *path) {
    struct stat status;
    if (stat(path, &status) != 0) return 0;
    return (uint64_t)status.st_mtime;
}

void rb_sleep_milliseconds(unsigned milliseconds) {
#ifdef _WIN32
    Sleep(milliseconds);
#else
    struct timespec delay = { (time_t)(milliseconds / 1000U), (long)(milliseconds % 1000U) * 1000000L };
    nanosleep(&delay, NULL);
#endif
}

void rb_buffer_free(RbBuffer *buffer) {
    free(buffer->data);
    memset(buffer, 0, sizeof(*buffer));
}

void rb_buffer_write(RbBuffer *buffer, const void *data, size_t length) {
    size_t required = rb_checked_add_size(buffer->length, length);
    if (required > RB_MAX_BUFFER_BYTES) rb_allocation_failure();
    if (required > buffer->capacity) {
        size_t capacity = rb_grow_capacity(buffer->capacity, required, 256);
        buffer->data = rb_reallocate(buffer->data, capacity);
        buffer->capacity = capacity;
    }
    memcpy(buffer->data + buffer->length, data, length);
    buffer->length = required;
}

void rb_buffer_write_u8(RbBuffer *buffer, uint8_t value) { rb_buffer_write(buffer, &value, 1); }
void rb_buffer_write_i32(RbBuffer *buffer, int32_t value) { rb_buffer_write(buffer, &value, 4); }
void rb_buffer_write_i64(RbBuffer *buffer, int64_t value) { rb_buffer_write(buffer, &value, 8); }
void rb_buffer_write_f64(RbBuffer *buffer, double value) { rb_buffer_write(buffer, &value, 8); }

void rb_buffer_write_7bit(RbBuffer *buffer, uint32_t value) {
    while (value >= 0x80) {
        rb_buffer_write_u8(buffer, (uint8_t)(value | 0x80));
        value >>= 7;
    }
    rb_buffer_write_u8(buffer, (uint8_t)value);
}

void rb_buffer_write_string(RbBuffer *buffer, const char *text) {
    size_t length = strlen(text);
    if (length > UINT32_MAX) return;
    rb_buffer_write_7bit(buffer, (uint32_t)length);
    rb_buffer_write(buffer, text, length);
}

bool rb_buffer_read(RbBuffer *buffer, void *output, size_t length) {
    if (buffer->position > buffer->length || length > buffer->length - buffer->position) return false;
    memcpy(output, buffer->data + buffer->position, length);
    buffer->position += length;
    return true;
}

bool rb_buffer_read_u8(RbBuffer *buffer, uint8_t *value) { return rb_buffer_read(buffer, value, 1); }
bool rb_buffer_read_i32(RbBuffer *buffer, int32_t *value) { return rb_buffer_read(buffer, value, 4); }
bool rb_buffer_read_f64(RbBuffer *buffer, double *value) { return rb_buffer_read(buffer, value, 8); }

bool rb_buffer_read_7bit(RbBuffer *buffer, uint32_t *value) {
    uint32_t result = 0;
    for (int shift = 0; shift < 35; shift += 7) {
        uint8_t next;
        if (!rb_buffer_read_u8(buffer, &next)) return false;
        if (shift == 28 && (next & 0xf0U)) return false;
        result |= (uint32_t)(next & 0x7f) << shift;
        if (!(next & 0x80)) {
            if (shift && !(next & 0x7f)) return false;
            *value = result;
            return true;
        }
    }
    return false;
}

bool rb_buffer_read_string(RbBuffer *buffer, char **value) {
    uint32_t length;
    if (!rb_buffer_read_7bit(buffer, &length) || length > RB_MAX_STRING_BYTES || buffer->position > buffer->length || length > buffer->length - buffer->position) return false;
    if (memchr(buffer->data + buffer->position, 0, length)) return false;
    *value = rb_duplicate_bytes((char *)buffer->data + buffer->position, length);
    buffer->position += length;
    return true;
}

typedef struct RbSha256State {
    uint32_t h[8];
    uint8_t block[64];
    size_t used;
    uint64_t bits;
} RbSha256State;

static uint32_t rb_rotate_right(uint32_t value, unsigned count) { return (value >> count) | (value << (32 - count)); }

static void rb_sha256_block(RbSha256State *state, const uint8_t block[64]) {
    static const uint32_t constants[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
    };
    uint32_t words[64];
    for (int i = 0; i < 16; i++) words[i] = ((uint32_t)block[i*4] << 24) | ((uint32_t)block[i*4+1] << 16) | ((uint32_t)block[i*4+2] << 8) | block[i*4+3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rb_rotate_right(words[i-15],7) ^ rb_rotate_right(words[i-15],18) ^ (words[i-15] >> 3);
        uint32_t s1 = rb_rotate_right(words[i-2],17) ^ rb_rotate_right(words[i-2],19) ^ (words[i-2] >> 10);
        words[i] = words[i-16] + s0 + words[i-7] + s1;
    }
    uint32_t a=state->h[0],b=state->h[1],c=state->h[2],d=state->h[3],e=state->h[4],f=state->h[5],g=state->h[6],h=state->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t s1=rb_rotate_right(e,6)^rb_rotate_right(e,11)^rb_rotate_right(e,25);
        uint32_t choice=(e&f)^((~e)&g);
        uint32_t temp1=h+s1+choice+constants[i]+words[i];
        uint32_t s0=rb_rotate_right(a,2)^rb_rotate_right(a,13)^rb_rotate_right(a,22);
        uint32_t majority=(a&b)^(a&c)^(b&c);
        uint32_t temp2=s0+majority;
        h=g; g=f; f=e; e=d+temp1; d=c; c=b; b=a; a=temp1+temp2;
    }
    state->h[0]+=a;state->h[1]+=b;state->h[2]+=c;state->h[3]+=d;state->h[4]+=e;state->h[5]+=f;state->h[6]+=g;state->h[7]+=h;
}

void rb_sha256(const uint8_t *data, size_t length, uint8_t output[32]) {
    RbSha256State state = {{0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19},{0},0,0};
    state.bits = (uint64_t)length * 8;
    while (length) {
        size_t take = 64 - state.used;
        if (take > length) take = length;
        memcpy(state.block + state.used, data, take);
        state.used += take; data += take; length -= take;
        if (state.used == 64) { rb_sha256_block(&state, state.block); state.used = 0; }
    }
    state.block[state.used++] = 0x80;
    if (state.used > 56) { while (state.used < 64) state.block[state.used++] = 0; rb_sha256_block(&state, state.block); state.used = 0; }
    while (state.used < 56) state.block[state.used++] = 0;
    for (int i = 7; i >= 0; i--) state.block[state.used++] = (uint8_t)(state.bits >> (i * 8));
    rb_sha256_block(&state, state.block);
    for (int i = 0; i < 8; i++) { output[i*4]=(uint8_t)(state.h[i]>>24);output[i*4+1]=(uint8_t)(state.h[i]>>16);output[i*4+2]=(uint8_t)(state.h[i]>>8);output[i*4+3]=(uint8_t)state.h[i]; }
}

char *rb_opaque_id(const char *text) {
    uint8_t digest[32];
    rb_sha256((const uint8_t *)text, strlen(text), digest);
    static const char hex[] = "0123456789ABCDEF";
    char *result = rb_allocate(33);
    for (int i = 0; i < 16; i++) { result[i*2]=hex[digest[i]>>4]; result[i*2+1]=hex[digest[i]&15]; }
    return result;
}

typedef struct RbIntrinsic { const char *name; int arity; } RbIntrinsic;

static const RbIntrinsic rb_intrinsics[] = {
    {"agent_log",2}, {"agent_message",0}, {"agent_should_stop",0}, {"agent_reload_requested",0}, {"agent_cycle",0}, {"agent_wait",1},
    {"goal_record",3}, {"corpus_refresh",0}, {"corpus_sync_tor",0}, {"corpus_retrieve",2}, {"curriculum_try",1}, {"curriculum_info",0},
    {"competence_guidance",1}, {"optimizer_resume",2}, {"model_ensure",5}, {"model_clone",2}, {"model_train",4}, {"model_eval",3},
    {"model_test",1}, {"model_promote",2}, {"model_grow",5}, {"model_generate",4}, {"model_info",1}, {"attention_ensure",6},
    {"attention_clone",2}, {"attention_train",4}, {"attention_eval",3}, {"attention_test",1}, {"attention_promote",2}, {"attention_grow",6},
    {"attention_generate",4}, {"attention_info",1}, {"gpu_ensure",0}, {"gpu_train",1}, {"gpu_generate",3}, {"gpu_info",0},
    {"gpu_qualify",0}, {"gpu_editing_ready",0}, {"workspace_read",1}, {"workspace_write",2}, {"workspace_list",2}, {"rbplz_check",1},
    {"candidate_stage",2}, {"candidate_test",1}, {"candidate_promote",1}, {"patch_context",3}, {"patch_stage",1}, {"patch_test",1},
    {"patch_promote",1}, {"patch_result",1}, {"tor_fetch",2}
};

int rb_intrinsic_arity(const char *name) {
    for (size_t i = 0; i < sizeof(rb_intrinsics) / sizeof(rb_intrinsics[0]); i++) if (!strcmp(rb_intrinsics[i].name, name)) return rb_intrinsics[i].arity;
    return -1;
}

bool rb_parse_update_token(const char *text, uint8_t output[32]) {
    if (!text || strlen(text) != 64) return false;
    for (size_t i = 0; i < 32; i++) {
        unsigned value = 0;
        for (size_t j = 0; j < 2; j++) {
            unsigned char ch = (unsigned char)text[i * 2 + j];
            unsigned digit = ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10U : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10U : 16U;
            if (digit > 15U) return false;
            value = value * 16U + digit;
        }
        output[i] = (uint8_t)value;
    }
    return true;
}

bool rb_constant_time_equal(const uint8_t *left, const uint8_t *right, size_t length) {
    uint8_t difference = 0;
    for (size_t i = 0; i < length; i++) difference |= left[i] ^ right[i];
    return difference == 0;
}

void rb_update_endpoint_tag(const char *program_id, const uint8_t token[32], char output[33]) {
    RbBuffer material = {0};
    rb_buffer_write(&material, token, 32);
    rb_buffer_write(&material, program_id, strlen(program_id));
    uint8_t digest[32];
    rb_sha256(material.data, material.length, digest);
    rb_buffer_free(&material);
    static const char hex[] = "0123456789ABCDEF";
    for (size_t i = 0; i < 16; i++) { output[i * 2] = hex[digest[i] >> 4]; output[i * 2 + 1] = hex[digest[i] & 15]; }
    output[32] = 0;
    volatile uint8_t *clear = digest; for (size_t i = 0; i < sizeof(digest); i++) clear[i] = 0;
}

RbFunction *rb_function_create(const char *id, int parameter_count) {
    RbFunction *result = rb_allocate(sizeof(*result));
    result->id = rb_duplicate_string(id);
    result->parameter_count = parameter_count;
    result->reference_count = 1;
    return result;
}

void rb_function_retain(RbFunction *function) { if (function) function->reference_count++; }

void rb_function_release(RbFunction *function) {
    if (!function || --function->reference_count > 0) return;
    free(function->id);
    for (size_t i = 0; i < function->constant_count; i++) free(function->constants[i].text);
    free(function->constants);
    free(function->instructions);
    free(function);
}

int rb_function_add_constant(RbFunction *function, RbConstant constant) {
    if (function->constant_count >= RB_MAX_CONSTANTS) rb_allocation_failure();
    if (function->constant_count == function->constant_capacity) {
        function->constant_capacity = rb_grow_capacity(function->constant_capacity, rb_checked_add_size(function->constant_count, 1), 16);
        function->constants = rb_reallocate_array(function->constants, function->constant_capacity, sizeof(*function->constants));
    }
    function->constants[function->constant_count] = constant;
    return (int)function->constant_count++;
}

int rb_function_emit(RbFunction *function, RbInstruction instruction) {
    if (function->instruction_count >= RB_MAX_INSTRUCTIONS) rb_allocation_failure();
    if (function->instruction_count == function->instruction_capacity) {
        function->instruction_capacity = rb_grow_capacity(function->instruction_capacity, rb_checked_add_size(function->instruction_count, 1), 32);
        function->instructions = rb_reallocate_array(function->instructions, function->instruction_capacity, sizeof(*function->instructions));
    }
    function->instructions[function->instruction_count] = instruction;
    return (int)function->instruction_count++;
}

void rb_program_free(RbProgram *program) {
    if (!program) return;
    free(program->program_id);
    free(program->entry_function_id);
    for (size_t i = 0; i < program->function_count; i++) rb_function_release(program->functions[i]);
    free(program->functions);
    free(program);
}

RbFunction *rb_program_find_function(const RbProgram *program, const char *id) {
    for (size_t i = 0; i < program->function_count; i++) if (rb_string_equal(program->functions[i]->id, id)) return program->functions[i];
    return NULL;
}

static int rb_compare_function_ids(const void *left, const void *right) {
    const RbFunction *const *a = left;
    const RbFunction *const *b = right;
    return strcmp((*a)->id, (*b)->id);
}

static bool rb_validation_error(char **error, const char *format, ...) {
    if (error && !*error) {
        va_list arguments;
        va_start(arguments, format);
        va_list copy;
        va_copy(copy, arguments);
        int length = vsnprintf(NULL, 0, format, copy);
        va_end(copy);
        if (length >= 0) {
            *error = rb_allocate(rb_checked_add_size((size_t)length, 1));
            vsnprintf(*error, (size_t)length + 1, format, arguments);
        } else *error = rb_duplicate_string("Bytecode validation failed.");
        va_end(arguments);
    }
    return false;
}

static bool rb_valid_opaque_id(const char *text) {
    if (!text || strlen(text) != 32) return false;
    for (size_t i = 0; i < 32; i++) if (!isxdigit((unsigned char)text[i])) return false;
    return true;
}

static bool rb_valid_integer_text(const char *text) {
    if (!text || !*text) return false;
    if (*text == '-') text++;
    if (!*text) return false;
    for (; *text; text++) if (!isdigit((unsigned char)*text)) return false;
    return true;
}

static const RbFunction *rb_find_sorted_function(const RbProgram *program, const char *id) {
    size_t low = 0, high = program->function_count;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        int comparison = strcmp(program->functions[middle]->id, id);
        if (!comparison) return program->functions[middle];
        if (comparison < 0) low = middle + 1; else high = middle;
    }
    return NULL;
}

static bool rb_valid_constant_index(const RbFunction *function, int32_t index) {
    return index >= 0 && (size_t)index < function->constant_count;
}

static bool rb_valid_slot(const RbProgram *program, const RbFunction *function, int32_t encoded) {
    if (encoded >= 0) return encoded < function->local_count;
    int32_t global = ~encoded;
    return global >= 0 && global < program->global_count;
}

static bool rb_merge_stack_depth(int32_t *depths, int32_t *queue, size_t *queue_count, size_t target, int32_t depth, const RbFunction *function, char **error) {
    if (depths[target] < 0) {
        depths[target] = depth;
        queue[(*queue_count)++] = (int32_t)target;
        return true;
    }
    if (depths[target] != depth) return rb_validation_error(error, "Function %s has inconsistent stack depth at instruction %zu.", function->id, target);
    return true;
}

bool rb_validate_function(const RbProgram *program, const RbFunction *function, char **error) {
    if (error) *error = NULL;
    if (!program || !function || !rb_valid_opaque_id(function->id)) return rb_validation_error(error, "A function has an invalid identifier.");
    if (function->parameter_count < 0 || function->local_count < function->parameter_count || function->local_count > (int32_t)RB_MAX_VARIABLES)
        return rb_validation_error(error, "Function %s has invalid parameter or local counts.", function->id);
    if (!function->instruction_count || function->instruction_count > RB_MAX_INSTRUCTIONS || function->constant_count > RB_MAX_CONSTANTS)
        return rb_validation_error(error, "Function %s has invalid bytecode counts.", function->id);

    for (size_t i = 0; i < function->constant_count; i++) {
        const RbConstant *constant = &function->constants[i];
        if (constant->kind < RB_CONSTANT_INTEGER || constant->kind > RB_CONSTANT_OPAQUE_ID)
            return rb_validation_error(error, "Function %s constant %zu has an invalid kind.", function->id, i);
        if (constant->kind == RB_CONSTANT_INTEGER && (!constant->text || strlen(constant->text) > RB_MAX_STRING_BYTES || !rb_valid_integer_text(constant->text)))
            return rb_validation_error(error, "Function %s constant %zu has an invalid integer.", function->id, i);
        if (constant->kind == RB_CONSTANT_FLOAT && !isfinite(constant->number))
            return rb_validation_error(error, "Function %s constant %zu has a non-finite number.", function->id, i);
        if (constant->kind == RB_CONSTANT_STRING && (!constant->text || strlen(constant->text) > RB_MAX_STRING_BYTES))
            return rb_validation_error(error, "Function %s constant %zu has an invalid string.", function->id, i);
        if (constant->kind == RB_CONSTANT_OPAQUE_ID && !rb_valid_opaque_id(constant->text))
            return rb_validation_error(error, "Function %s constant %zu has an invalid function identifier.", function->id, i);
    }

    for (size_t i = 0; i < function->instruction_count; i++) {
        const RbInstruction *instruction = &function->instructions[i];
        if (instruction->code < RB_OP_PUSH_CONSTANT || instruction->code > RB_OP_CALL_INTRINSIC)
            return rb_validation_error(error, "Function %s instruction %zu has an invalid opcode.", function->id, i);
        if (instruction->source.file_id < 0 || instruction->source.line < 1 || instruction->source.column < 1)
            return rb_validation_error(error, "Function %s instruction %zu has invalid source metadata.", function->id, i);

        bool operands_valid = true;
        switch (instruction->code) {
            case RB_OP_PUSH_CONSTANT:
                operands_valid = rb_valid_constant_index(function, instruction->a) && instruction->b == 0;
                break;
            case RB_OP_PUSH_NULL: case RB_OP_POP: case RB_OP_ADD: case RB_OP_SUBTRACT: case RB_OP_MULTIPLY:
            case RB_OP_DIVIDE: case RB_OP_CONCAT: case RB_OP_NEGATE: case RB_OP_LESS: case RB_OP_GREATER:
            case RB_OP_LESS_EQUAL: case RB_OP_GREATER_EQUAL: case RB_OP_EQUAL: case RB_OP_NOT_EQUAL:
            case RB_OP_AND: case RB_OP_OR: case RB_OP_NOT: case RB_OP_MAKE_RANGE: case RB_OP_GET_INDEX:
            case RB_OP_LENGTH: case RB_OP_RETURN:
                operands_valid = instruction->a == 0 && instruction->b == 0;
                break;
            case RB_OP_LOAD_LOCAL: case RB_OP_STORE_LOCAL:
                operands_valid = instruction->a >= 0 && instruction->a < function->local_count && instruction->b == 0;
                break;
            case RB_OP_LOAD_GLOBAL: case RB_OP_STORE_GLOBAL:
                operands_valid = instruction->a >= 0 && instruction->a < program->global_count && instruction->b == 0;
                break;
            case RB_OP_LOAD_FUNCTION:
                operands_valid = rb_valid_constant_index(function, instruction->a) && instruction->b == 0
                    && function->constants[instruction->a].kind == RB_CONSTANT_OPAQUE_ID
                    && rb_find_sorted_function(program, function->constants[instruction->a].text);
                break;
            case RB_OP_MAKE_ARRAY:
                operands_valid = instruction->a >= 0 && (uint32_t)instruction->a <= RB_MAX_ARRAY_ITEMS && instruction->b == 0;
                break;
            case RB_OP_SET_INDEX_SLOT:
                operands_valid = rb_valid_slot(program, function, instruction->a) && instruction->b == 0;
                break;
            case RB_OP_CALL_KNOWN:
                if (rb_valid_constant_index(function, instruction->a) && function->constants[instruction->a].kind == RB_CONSTANT_OPAQUE_ID && instruction->b >= 0) {
                    const RbFunction *target = rb_find_sorted_function(program, function->constants[instruction->a].text);
                    operands_valid = target && target->parameter_count == instruction->b;
                } else operands_valid = false;
                break;
            case RB_OP_CALL_DYNAMIC: case RB_OP_PRINT:
                operands_valid = instruction->a >= 0 && (uint32_t)instruction->a <= RB_MAX_ARRAY_ITEMS && instruction->b == 0;
                break;
            case RB_OP_SPLIT_SLOT: case RB_OP_SPLIT_SLOT_AT:
                operands_valid = rb_valid_slot(program, function, instruction->a) && rb_valid_slot(program, function, instruction->b);
                break;
            case RB_OP_JUMP: case RB_OP_JUMP_IF_FALSE:
                operands_valid = instruction->a >= 0 && (size_t)instruction->a < function->instruction_count && instruction->b == 0;
                break;
            case RB_OP_CALL_INTRINSIC:
                operands_valid = rb_valid_constant_index(function, instruction->a) && function->constants[instruction->a].kind == RB_CONSTANT_STRING
                    && instruction->b >= 0 && rb_intrinsic_arity(function->constants[instruction->a].text) == instruction->b;
                break;
        }
        if (!operands_valid) return rb_validation_error(error, "Function %s instruction %zu has invalid operands.", function->id, i);
    }

    int32_t *depths = rb_allocate_array(function->instruction_count, sizeof(*depths));
    int32_t *queue = rb_allocate_array(function->instruction_count, sizeof(*queue));
    for (size_t i = 0; i < function->instruction_count; i++) depths[i] = -1;
    size_t queue_start = 0, queue_count = 1;
    depths[0] = 0; queue[0] = 0;
    while (queue_start < queue_count) {
        size_t index = (size_t)queue[queue_start++];
        const RbInstruction *instruction = &function->instructions[index];
        int32_t pops = 0, pushes = 0;
        switch (instruction->code) {
            case RB_OP_PUSH_CONSTANT: case RB_OP_PUSH_NULL: case RB_OP_LOAD_LOCAL: case RB_OP_LOAD_GLOBAL: case RB_OP_LOAD_FUNCTION: pushes = 1; break;
            case RB_OP_STORE_LOCAL: case RB_OP_STORE_GLOBAL: case RB_OP_POP: case RB_OP_JUMP_IF_FALSE: case RB_OP_RETURN: pops = 1; break;
            case RB_OP_ADD: case RB_OP_SUBTRACT: case RB_OP_MULTIPLY: case RB_OP_DIVIDE: case RB_OP_CONCAT:
            case RB_OP_LESS: case RB_OP_GREATER: case RB_OP_LESS_EQUAL: case RB_OP_GREATER_EQUAL: case RB_OP_EQUAL:
            case RB_OP_NOT_EQUAL: case RB_OP_AND: case RB_OP_OR: case RB_OP_MAKE_RANGE: case RB_OP_GET_INDEX: pops = 2; pushes = 1; break;
            case RB_OP_NEGATE: case RB_OP_NOT: case RB_OP_LENGTH: pops = 1; pushes = 1; break;
            case RB_OP_MAKE_ARRAY: pops = instruction->a; pushes = 1; break;
            case RB_OP_SET_INDEX_SLOT: pops = 2; break;
            case RB_OP_CALL_KNOWN: case RB_OP_CALL_INTRINSIC: pops = instruction->b; pushes = 1; break;
            case RB_OP_CALL_DYNAMIC: pops = instruction->a + 1; pushes = 1; break;
            case RB_OP_PRINT: pops = instruction->a; pushes = 1; break;
            case RB_OP_SPLIT_SLOT: case RB_OP_JUMP: break;
            case RB_OP_SPLIT_SLOT_AT: pops = 1; break;
        }
        int32_t depth = depths[index];
        if (depth < pops) { free(depths); free(queue); return rb_validation_error(error, "Function %s instruction %zu underflows the bytecode stack.", function->id, index); }
        int32_t next_depth = depth - pops + pushes;
        if (next_depth < 0 || (uint32_t)next_depth > RB_MAX_STACK_ITEMS) { free(depths); free(queue); return rb_validation_error(error, "Function %s instruction %zu exceeds the bytecode stack limit.", function->id, index); }

        bool valid_flow = true;
        if (instruction->code == RB_OP_RETURN) {
        } else if (instruction->code == RB_OP_JUMP) {
            valid_flow = rb_merge_stack_depth(depths, queue, &queue_count, (size_t)instruction->a, next_depth, function, error);
        } else if (instruction->code == RB_OP_JUMP_IF_FALSE) {
            valid_flow = rb_merge_stack_depth(depths, queue, &queue_count, (size_t)instruction->a, next_depth, function, error);
            if (valid_flow) {
                if (index + 1 >= function->instruction_count) valid_flow = rb_validation_error(error, "Function %s instruction %zu falls outside the function.", function->id, index);
                else valid_flow = rb_merge_stack_depth(depths, queue, &queue_count, index + 1, next_depth, function, error);
            }
        } else if (index + 1 >= function->instruction_count) valid_flow = rb_validation_error(error, "Function %s instruction %zu falls outside the function.", function->id, index);
        else valid_flow = rb_merge_stack_depth(depths, queue, &queue_count, index + 1, next_depth, function, error);
        if (!valid_flow) { free(depths); free(queue); return false; }
    }
    free(depths); free(queue);
    return true;
}

bool rb_validate_program(const RbProgram *program, char **error) {
    if (error) *error = NULL;
    if (!program || !rb_valid_opaque_id(program->program_id) || !rb_valid_opaque_id(program->entry_function_id))
        return rb_validation_error(error, "The program has an invalid identifier.");
    if (program->global_count < 0 || program->global_count > (int32_t)RB_MAX_VARIABLES || !program->function_count || program->function_count > RB_MAX_FUNCTIONS)
        return rb_validation_error(error, "The program has invalid global or function counts.");
    for (size_t i = 0; i < program->function_count; i++) {
        if (!program->functions[i] || !rb_valid_opaque_id(program->functions[i]->id)) return rb_validation_error(error, "The program contains an invalid function.");
        if (i && strcmp(program->functions[i - 1]->id, program->functions[i]->id) >= 0)
            return rb_validation_error(error, "Program functions are duplicated or not in canonical order.");
    }
    const RbFunction *entry = rb_find_sorted_function(program, program->entry_function_id);
    if (!entry || entry->parameter_count != 0) return rb_validation_error(error, "The program entry function is missing or requires arguments.");
    for (size_t i = 0; i < program->function_count; i++) if (!rb_validate_function(program, program->functions[i], error)) return false;
    return true;
}

static void rb_write_function(RbBuffer *buffer, const RbFunction *function) {
    rb_buffer_write_string(buffer, function->id);
    rb_buffer_write_i32(buffer, function->parameter_count);
    rb_buffer_write_i32(buffer, function->local_count);
    rb_buffer_write_i32(buffer, (int32_t)function->constant_count);
    for (size_t i = 0; i < function->constant_count; i++) {
        const RbConstant *constant = &function->constants[i];
        rb_buffer_write_u8(buffer, (uint8_t)constant->kind);
        if (constant->kind == RB_CONSTANT_INTEGER || constant->kind == RB_CONSTANT_STRING || constant->kind == RB_CONSTANT_OPAQUE_ID) rb_buffer_write_string(buffer, constant->text ? constant->text : "");
        else if (constant->kind == RB_CONSTANT_FLOAT) rb_buffer_write_f64(buffer, constant->number);
        else if (constant->kind == RB_CONSTANT_BOOLEAN) rb_buffer_write_u8(buffer, constant->boolean ? 1 : 0);
    }
    rb_buffer_write_i32(buffer, (int32_t)function->instruction_count);
    for (size_t i = 0; i < function->instruction_count; i++) {
        const RbInstruction *instruction = &function->instructions[i];
        rb_buffer_write_u8(buffer, (uint8_t)instruction->code);
        rb_buffer_write_i32(buffer, instruction->a);
        rb_buffer_write_i32(buffer, instruction->b);
        rb_buffer_write_i32(buffer, instruction->source.file_id);
        rb_buffer_write_i32(buffer, instruction->source.line);
        rb_buffer_write_i32(buffer, instruction->source.column);
    }
}

static RbFunction *rb_read_function(RbBuffer *buffer) {
    char *id = NULL;
    int32_t parameters, locals, constant_count, instruction_count;
    if (!rb_buffer_read_string(buffer, &id) || !rb_buffer_read_i32(buffer, &parameters) || !rb_buffer_read_i32(buffer, &locals) || !rb_buffer_read_i32(buffer, &constant_count)) { free(id); return NULL; }
    if (parameters < 0 || locals < parameters || locals > (int32_t)RB_MAX_VARIABLES || constant_count < 0 || constant_count > (int32_t)RB_MAX_CONSTANTS) { free(id); return NULL; }
    RbFunction *function = rb_function_create(id, parameters);
    free(id);
    function->local_count = locals;
    for (int32_t i = 0; i < constant_count; i++) {
        uint8_t kind;
        RbConstant constant = {0};
        if (!rb_buffer_read_u8(buffer, &kind) || kind > RB_CONSTANT_OPAQUE_ID) { rb_function_release(function); return NULL; }
        constant.kind = (RbConstantKind)kind;
        if (constant.kind == RB_CONSTANT_INTEGER || constant.kind == RB_CONSTANT_STRING || constant.kind == RB_CONSTANT_OPAQUE_ID) {
            if (!rb_buffer_read_string(buffer, &constant.text)) { rb_function_release(function); return NULL; }
        } else if (constant.kind == RB_CONSTANT_FLOAT) {
            if (!rb_buffer_read_f64(buffer, &constant.number)) { rb_function_release(function); return NULL; }
        } else {
            uint8_t boolean;
            if (!rb_buffer_read_u8(buffer, &boolean) || boolean > 1) { rb_function_release(function); return NULL; }
            constant.boolean = boolean != 0;
        }
        rb_function_add_constant(function, constant);
    }
    if (!rb_buffer_read_i32(buffer, &instruction_count) || instruction_count < 0 || instruction_count > (int32_t)RB_MAX_INSTRUCTIONS) { rb_function_release(function); return NULL; }
    for (int32_t i = 0; i < instruction_count; i++) {
        uint8_t code;
        RbInstruction instruction = {0};
        if (!rb_buffer_read_u8(buffer, &code) || code > RB_OP_CALL_INTRINSIC
            || !rb_buffer_read_i32(buffer, &instruction.a) || !rb_buffer_read_i32(buffer, &instruction.b)
            || !rb_buffer_read_i32(buffer, &instruction.source.file_id) || !rb_buffer_read_i32(buffer, &instruction.source.line)
            || !rb_buffer_read_i32(buffer, &instruction.source.column)) { rb_function_release(function); return NULL; }
        instruction.code = (RbOpCode)code;
        rb_function_emit(function, instruction);
    }
    return function;
}

static void rb_protect_raw(const char magic[4], const RbBuffer *raw, RbBuffer *output) {
    rb_buffer_write(output, magic, 4);
    rb_buffer_write_i32(output, (int32_t)raw->length);
    for (size_t i = 0; i < raw->length; i++) rb_buffer_write_u8(output, raw->data[i] ^ rb_image_mask[i % sizeof(rb_image_mask)]);
}

static bool rb_unprotect_raw(const uint8_t *data, size_t length, const char magic[4], RbBuffer *raw) {
    if (length < 8 || memcmp(data, magic, 4) != 0) return false;
    int32_t raw_length;
    memcpy(&raw_length, data + 4, 4);
    if (raw_length < 0 || (size_t)raw_length != length - 8 || raw_length > 256 * 1024 * 1024) return false;
    raw->data = rb_allocate((size_t)raw_length);
    raw->length = raw->capacity = (size_t)raw_length;
    for (int32_t i = 0; i < raw_length; i++) raw->data[i] = data[i + 8] ^ rb_image_mask[(size_t)i % sizeof(rb_image_mask)];
    return true;
}

bool rb_encode_program(const RbProgram *program, RbBuffer *output, char **error) {
    if (error) *error = NULL;
    RbFunction **sorted = rb_allocate_array(program->function_count, sizeof(*sorted));
    memcpy(sorted, program->functions, program->function_count * sizeof(*sorted));
    qsort(sorted, program->function_count, sizeof(*sorted), rb_compare_function_ids);
    RbProgram canonical = *program;
    canonical.functions = sorted;
    char *validation_error = NULL;
    if (!rb_validate_program(&canonical, &validation_error)) {
        free(sorted);
        if (error) *error = validation_error; else free(validation_error);
        return false;
    }
    RbBuffer raw = {0};
    rb_buffer_write_i32(&raw, 2);
    rb_buffer_write_string(&raw, program->program_id);
    rb_buffer_write_string(&raw, program->entry_function_id);
    rb_buffer_write_i32(&raw, program->global_count);
    rb_buffer_write_i32(&raw, (int32_t)program->function_count);
    for (size_t i = 0; i < program->function_count; i++) rb_write_function(&raw, sorted[i]);
    free(sorted);
    rb_protect_raw("RBX2", &raw, output);
    rb_buffer_free(&raw);
    return true;
}

RbProgram *rb_decode_program(const uint8_t *data, size_t length, char **error) {
    if (error) *error = NULL;
    RbBuffer raw = {0};
    if (!rb_unprotect_raw(data, length, "RBX2", &raw)) { if (error) *error=rb_duplicate_string("Invalid RBPLZ image header or length."); return NULL; }
    int32_t version, globals, count;
    char *program_id = NULL, *entry_id = NULL;
    if (!rb_buffer_read_i32(&raw, &version) || version != 2 || !rb_buffer_read_string(&raw, &program_id)
        || !rb_buffer_read_string(&raw, &entry_id) || !rb_buffer_read_i32(&raw, &globals)
        || !rb_buffer_read_i32(&raw, &count) || globals < 0 || globals > (int32_t)RB_MAX_VARIABLES || count < 1 || count > (int32_t)RB_MAX_FUNCTIONS) goto invalid;
    RbProgram *program = rb_allocate(sizeof(*program));
    program->program_id = program_id; program_id = NULL;
    program->entry_function_id = entry_id; entry_id = NULL;
    program->global_count = globals;
    program->function_capacity = program->function_count = (size_t)count;
    program->functions = rb_allocate_array((size_t)count, sizeof(*program->functions));
    for (int32_t i = 0; i < count; i++) {
        program->functions[i] = rb_read_function(&raw);
        if (!program->functions[i]) { program->function_count = (size_t)i; rb_program_free(program); goto invalid; }
    }
    if (raw.position != raw.length || !rb_program_find_function(program, program->entry_function_id)) { rb_program_free(program); goto invalid; }
    char *validation_error = NULL;
    if (!rb_validate_program(program, &validation_error)) {
        rb_program_free(program); rb_buffer_free(&raw);
        if (error) *error = validation_error; else free(validation_error);
        return NULL;
    }
    rb_buffer_free(&raw);
    return program;
invalid:
    free(program_id); free(entry_id); rb_buffer_free(&raw);
    if (error) *error=rb_duplicate_string("The RBPLZ image is malformed.");
    return NULL;
}

bool rb_encode_update(const char *program_id, RbFunction **functions, const char *const *expected_fingerprints, size_t count, RbBuffer *output, char **error) {
    if (error) *error = NULL;
    if (!program_id || !functions || !expected_fingerprints || count > RB_MAX_FUNCTIONS) {
        if (error) *error = rb_duplicate_string("The update packet has invalid inputs.");
        return false;
    }
    RbBuffer raw = {0};
    rb_buffer_write_i32(&raw, 0x55584252);
    rb_buffer_write_string(&raw, program_id);
    rb_buffer_write_i32(&raw, (int32_t)count);
    for (size_t i = 0; i < count; i++) {
        uint8_t parsed[32];
        if (!functions[i] || !rb_parse_update_token(expected_fingerprints[i], parsed)) {
            volatile uint8_t *clear = parsed; for (size_t j = 0; j < sizeof(parsed); j++) clear[j] = 0;
            rb_buffer_free(&raw);
            if (error) *error = rb_duplicate_string("The update packet has an invalid expected fingerprint.");
            return false;
        }
        volatile uint8_t *clear = parsed; for (size_t j = 0; j < sizeof(parsed); j++) clear[j] = 0;
        rb_buffer_write_string(&raw, expected_fingerprints[i]);
        rb_write_function(&raw, functions[i]);
    }
    rb_protect_raw("RBU3", &raw, output);
    rb_buffer_free(&raw);
    return true;
}

bool rb_decode_update(const uint8_t *data, size_t length, char **program_id, RbFunction ***functions, char ***expected_fingerprints, size_t *count, char **error) {
    if (error) *error = NULL;
    RbBuffer raw = {0};
    int32_t update_magic, function_count;
    *program_id = NULL; *functions = NULL; *expected_fingerprints = NULL; *count = 0;
    if (!rb_unprotect_raw(data, length, "RBU3", &raw) || !rb_buffer_read_i32(&raw, &update_magic) || update_magic != 0x55584252 || !rb_buffer_read_string(&raw, program_id)
        || !rb_buffer_read_i32(&raw, &function_count) || function_count < 0 || function_count > (int32_t)RB_MAX_FUNCTIONS) goto invalid;
    *functions = rb_allocate_array((size_t)function_count, sizeof(**functions));
    *expected_fingerprints = rb_allocate_array((size_t)function_count, sizeof(**expected_fingerprints));
    *count = 0;
    for (int32_t i = 0; i < function_count; i++) {
        if (!rb_buffer_read_string(&raw, &(*expected_fingerprints)[i])) goto invalid_allocated;
        uint8_t parsed[32];
        if (!rb_parse_update_token((*expected_fingerprints)[i], parsed)) { volatile uint8_t *clear = parsed; for (size_t j = 0; j < sizeof(parsed); j++) clear[j] = 0; goto invalid_allocated; }
        volatile uint8_t *clear = parsed; for (size_t j = 0; j < sizeof(parsed); j++) clear[j] = 0;
        (*functions)[i] = rb_read_function(&raw);
        if (!(*functions)[i]) goto invalid_allocated;
        (*count)++;
    }
    if (raw.position != raw.length) goto invalid_allocated;
    rb_buffer_free(&raw);
    return true;
invalid_allocated:
    for (size_t i = 0; i < (size_t)function_count; i++) free((*expected_fingerprints)[i]);
    for (size_t i = 0; i < *count; i++) rb_function_release((*functions)[i]);
    free(*expected_fingerprints); free(*functions); free(*program_id); *expected_fingerprints=NULL; *functions=NULL; *program_id=NULL; *count=0;
invalid:
    free(*program_id); *program_id = NULL;
    rb_buffer_free(&raw);
    if (error) *error=rb_duplicate_string("The RBPLZ update packet is malformed.");
    return false;
}

char *rb_function_fingerprint(const RbFunction *function) {
    RbBuffer raw = {0};
    rb_write_function(&raw, function);
    uint8_t digest[32];
    rb_sha256(raw.data, raw.length, digest);
    rb_buffer_free(&raw);
    static const char hex[] = "0123456789ABCDEF";
    char *result = rb_allocate(65);
    for (int i=0;i<32;i++){result[i*2]=hex[digest[i]>>4];result[i*2+1]=hex[digest[i]&15];}
    return result;
}
