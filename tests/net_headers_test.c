// Exercise production net.c's complete net_open path with console HTTP functions mocked.
// In particular, a long Plex token must reach libSceHttp intact or fail before any request is sent.
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/net/net.h"

static int connections, requests, deleted_connections, deleted_requests, sends, header_calls;
static int fail_header_call;
static char received_name[8][64], received_value[8][8192];
static void reset(void) {
    connections = requests = deleted_connections = deleted_requests = sends = header_calls = fail_header_call = 0;
    memset(received_name, 0, sizeof received_name); memset(received_value, 0, sizeof received_value);
    snprintf(net_why, 96, "STALE-SECRET");
}
int sceNetInit(void) { return 0; }
int sceNetPoolCreate(const char *name, int n, int flags) { (void)name; (void)n; (void)flags; return 10; }
int sceSslInit(size_t n) { (void)n; return 11; }
int sceHttpInit(int pool, int ssl, size_t n) { assert(pool == 10 && ssl == 11); (void)n; return 12; }
int sceHttpCreateTemplate(int http, const char *agent, int version, int proxy) { assert(http == 12 && agent && version == 2 && proxy == 1); return 13; }
int sceHttpCreateConnectionWithURL(int tmpl, const char *url, bool keepalive) {
    assert(tmpl == 13 && !strcmp(url, "http://plex.invalid/library/sections") && keepalive);
    ++connections; return 100;
}
int sceHttpCreateRequestWithURL(int connection, int method, const char *url, uint64_t len) {
    assert(connection == 100 && method == 0 && len == 0 && url); ++requests; return 200;
}
int sceHttpAddRequestHeader(int request, const char *name, const char *value, uint32_t mode) {
    assert(request == 200 && mode == 0 && header_calls < 8);
    assert(strlen(name) < sizeof received_name[0]); assert(strlen(value) < sizeof received_value[0]);
    strcpy(received_name[header_calls], name); strcpy(received_value[header_calls], value); ++header_calls;
    return header_calls == fail_header_call ? -123 : 0;
}
int sceHttpSetConnectTimeOut(int req, uint32_t t) { assert(req == 200 && t == 10000000); return 0; }
int sceHttpSetRecvTimeOut(int req, uint32_t t) { assert(req == 200 && t == 30000000); return 0; }
int sceHttpSendRequest(int req, const void *data, size_t n) { assert(req == 200 && !data && !n); ++sends; return 0; }
int sceHttpGetStatusCode(int req, int *status) { assert(req == 200); *status = 200; return 0; }
int sceHttpGetResponseContentLength(int req, int *result, uint64_t *len) { assert(req == 200); *result = 0; *len = 0; return 0; }
int sceHttpReadData(int req, void *buf, size_t n) { assert(req == 200); (void)buf; (void)n; return 0; }
int sceHttpDeleteRequest(int req) { assert(req == 200); ++deleted_requests; return 0; }
int sceHttpDeleteConnection(int conn) { assert(conn == 100); ++deleted_connections; return 0; }
int sceHttpsGetSslError(int req, int *error, uint32_t *detail) { assert(req == 200); *error = 0; *detail = 0; return 0; }
int sceHttpsSetSslCallback(int tmpl, int (*fn)(int, unsigned int, void *const *, int, void *), void *arg) { assert(tmpl == 13 && fn && !arg); return 0; }

static void check_clean_failure(const char *headers) {
    net_stream *s = (net_stream *)(uintptr_t)1;
    assert(net_open("http://plex.invalid/library/sections", headers, &s) == NET_ESETUP);
    assert(!s && sends == 0);
    assert(connections == 1 && requests == 1 && deleted_connections == 1 && deleted_requests == 1);
    assert(!strstr(net_why, "PRIVATE") && !strstr(net_why, "STALE-SECRET"));
    assert(!strstr(net_why, "ZZZZZ") && !strstr(net_why, "AAAAA"));
    assert(!strcmp(net_why, "request headers could not be set"));
}
int main(void) {
    char token[1801], headers[2000]; memset(token, 'Z', 1800); token[1800] = 0;
    snprintf(headers, sizeof headers, "Accept: application/json\r\nX-Plex-Token: %s\r\n", token);
    reset(); net_stream *s = NULL;
    assert(net_open("http://plex.invalid/library/sections", headers, &s) == 0 && s);
    assert(header_calls == 2 && sends == 1 && connections == 1 && requests == 1);
    assert(!strcmp(received_name[0], "Accept") && !strcmp(received_value[0], "application/json"));
    assert(!strcmp(received_name[1], "X-Plex-Token"));
    assert(strlen(received_value[1]) == 1800 && !strcmp(received_value[1], token));
    assert(!net_why[0] && !deleted_requests && !deleted_connections);
    net_close(s); assert(deleted_requests == 1 && deleted_connections == 1);

    // The precise transport boundary: 4095 bytes plus NUL fits, 4096 bytes is refused.
    char large[4200]; strcpy(large, "X-Plex-Token: ");
    size_t prefix = strlen(large); memset(large + prefix, 'A', 4095); strcpy(large + prefix + 4095, "\r\n");
    reset(); s = NULL; assert(net_open("http://plex.invalid/library/sections", large, &s) == 0 && s);
    assert(header_calls == 1 && strlen(received_value[0]) == 4095 && sends == 1); net_close(s);
    memset(large + prefix, 'A', 4096); strcpy(large + prefix + 4096, "\r\n");
    reset(); check_clean_failure(large); assert(header_calls == 0);

    // Even an accepted, valid-length token cannot be silently dropped after libSceHttp rejects it.
    reset(); fail_header_call = 2; check_clean_failure(headers);
    assert(header_calls == 2 && strlen(received_value[1]) == 1800);
    reset(); fail_header_call = 1; check_clean_failure("PRIVATE: do-not-log-this\r\n"); assert(header_calls == 1);
    reset(); check_clean_failure("PRIVATE malformed header\r\n"); assert(header_calls == 0);
    puts("HTTP header tests passed: 1800-byte token intact, 4095-byte boundary, oversize/API failures blocked before send, cleanup and secret-free errors.");
    return 0;
}
