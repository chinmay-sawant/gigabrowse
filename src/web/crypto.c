#include "internal.h"
#include <openssl/rand.h>

typedef struct Crypto {
    WebObj o;
} Crypto;

WEB_CLASS(Crypto, .trace = NULL);
WEB_CLASS(SubtleCrypto, .trace = NULL);

WEB_GET(WindowOrWorkerGlobalScope, crypto) {
    Crypto* c = web_obj_new(w->w, WI_Crypto, sizeof *c);
    return c->o.self;
}

WEB_GET(Crypto, subtle) {
    static const char k;
    JSValue v = *web_same(w->w, w->self, WI_Crypto, &k);
    if (!v) {
        Crypto* s                               = web_obj_new(w->w, WI_SubtleCrypto, sizeof *s);
        v                                       = s->o.self;
        *web_same(w->w, w->self, WI_Crypto, &k) = v;
    }
    return v;
}

WEB_OP(Crypto, getRandomValues) {
    u8* p;
    size_t n;
    JSArrayType t;
    bool view;
    if (!js_buffer_bytes(w->a[0].v, &p, &n, &t, &view))
        return w->a[0].v;
    static const char* const names[] = {[JS_F16]      = "Float16Array",
                                        [JS_F32]      = "Float32Array",
                                        [JS_F64]      = "Float64Array",
                                        [JS_DATAVIEW] = "DataView"};
    if (t < ARRAY_LEN(names) && names[t])
        return web_fail(
            w, "TypeMismatchError",
            "The provided ArrayBufferView is of type '%s', which is not an integer array type.",
            names[t]);
    if (n > 65536)
        return web_fail(w, "QuotaExceededError",
                        "The ArrayBufferView's byte length (%zu) exceeds the number of bytes of "
                        "entropy available via this API (65536).",
                        n);
    if (n && RAND_bytes(p, (int)n) != 1)
        return web_fail(w, "OperationError", "The random number generator failed.");
    return w->a[0].v;
}

WEB_OP(Crypto, randomUUID) {
    u8 b[16];
    char s[40];
    if (RAND_bytes(b, sizeof b) != 1)
        return web_fail(w, "OperationError", "The random number generator failed.");
    b[6] = (b[6] & 0x0F) | 0x40;
    b[8] = (b[8] & 0x3F) | 0x80;
    snprintf(s, sizeof s, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13],
             b[14], b[15]);
    return web_str(w->w, str_c(s));
}
