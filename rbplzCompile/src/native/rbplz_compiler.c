#include "rbplz_core.h"

#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>
#endif

#ifdef RBPLZ_WITH_TEMPLATES
#include "rbplz_templates.h"
#endif

typedef struct Options {
    const char *output;
    const char *target;
    const char *import_root;
    size_t max_source_bytes;
    size_t max_total_source_bytes;
    uint32_t max_parse_depth;
    uint32_t max_import_depth;
    bool hot_reload;
} Options;
static volatile sig_atomic_t watching = 1;
static void stop_watching(int signal_number) { (void)signal_number; watching = 0; }

static void print_help(void) {
    puts("rbplzc - the RBPLZ compiler\n\n"
         "Usage:\n"
         "  rbplzc check <file.rbplz> [security options]\n"
         "  rbplzc build <file.rbplz> [-o output] [--target win-x64|linux-x64] [security options]\n"
         "  rbplzc image <file.rbplz> [-o output.rbx] [security options]\n"
         "  rbplzc watch <file.rbplz> [security options]\n\n"
         "Security options:\n"
         "  --import-root <directory>\n"
         "  --max-source-bytes <bytes>\n"
         "  --max-total-source-bytes <bytes>\n"
         "  --max-parse-depth <count>\n"
         "  --max-import-depth <count>\n\n"
         "Developer option:\n"
         "  --hot-reload  Enable authenticated local function updates in a built program.\n\n"
         "The build command emits one self-contained native executable. While that\n"
         "executable is running, watch can replace compatible function bodies.");
}

static bool ends_with(const char *text, const char *suffix) {
    size_t a = strlen(text), b = strlen(suffix); if (b > a) return false;
#ifdef _WIN32
    return _stricmp(text + a - b, suffix) == 0;
#else
    return strcmp(text + a - b, suffix) == 0;
#endif
}

static char *default_output(const char *source, const char *extension) {
    char *full = rb_full_path(source); if (!full) full = rb_duplicate_string(source);
    char *dot = strrchr(full, '.'); char *slash = strrchr(full, '/'); char *backslash = strrchr(full, '\\'); char *last = slash;
    if (!last || (backslash && backslash > last)) last = backslash;
    if (dot && (!last || dot > last)) *dot = 0; char *result = rb_format("%s%s", full, extension); free(full); return result;
}

static bool parse_options(int argc, char **argv, int start, Options *options) {
    for (int i = start; i < argc; i++) {
        if ((!strcmp(argv[i], "-o") || !strcmp(argv[i], "--output")) && i + 1 < argc) options->output = argv[++i];
        else if (!strcmp(argv[i], "--target") && i + 1 < argc) options->target = argv[++i];
        else if (!strcmp(argv[i], "--import-root") && i + 1 < argc) options->import_root = argv[++i];
        else if (!strcmp(argv[i], "--hot-reload")) options->hot_reload = true;
        else if ((!strcmp(argv[i], "--max-source-bytes") || !strcmp(argv[i], "--max-total-source-bytes")
            || !strcmp(argv[i], "--max-parse-depth") || !strcmp(argv[i], "--max-import-depth")) && i + 1 < argc) {
            const char *name = argv[i++], *text = argv[i]; char *end = NULL; errno = 0;
            unsigned long long value = strtoull(text, &end, 10);
            if (errno || !*text || *end || !value || value > UINT32_MAX) { fprintf(stderr, "rbplzc: invalid value for '%s'.\n", name); return false; }
            if (!strcmp(name, "--max-source-bytes")) options->max_source_bytes = (size_t)value;
            else if (!strcmp(name, "--max-total-source-bytes")) options->max_total_source_bytes = (size_t)value;
            else if (!strcmp(name, "--max-parse-depth")) options->max_parse_depth = (uint32_t)value;
            else options->max_import_depth = (uint32_t)value;
        }
        else { fprintf(stderr, "rbplzc: unknown or incomplete option '%s'.\n", argv[i]); return false; }
    }
    return true;
}

static bool compile_checked(const char *source, const Options *options, RbCompilation *compilation) {
    RbCompileOptions limits = {
        options->import_root, options->max_source_bytes, options->max_total_source_bytes,
        options->max_parse_depth, options->max_import_depth
    };
    *compilation = rb_compile_file_with_options(source, &limits);
    if (!compilation->diagnostics.count && compilation->program) return true;
    rb_print_diagnostics(&compilation->diagnostics); return false;
}

static int command_check(const char *source, const Options *options) {
    RbCompilation compilation; if (!compile_checked(source, options, &compilation)) { rb_compilation_free(&compilation); return 1; }
    printf("ok: %zu source file(s), %zu function(s)\n", compilation.source_files.count, compilation.program->function_count - 1);
    rb_compilation_free(&compilation); return 0;
}

