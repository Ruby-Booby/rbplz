#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif

#include "rbplz_core.h"

#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/types.h>
#include <unistd.h>
#endif

static bool seek_file(FILE *file, int64_t offset, int origin) {
#ifdef _WIN32
    return _fseeki64(file, offset, origin) == 0;
#else
    return fseeko(file, (off_t)offset, origin) == 0;
#endif
}

static bool file_position(FILE *file, int64_t *position) {
#ifdef _WIN32
    __int64 value = _ftelli64(file);
#else
    off_t value = ftello(file);
#endif
    if (value < 0) return false;
    *position = (int64_t)value;
    return true;
}

static char *executable_path(void) {
#ifdef _WIN32
    char *path = rb_allocate(32768);
    DWORD length = GetModuleFileNameA(NULL, path, 32768);
    if (!length || length >= 32768) { free(path); return NULL; }
    return path;
#else
    char path[4096]; ssize_t length = readlink("/proc/self/exe", path, sizeof(path) - 1);
    if (length <= 0) return NULL; path[length] = 0; return rb_duplicate_string(path);
#endif
}

int main(void) {
    char *path = executable_path();
    if (!path) { fputs("rbplz: cannot locate the running executable.\n", stderr); return 1; }
    FILE *file = fopen(path, "rb"); free(path);
    if (!file) { fputs("rbplz: cannot open the running executable.\n", stderr); return 1; }
    int64_t file_length = 0; uint8_t footer[16];
    bool footer_ok = seek_file(file, 0, SEEK_END) && file_position(file, &file_length) && file_length >= 16
        && seek_file(file, file_length - 16, SEEK_SET) && fread(footer, 1, sizeof(footer), file) == sizeof(footer)
        && memcmp(footer + 8, "RBPLZEND", 8) == 0;
    if (!footer_ok) { fclose(file); fputs("rbplz: this runner does not contain a program.\n", stderr); return 1; }
    int64_t encoded_length = 0; memcpy(&encoded_length, footer, 8);
    bool hot_reload = encoded_length < 0;
    int64_t payload_length = hot_reload ? -encoded_length : encoded_length;
    if (payload_length <= 0 || (uint64_t)payload_length > RB_MAX_BUFFER_BYTES || payload_length > file_length - 16) {
        fclose(file); fputs("rbplz: the embedded program length is invalid.\n", stderr); return 1;
    }
    int64_t payload_offset = file_length - 16 - payload_length;
    uint8_t *payload = rb_allocate((size_t)payload_length);
    bool payload_ok = seek_file(file, payload_offset, SEEK_SET) && fread(payload, 1, (size_t)payload_length, file) == (size_t)payload_length;
    bool closed = fclose(file) == 0;
    if (!payload_ok || !closed) { free(payload); fputs("rbplz: cannot read the embedded program.\n", stderr); return 1; }
    char *error = NULL;
    RbProgram *program = rb_decode_program(payload, (size_t)payload_length, &error); free(payload);
    if (!program) { fprintf(stderr, "rbplz: %s\n", error ? error : "the embedded program is invalid."); free(error); return 1; }
    int result = rb_run_program(program, hot_reload); rb_program_free(program); return result;
}
