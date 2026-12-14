#include "rbplz_core.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#include <aclapi.h>
#else
#include <errno.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>
#endif

static const char *program_id = "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA";
static const char *other_program_id = "DDDDDDDDDDDDDDDDDDDDDDDDDDDDDDDD";
static const char *entry_id = "BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB";
static const char *helper_id = "CCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCC";

static RbInstruction instruction(RbOpCode code, int32_t a, int32_t b) {
    return (RbInstruction) { code, a, b, {0, 1, 1} };
}

static RbFunction *make_function(const char *id, bool loop) {
    RbFunction *function = rb_function_create(id, 0);
    if (loop) rb_function_emit(function, instruction(RB_OP_JUMP, 0, 0));
    else {
        rb_function_emit(function, instruction(RB_OP_PUSH_NULL, 0, 0));
        rb_function_emit(function, instruction(RB_OP_RETURN, 0, 0));
    }
    return function;
}

static RbProgram *make_program(bool loop) {
    RbProgram *program = rb_allocate(sizeof(*program));
    program->program_id = rb_duplicate_string(program_id);
    program->entry_function_id = rb_duplicate_string(entry_id);
    program->function_count = program->function_capacity = 2;
    program->functions = rb_allocate_array(2, sizeof(*program->functions));
    program->functions[0] = make_function(entry_id, loop);
    program->functions[1] = make_function(helper_id, false);
    return program;
}

static int run_server(bool hot_reload, bool loop) {
    RbProgram *program = make_program(loop);
    RbRuntimeLimits limits = { UINT64_MAX, 64, 1024 };
    int result = rb_run_program_with_limits(program, hot_reload, &limits);
    rb_program_free(program);
    return result;
}

#ifdef _WIN32
typedef HANDLE Connection;
#define INVALID_CONNECTION INVALID_HANDLE_VALUE