static int command_image(const char *source, const Options *options) {
    RbCompilation compilation; if (!compile_checked(source, options, &compilation)) { rb_compilation_free(&compilation); return 1; }
    RbBuffer image = {0}; char *error = NULL;
    if (!rb_encode_program(compilation.program, &image, &error)) { fprintf(stderr, "rbplzc: cannot encode the program: %s\n", error ? error : "bytecode validation failed."); free(error); rb_compilation_free(&compilation); return 1; }
    char *output = options->output ? rb_full_path(options->output) : default_output(source, ".rbx"); if (!output) output = rb_duplicate_string(options->output);
    int result = 0; if (!rb_write_file(output, image.data, image.length)) { fprintf(stderr, "rbplzc: cannot write '%s'.\n", output); result = 1; } else printf("built image: %s\n", output);
    free(output); free(error); rb_buffer_free(&image); rb_compilation_free(&compilation); return result;
}

#ifdef RBPLZ_WITH_TEMPLATES
static int write_executable(const char *output, const uint8_t *runner, size_t runner_length, const RbBuffer *image, bool hot_reload) {
    int64_t encoded_length = hot_reload ? -(int64_t)image->length : (int64_t)image->length;
    RbBuffer file = {0}; rb_buffer_write(&file, runner, runner_length); rb_buffer_write(&file, image->data, image->length); rb_buffer_write_i64(&file, encoded_length); rb_buffer_write(&file, "RBPLZEND", 8);
    bool ok = rb_write_file(output, file.data, file.length); rb_buffer_free(&file);
#ifndef _WIN32
    if (ok) ok = chmod(output, 0755) == 0;
#endif
    return ok ? 0 : 1;
}
#endif

static int command_build(const char *source, const Options *options) {
#ifndef RBPLZ_WITH_TEMPLATES
    (void)source; (void)options; fputs("rbplzc: this development build has no embedded runner templates.\n", stderr); return 1;
#else
    const char *target = options->target;
    if (!target) {
#ifdef _WIN32
        target = "win-x64";
#else
        target = "linux-x64";
#endif
    }
    const uint8_t *runner; size_t runner_length; const char *extension;
    if (!strcmp(target, "win-x64")) { runner = rb_windows_runner; runner_length = rb_windows_runner_length; extension = ".exe"; }
    else if (!strcmp(target, "linux-x64")) { runner = rb_linux_runner; runner_length = rb_linux_runner_length; extension = ""; }
    else { fputs("rbplzc: supported targets are win-x64 and linux-x64.\n", stderr); return 2; }
    RbCompilation compilation; if (!compile_checked(source, options, &compilation)) { rb_compilation_free(&compilation); return 1; }
    RbBuffer image = {0}; char *error = NULL;
    if (!rb_encode_program(compilation.program, &image, &error)) { fprintf(stderr, "rbplzc: cannot encode the program: %s\n", error ? error : "bytecode validation failed."); free(error); rb_compilation_free(&compilation); return 1; }
    char *output = options->output ? rb_full_path(options->output) : default_output(source, extension); if (!output) output = rb_duplicate_string(options->output);
    if (*extension && !ends_with(output, extension)) { char *changed = rb_format("%s%s", output, extension); free(output); output = changed; }
    int result = write_executable(output, runner, runner_length, &image, options->hot_reload);
    if (result) fprintf(stderr, "rbplzc: cannot write executable '%s'.\n", output); else printf("built: %s\n", output);
    free(output); free(error); rb_buffer_free(&image); rb_compilation_free(&compilation); return result;
#endif
}

static void free_expected_fingerprints(char **fingerprints, size_t count) {
    for (size_t i = 0; i < count; i++) free(fingerprints[i]);
    free(fingerprints);
}

