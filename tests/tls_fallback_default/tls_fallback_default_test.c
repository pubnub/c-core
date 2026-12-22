/* -*- c-file-style:"stroustrup"; indent-tabs-mode: nil -*- */
/** Regression test: TLS-to-plaintext fallback must be disabled by default.

    No network access is needed. The test only inspects the context options
    set by `pubnub_init()` and `pubnub_set_ssl_options()`.
 */
#include "pubnub_sync.h"
#include "core/pubnub_ssl.h"
#include "pubnub_internal.h"

#include <stdio.h>

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "FAIL: %s (%s:%d)\n", #cond, __FILE__, __LINE__);  \
            failures++;                                                        \
        }                                                                      \
    } while (0)

int main(void)
{
    int         failures = 0;
    pubnub_t*   pb       = pubnub_alloc();

    if (NULL == pb) {
        fprintf(stderr, "FAIL: pubnub_alloc()\n");
        return 1;
    }
    pubnub_init(pb, "demo", "demo");

    /* Defaults: TLS on, plaintext fallback off. */
    CHECK(pb->options.useSSL);
    CHECK(!pb->options.fallbackSSL);

    /* Explicit opt-in still works. */
    pubnub_set_ssl_options(pb, true, true);
    CHECK(pb->options.useSSL);
    CHECK(pb->options.fallbackSSL);

    /* Explicit opt-out. */
    pubnub_set_ssl_options(pb, true, false);
    CHECK(pb->options.useSSL);
    CHECK(!pb->options.fallbackSSL);

    pubnub_free(pb);

    if (0 == failures) {
        printf("PASS: TLS fallback is disabled by default\n");
        return 0;
    }
    return 1;
}