static Connection open_connection(const uint8_t token[32], unsigned timeout_milliseconds) {
    char name[128];
    char endpoint_tag[33]; rb_update_endpoint_tag(program_id, token, endpoint_tag);
    snprintf(name, sizeof(name), "\\\\.\\pipe\\rbplz-%s-%s", program_id, endpoint_tag);
    ULONGLONG deadline = GetTickCount64() + timeout_milliseconds;
    do {
        HANDLE connection = CreateFileA(name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (connection != INVALID_HANDLE_VALUE) {
            DWORD mode = PIPE_READMODE_BYTE | PIPE_WAIT;
            SetNamedPipeHandleState(connection, &mode, NULL, NULL);
            return connection;
        }
        if (GetLastError() != ERROR_PIPE_BUSY && GetLastError() != ERROR_FILE_NOT_FOUND) return INVALID_HANDLE_VALUE;
        WaitNamedPipeA(name, 50);
    } while (GetTickCount64() < deadline);
    return INVALID_HANDLE_VALUE;
}

static bool send_all(Connection connection, const void *data, size_t length) {
    size_t offset = 0;
    while (offset < length) {
        DWORD amount = 0;
        if (!WriteFile(connection, (const uint8_t *)data + offset, (DWORD)(length - offset), &amount, NULL) || !amount) return false;
        offset += amount;
    }
    return true;
}

static bool receive_all(Connection connection, void *data, size_t length) {
    size_t offset = 0;
    while (offset < length) {
        DWORD amount = 0;
        if (!ReadFile(connection, (uint8_t *)data + offset, (DWORD)(length - offset), &amount, NULL) || !amount) return false;
        offset += amount;
    }
    return true;
}

static void close_connection(Connection connection) { CloseHandle(connection); }

static bool connection_permissions_are_private(Connection connection) {
    PSECURITY_DESCRIPTOR descriptor = NULL;
    PACL dacl = NULL;
    DWORD status = GetSecurityInfo(connection, SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &dacl, NULL, &descriptor);
    if (status != ERROR_SUCCESS || !dacl || dacl->AceCount != 2) { fprintf(stderr, "unexpected pipe DACL status=%lu ace-count=%u\n", (unsigned long)status, dacl ? dacl->AceCount : 0); if (descriptor) LocalFree(descriptor); return false; }
    uint8_t system_buffer[SECURITY_MAX_SID_SIZE], owner_buffer[SECURITY_MAX_SID_SIZE];
    DWORD system_size = sizeof(system_buffer), owner_size = sizeof(owner_buffer);
    if (!CreateWellKnownSid(WinLocalSystemSid, NULL, system_buffer, &system_size)
        || !CreateWellKnownSid(WinCreatorOwnerRightsSid, NULL, owner_buffer, &owner_size)) { LocalFree(descriptor); return false; }
    bool saw_system = false, saw_owner = false, valid = true;
    for (DWORD i = 0; i < dacl->AceCount; i++) {
        void *raw_ace = NULL;
        if (!GetAce(dacl, i, &raw_ace)) { valid = false; break; }
        ACCESS_ALLOWED_ACE *ace = raw_ace;
        if (ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE || (ace->Mask != GENERIC_ALL && (ace->Mask & FILE_ALL_ACCESS) != FILE_ALL_ACCESS)) { fprintf(stderr, "unexpected pipe ACE type=%u mask=%08lx\n", ace->Header.AceType, (unsigned long)ace->Mask); valid = false; break; }
        PSID sid = &ace->SidStart;
        if (EqualSid(sid, system_buffer)) saw_system = true;
        else if (EqualSid(sid, owner_buffer)) saw_owner = true;
        else { fputs("unexpected SID in pipe DACL\n", stderr); valid = false; break; }
    }
    LocalFree(descriptor);
    return valid && saw_system && saw_owner;
}
#else
typedef int Connection;
#define INVALID_CONNECTION (-1)

static Connection open_connection(const uint8_t token[32], unsigned timeout_milliseconds) {
    unsigned waited = 0;
    while (waited <= timeout_milliseconds) {
        int connection = socket(AF_UNIX, SOCK_STREAM, 0);
        if (connection < 0) return -1;
        struct sockaddr_un address;
        memset(&address, 0, sizeof(address));
        address.sun_family = AF_UNIX;
        char endpoint_tag[33]; rb_update_endpoint_tag(program_id, token, endpoint_tag);
        snprintf(address.sun_path, sizeof(address.sun_path), "/tmp/rbplz-%s-%s.sock", program_id, endpoint_tag);
        if (connect(connection, (struct sockaddr *)&address, sizeof(address)) == 0) {
            struct timeval timeout = {5, 0};
            setsockopt(connection, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
            setsockopt(connection, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
            return connection;
        }
        close(connection);
        rb_sleep_milliseconds(25);
        waited += 25;
    }
    return -1;
}

static bool send_all(Connection connection, const void *data, size_t length) {
    size_t offset = 0;
    while (offset < length) {
        ssize_t amount = send(connection, (const uint8_t *)data + offset, length - offset, MSG_NOSIGNAL);
        if (amount < 0 && errno == EINTR) continue;
        if (amount <= 0) return false;
        offset += (size_t)amount;
    }
    return true;
}

static bool receive_all(Connection connection, void *data, size_t length) {
    size_t offset = 0;
    while (offset < length) {
        ssize_t amount = recv(connection, (uint8_t *)data + offset, length - offset, 0);
        if (amount < 0 && errno == EINTR) continue;
        if (amount <= 0) return false;
        offset += (size_t)amount;
    }
    return true;
}

static void close_connection(Connection connection) { close(connection); }

static bool connection_permissions_are_private(Connection connection) { (void)connection; return true; }
#endif

static int send_packet(const uint8_t endpoint_token[32], const uint8_t supplied_token[32], const uint8_t *packet, size_t packet_length, int expected) {
    if (packet_length > INT32_MAX) return 1;
    Connection connection = open_connection(endpoint_token, 5000);
    if (connection == INVALID_CONNECTION) return 1;
    int32_t length = (int32_t)packet_length, applied = -2;
    bool ok = send_all(connection, supplied_token, 32)
        && send_all(connection, &length, 4)
        && send_all(connection, packet, packet_length)
        && receive_all(connection, &applied, 4);
    close_connection(connection);
    bool matched = expected == -3 ? applied == 0 || applied == 1 : applied == expected;
    if (!ok || !matched) {
        fprintf(stderr, "expected update result %d, got %d\n", expected, applied);
        return 1;
    }
    if (expected == -3) printf("%d\n", applied);
    return 0;
}

static int encoded_request(const char *token_text, const char *mode) {
    uint8_t token[32];
    if (!rb_parse_update_token(token_text, token)) return 2;
    const char *encoded_program_id = !strcmp(mode, "wrong-program") ? other_program_id : program_id;
    const char *target_id = !strcmp(mode, "entry") ? entry_id : helper_id;
    RbFunction *first = rb_function_create(target_id, 0);
    int changed = rb_function_add_constant(first, (RbConstant) { RB_CONSTANT_BOOLEAN, NULL, 0, true });
    rb_function_emit(first, instruction(RB_OP_PUSH_CONSTANT, changed, 0));
    rb_function_emit(first, instruction(RB_OP_RETURN, 0, 0));
    RbFunction *second = NULL;
    RbFunction *updates[2] = { first, NULL };
    RbFunction *current = make_function(target_id, false);
    char *first_expected = rb_function_fingerprint(current);
    rb_function_release(current);
    const char *expected_fingerprints[2] = { first_expected, NULL };
    size_t count = 1;
    int expected = !strcmp(mode, "valid") ? 1 : !strcmp(mode, "race") ? -3 : 0;
    char *second_expected = NULL;
    if (!strcmp(mode, "duplicate")) { second = make_function(helper_id, false); updates[1] = second; second_expected = rb_duplicate_string(first_expected); expected_fingerprints[1] = second_expected; count = 2; }
    if (!strcmp(mode, "mixed")) {
        second = make_function(entry_id, false); updates[1] = second;
        RbFunction *current_entry = make_function(entry_id, true); second_expected = rb_function_fingerprint(current_entry); rb_function_release(current_entry);
        expected_fingerprints[1] = second_expected; count = 2;
    }
    RbBuffer packet = {0};
    char *error = NULL;
    bool encoded = rb_encode_update(encoded_program_id, updates, expected_fingerprints, count, &packet, &error);
    if (!encoded) fprintf(stderr, "cannot encode test update: %s\n", error ? error : "unknown error");
    int result = encoded ? send_packet(token, token, packet.data, packet.length, expected) : 1;
    free(error);
    rb_buffer_free(&packet);
    free(first_expected);
    free(second_expected);
    rb_function_release(first);
    rb_function_release(second);
    return result;
}

static int client_request(const char *token_text, const char *mode) {
    uint8_t token[32];
    if (!rb_parse_update_token(token_text, token)) return 2;
    if (!strcmp(mode, "absent")) {
        Connection connection = open_connection(token, 250);
        if (connection == INVALID_CONNECTION) return 0;
        close_connection(connection);
        return 1;
    }
    if (!strcmp(mode, "permissions")) {
        Connection connection = open_connection(token, 5000);
        if (connection == INVALID_CONNECTION) return 1;
        bool valid = connection_permissions_are_private(connection);
        close_connection(connection);
        return valid ? 0 : 1;
    }
    if (!strcmp(mode, "wrong-token")) {
        uint8_t wrong_token[32]; memcpy(wrong_token, token, sizeof(wrong_token)); wrong_token[0] ^= 0xffU;
        const uint8_t packet[] = { 'x' };
        return send_packet(token, wrong_token, packet, sizeof(packet), -1);
    }
    if (!strcmp(mode, "malformed")) {
        const uint8_t packet[] = { 'x' };
        return send_packet(token, token, packet, sizeof(packet), 0);
    }
    if (!strcmp(mode, "partial") || !strcmp(mode, "stall")) {
        Connection connection = open_connection(token, 5000);
        if (connection == INVALID_CONNECTION) return 1;
        bool ok = send_all(connection, token, 1);
        if (!strcmp(mode, "stall")) rb_sleep_milliseconds(5500);
        close_connection(connection);
        return ok ? 0 : 1;
    }
    return encoded_request(token_text, mode);
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "server")) return run_server(true, true);
    if (argc == 2 && !strcmp(argv[1], "server-production")) return run_server(false, true);
    if (argc == 2 && !strcmp(argv[1], "missing-token")) return run_server(true, false);
    if (argc == 4 && !strcmp(argv[1], "client")) return client_request(argv[2], argv[3]);
    return 2;
}