static bool programs_compatible(RbProgram *old_program, RbProgram *new_program, RbFunction ***updates, char ***expected_fingerprints, size_t *update_count, const char **reason) {
    *updates = NULL; *expected_fingerprints = NULL; *update_count = 0;
    if (strcmp(old_program->program_id, new_program->program_id)) { *reason = "the program identity changed"; return false; }
    if (old_program->global_count != new_program->global_count) { *reason = "top-level variables changed"; return false; }
    if (old_program->function_count != new_program->function_count) { *reason = "a function name or parameter list changed"; return false; }
    for (size_t i = 0; i < new_program->function_count; i++) {
        RbFunction *next = new_program->functions[i], *old = rb_program_find_function(old_program, next->id);
        if (!old || old->parameter_count != next->parameter_count) { free(*updates); free_expected_fingerprints(*expected_fingerprints, *update_count); *updates = NULL; *expected_fingerprints = NULL; *reason = "a function name or parameter list changed"; return false; }
        char *a = rb_function_fingerprint(old), *b = rb_function_fingerprint(next); bool changed = strcmp(a, b) != 0; free(b);
        if (changed) {
            if (!strcmp(next->id, new_program->entry_function_id)) { free(a); free(*updates); free_expected_fingerprints(*expected_fingerprints, *update_count); *updates = NULL; *expected_fingerprints = NULL; *reason = "top-level executable code changed"; return false; }
            size_t required = rb_checked_add_size(*update_count, 1);
            *updates = rb_reallocate_array(*updates, required, sizeof(RbFunction *));
            *expected_fingerprints = rb_reallocate_array(*expected_fingerprints, required, sizeof(char *));
            (*updates)[*update_count] = next; (*expected_fingerprints)[*update_count] = a; (*update_count)++;
        } else {
            free(a);
        }
    }
    return true;
}

static bool send_exact_update(
#ifdef _WIN32
    HANDLE connection,
#else
    int connection,
#endif
    const void *data, size_t length) {
    size_t offset = 0;
    while (offset < length) {
#ifdef _WIN32
        DWORD amount = 0, chunk = length - offset > UINT32_MAX ? UINT32_MAX : (DWORD)(length - offset);
        if (!WriteFile(connection, (const uint8_t *)data + offset, chunk, &amount, NULL) || !amount) return false;
#else
        ssize_t amount = send(connection, (const uint8_t *)data + offset, length - offset, MSG_NOSIGNAL);
        if (amount < 0 && errno == EINTR) continue;
        if (amount <= 0) return false;
#endif
        offset += (size_t)amount;
    }
    return true;
}

static bool receive_exact_update(
#ifdef _WIN32
    HANDLE connection,
#else
    int connection,
#endif
    void *data, size_t length) {
    size_t offset = 0;
    while (offset < length) {
#ifdef _WIN32
        DWORD amount = 0, chunk = length - offset > UINT32_MAX ? UINT32_MAX : (DWORD)(length - offset);
        if (!ReadFile(connection, (uint8_t *)data + offset, chunk, &amount, NULL) || !amount) return false;
#else
        ssize_t amount = recv(connection, (uint8_t *)data + offset, length - offset, 0);
        if (amount < 0 && errno == EINTR) continue;
        if (amount <= 0) return false;
#endif
        offset += (size_t)amount;
    }
    return true;
}

static int send_update(const char *program_id, const uint8_t token[32], const RbBuffer *packet) {
    if (packet->length > INT32_MAX) return -1;
    char endpoint_tag[33]; rb_update_endpoint_tag(program_id, token, endpoint_tag);
#ifdef _WIN32
    char *name = rb_format("\\\\.\\pipe\\rbplz-%s-%s", program_id, endpoint_tag); HANDLE pipe = INVALID_HANDLE_VALUE; ULONGLONG deadline = GetTickCount64() + 5000U;
    do {
        pipe = CreateFileA(name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (pipe != INVALID_HANDLE_VALUE) break;
        if (GetLastError() != ERROR_PIPE_BUSY || GetTickCount64() >= deadline) break;
        WaitNamedPipeA(name, 100);
    } while (GetTickCount64() < deadline);
    free(name);
    if (pipe == INVALID_HANDLE_VALUE) return -1;
    DWORD mode = PIPE_READMODE_BYTE | PIPE_WAIT; SetNamedPipeHandleState(pipe, &mode, NULL, NULL);
    int32_t length = (int32_t)packet->length, applied = -1;
    bool ok = send_exact_update(pipe, token, 32) && send_exact_update(pipe, &length, 4) && send_exact_update(pipe, packet->data, packet->length) && receive_exact_update(pipe, &applied, 4);
    CloseHandle(pipe); return ok ? applied : -1;
#else
    int socket_fd = socket(AF_UNIX, SOCK_STREAM, 0); if (socket_fd < 0) return -1; struct sockaddr_un address; memset(&address, 0, sizeof(address)); address.sun_family = AF_UNIX;
    snprintf(address.sun_path, sizeof(address.sun_path), "/tmp/rbplz-%s-%s.sock", program_id, endpoint_tag); if (connect(socket_fd, (struct sockaddr *)&address, sizeof(address)) != 0) { close(socket_fd); return -1; }
    struct timeval timeout = {5, 0}; setsockopt(socket_fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)); setsockopt(socket_fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
    int32_t length = (int32_t)packet->length, applied = -1; bool ok = send_exact_update(socket_fd, token, 32) && send_exact_update(socket_fd, &length, 4) && send_exact_update(socket_fd, packet->data, packet->length) && receive_exact_update(socket_fd, &applied, 4); close(socket_fd);
    return ok ? applied : -1;
#endif
}

static bool sources_changed(RbCompilation *compilation, uint64_t *stamps) {
    for (size_t i = 0; i < compilation->source_files.count; i++) if (rb_file_timestamp(compilation->source_files.items[i]) != stamps[i]) return true; return false;
}

static uint64_t *source_stamps(RbCompilation *compilation) {
    uint64_t *result = rb_allocate_array(compilation->source_files.count, sizeof(uint64_t)); for (size_t i = 0; i < compilation->source_files.count; i++) result[i] = rb_file_timestamp(compilation->source_files.items[i]); return result;
}

static int command_watch(const char *source, const Options *options) {
    uint8_t token[32];
    if (!rb_parse_update_token(getenv("RBPLZ_UPDATE_TOKEN"), token)) { fputs("rbplzc: watch requires RBPLZ_UPDATE_TOKEN with exactly 64 hexadecimal characters.\n", stderr); return 2; }
    RbCompilation current; if (!compile_checked(source, options, &current)) { rb_compilation_free(&current); return 1; }
    uint64_t *stamps = source_stamps(&current); printf("watching %zu source file(s); press Ctrl+C to stop\n", current.source_files.count); signal(SIGINT, stop_watching);
    while (watching) {
        rb_sleep_milliseconds(250); if (!sources_changed(&current, stamps)) continue; rb_sleep_milliseconds(120);
        RbCompilation next; if (!compile_checked(source, options, &next)) { free(stamps); stamps = source_stamps(&current); rb_compilation_free(&next); continue; }
        RbFunction **updates = NULL; char **expected_fingerprints = NULL; size_t count = 0; const char *reason = NULL;
        if (!programs_compatible(current.program, next.program, &updates, &expected_fingerprints, &count, &reason)) fprintf(stderr, "restart required: %s\n", reason);
        else if (!count) { puts("checked: no function code changed"); rb_compilation_free(&current); current = next; memset(&next, 0, sizeof(next)); }
        else {
            RbBuffer packet = {0}; char *error = NULL;
            bool encoded = rb_encode_update(next.program->program_id, updates, (const char *const *)expected_fingerprints, count, &packet, &error);
            int applied = encoded ? send_update(next.program->program_id, token, &packet) : -1;
            if (applied == (int)count) { printf("updated %d function body/bodies\n", applied); rb_compilation_free(&current); current = next; memset(&next, 0, sizeof(next)); }
            else if (!encoded) fprintf(stderr, "update not encoded: %s\n", error ? error : "invalid update");
            else fputs("update not applied: the program is unavailable or its function changed since compilation\n", stderr);
            free(error); rb_buffer_free(&packet);
        }
        free(updates); free_expected_fingerprints(expected_fingerprints, count); free(stamps); stamps = source_stamps(&current); rb_compilation_free(&next);
    }
    free(stamps); rb_compilation_free(&current); return 0;
}

int main(int argc, char **argv) {
    if (argc == 1 || !strcmp(argv[1], "help") || !strcmp(argv[1], "--help") || !strcmp(argv[1], "-h")) { print_help(); return argc == 1 ? 1 : 0; }
    const char *command = ends_with(argv[1], ".rbplz") ? "build" : argv[1]; int source_index = command == argv[1] ? 2 : 1;
    if (argc <= source_index) { fprintf(stderr, "rbplzc: '%s' requires a source file.\n", command); return 2; }
    Options options = {0}; if (!parse_options(argc, argv, source_index + 1, &options)) return 2;
    if (!strcmp(command, "check")) { if (options.output || options.target || options.hot_reload) { fputs("rbplzc: check does not accept output or developer options.\n", stderr); return 2; } return command_check(argv[source_index], &options); }
    if (!strcmp(command, "image")) { if (options.target || options.hot_reload) { fputs("rbplzc: image does not accept target or developer options.\n", stderr); return 2; } return command_image(argv[source_index], &options); }
    if (!strcmp(command, "build")) return command_build(argv[source_index], &options);
    if (!strcmp(command, "watch")) { if (options.output || options.target || options.hot_reload) { fputs("rbplzc: watch does not accept build options.\n", stderr); return 2; } return command_watch(argv[source_index], &options); }
    fprintf(stderr, "rbplzc: unknown command '%s'.\n", command); return 2;
}
