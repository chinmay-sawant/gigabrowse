#include "package.h"
#include "os.h"
#include "image.h"
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <stdio.h>
#include <stdlib.h>

#define NOTICE_HEAD "update-notice 1\n"

/**
 * Append bytes as hexadecimal digits.
 * @param b (Buf*)
 * @param p (const u8*)
 * @param n (size_t)
 * @return (void)
 */
void hex_put(Buf* b, const u8* p, size_t n) {
    for (size_t i = 0; i < n; i++)
        buf_printf(b, "%02x", p[i]);
}

/**
 * Read exactly n bytes written as hexadecimal digits.
 * @param s (Str)
 * @param out (u8*)
 * @param n (size_t)
 * @return (bool)
 */
bool hex_read(Str s, u8* out, size_t n) {
    if (s.n != n * 2)
        return false;
    for (size_t i = 0; i < n; i++) {
        int a = ch_hex(s.p[2 * i]), b = ch_hex(s.p[2 * i + 1]);
        if (a < 0 || b < 0)
            return false;
        out[i] = (u8)(a << 4 | b);
    }
    return true;
}

/**
 * Work out the public key that belongs to a secret one.
 * @param secret (const u8[32])
 * @param open (u8[32])
 * @return (bool)
 */
bool update_open_key(const u8 secret[32], u8 open[32]) {
    size_t n    = 32;
    EVP_PKEY* k = EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, NULL, secret, 32);
    bool ok     = k && EVP_PKEY_get_raw_public_key(k, open, &n) == 1 && n == 32;
    EVP_PKEY_free(k);
    return ok;
}

/**
 * Make a new pair of keys.
 * @param secret (u8[32])
 * @param open (u8[32])
 * @return (bool)
 */
bool update_keys(u8 secret[32], u8 open[32]) {
    return RAND_priv_bytes(secret, 32) == 1 && update_open_key(secret, open);
}

/**
 * Check an Ed25519 signature.
 * @param text (Str)
 * @param sig (const u8*) 64 bytes
 * @param open (const u8*) 32 bytes
 * @return (bool)
 */
static bool signature_ok(Str text, const u8* sig, const u8* open) {
    EVP_PKEY* k   = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, NULL, open, 32);
    EVP_MD_CTX* c = EVP_MD_CTX_new();
    bool ok       = k && c && EVP_DigestVerifyInit(c, NULL, NULL, NULL, k) == 1 &&
              EVP_DigestVerify(c, sig, 64, (const u8*)text.p, text.n) == 1;
    EVP_MD_CTX_free(c);
    EVP_PKEY_free(k);
    return ok;
}

/**
 * Append a line with the signature of a text, and the text.
 * @param text (Str)
 * @param secret (const u8[32])
 * @param out (Buf*)
 * @return (bool)
 */
bool signed_write(Str text, const u8 secret[32], Buf* out) {
    u8 sig[64];
    size_t len    = 64;
    EVP_PKEY* k   = EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, NULL, secret, 32);
    EVP_MD_CTX* c = EVP_MD_CTX_new();
    bool ok       = k && c && EVP_DigestSignInit(c, NULL, NULL, NULL, k) == 1 &&
              EVP_DigestSign(c, sig, &len, (const u8*)text.p, text.n) == 1 && len == 64;
    EVP_MD_CTX_free(c);
    EVP_PKEY_free(k);
    if (ok) {
        hex_put(out, sig, 64);
        buf_putc(out, '\n');
        buf_puts(out, text);
    }
    return ok;
}

/**
 * Check what signed_write has made.
 * @param file (Str)
 * @param open (const u8[32])
 * @param text (Str*) in file
 * @return (bool)
 */
bool signed_open(Str file, const u8 open[32], Str* text) {
    u8 sig[64];
    *text = str_sub(file, 129, file.n);
    return file.n > 129 && file.p[128] == '\n' && hex_read(str_sub(file, 0, 128), sig, 64) &&
           signature_ok(*text, sig, open);
}

/**
 * Tell whether v is a version: up to eight numbers with dots between them.
 * @param v (Str)
 * @return (bool)
 */
bool version_ok(Str v) {
    int dots = 0, digits = 0;
    for (size_t i = 0; i < v.n; i++) {
        if (v.p[i] == '.') {
            if (!digits || ++dots > 7)
                return false;
            digits = 0;
        } else if (!ch_digit(v.p[i]) || ++digits > 9)
            return false;
    }
    return digits > 0 && v.n < 32;
}

/**
 * Take the first number of a version off it; 0 when nothing is left.
 * @param v (Str*)
 * @return (long)
 */
static long version_part(Str* v) {
    long n   = 0;
    size_t i = 0;
    for (; i < v->n && v->p[i] != '.'; i++)
        n = n * 10 + (v->p[i] - '0');
    *v = str_sub(*v, i + 1, v->n);
    return n;
}

/**
 * Compare two versions number by number, so that 0.10 is newer than 0.9 and 1.0 is 1.
 * @param a (Str)
 * @param b (Str)
 * @return (int) below 0 when a is older
 */
int version_order(Str a, Str b) {
    while (a.n || b.n) {
        long x = version_part(&a), y = version_part(&b);
        if (x != y)
            return x < y ? -1 : 1;
    }
    return 0;
}

/**
 * Return the name of the platform that this program was made for.
 * @return (const char*)
 */
const char* notice_platform(void) { return os_brand.build; }

/**
 * Tell whether s can be the name of a package: a plain file beside the notice, nothing else.
 * @param s (Str)
 * @return (bool)
 */
static bool file_name_ok(Str s) {
    for (size_t i = 0; i < s.n; i++)
        if (!ch_alpha(s.p[i]) && !ch_digit(s.p[i]) && (!strchr("._-", s.p[i]) || !i))
            return false;
    return s.n > 0;
}

/**
 * Check that a notice says all that it has to.
 * @param n (const Notice*)
 * @return (const char*) what is wrong, or NULL
 */
static const char* notice_fault(const Notice* n) {
    Str from = str_c(n->from), version = str_c(n->version);
    if (!version_ok(version) || (from.n && !version_ok(from)))
        return "The notice has no proper version.";
    if (from.n && version_order(version, from) >= 0)
        return "A notice to go back has to name an older version.";
    if (!n->id[0] || !n->platform[0] || !n->serial || n->until <= 0)
        return "The notice is incomplete.";
    if (!file_name_ok(str_c(n->file)))
        return "The notice does not name a package.";
    if (n->size <= 0 || n->size > PACKAGE_MAX || n->unpacked <= 0 || n->unpacked > PACKAGE_MAX)
        return "The notice has no proper size.";
    return NULL;
}

/**
 * Write a notice and sign it.
 * @param n (const Notice*)
 * @param secret (const u8[32])
 * @param out (Buf*)
 * @param why (const char**)
 * @return (bool)
 */
bool notice_write(const Notice* n, const u8 secret[32], Buf* out, const char** why) {
    if ((*why = notice_fault(n)))
        return false;
    Buf t = {0};
    buf_puts(&t, S(NOTICE_HEAD));
    buf_printf(&t, "app %s\nplatform %s\nversion %s\n", n->id, n->platform, n->version);
    if (n->from[0])
        buf_printf(&t, "back-from %s\n", n->from);
    buf_printf(&t, "serial %llu\nuntil %lld\nfile %s\nsize %lld\nunpacked %lld\nsha512 ",
               (unsigned long long)n->serial, (long long)n->until, n->file, (long long)n->size,
               (long long)n->unpacked);
    hex_put(&t, n->sha512, 64);
    buf_printf(&t, "\n");
    const bool ok = signed_write(buf_str(&t), secret, out);
    if (!ok)
        *why = "The notice cannot be signed.";
    buf_free(&t);
    return ok;
}

/**
 * Read a whole number that is not negative; -1 for anything else.
 * @param s (Str)
 * @return (i64)
 */
i64 whole_number(Str s) {
    i64 v = 0;
    if (!s.n || s.n > 18)
        return -1;
    for (size_t i = 0; i < s.n; i++) {
        if (!ch_digit(s.p[i]))
            return -1;
        v = v * 10 + (s.p[i] - '0');
    }
    return v;
}

/**
 * Take over one line of a notice; lines with other keys are for newer browsers.
 * @param n (Notice*)
 * @param key (Str)
 * @param v (Str)
 * @return (bool) false when the value does not fit
 */
static bool notice_line(Notice* n, Str key, Str v) {
    const struct {
        const char* key;
        char* to;
        size_t cap;
    } texts[] = {{"app", n->id, sizeof n->id},
                 {"platform", n->platform, sizeof n->platform},
                 {"version", n->version, sizeof n->version},
                 {"back-from", n->from, sizeof n->from},
                 {"file", n->file, sizeof n->file}};

    i64 serial;
    for (size_t i = 0; i < ARRAY_LEN(texts); i++)
        if (str_eq(key, str_c(texts[i].key))) {
            if (v.n >= texts[i].cap || memchr(v.p, 0, v.n))
                return false;
            memcpy(texts[i].to, v.p, v.n);
            texts[i].to[v.n] = 0;
            return true;
        }
    if (str_eq(key, S("sha512")))
        return hex_read(v, n->sha512, 64);
    if (str_eq(key, S("size")))
        return (n->size = whole_number(v)) > 0;
    if (str_eq(key, S("unpacked")))
        return (n->unpacked = whole_number(v)) > 0;
    if (str_eq(key, S("until")))
        return (n->until = whole_number(v)) > 0;
    if (str_eq(key, S("serial"))) {
        serial    = whole_number(v);
        n->serial = (u64)MAX(serial, 0);
        return serial > 0;
    }
    return true;
}

/**
 * Check the signature of a notice and read it.
 * @param file (Str)
 * @param open (const u8[32])
 * @param out (Notice*)
 * @param why (const char**)
 * @return (bool)
 */
bool notice_read(Str file, const u8 open[32], Notice* out, const char** why) {
    u8 sig[64];
    *out = (Notice){0};
    *why = "What the server sent is not a notice.";
    if (file.n < 130 || file.n > NOTICE_MAX || file.p[128] != '\n' ||
        !hex_read(str_sub(file, 0, 128), sig, 64))
        return false;
    Str text = str_sub(file, 129, file.n);
    *why     = "The notice is not signed by the makers of this browser.";
    if (!signature_ok(text, sig, open))
        return false;
    *why = "This browser is too old to read the notice.";
    if (!str_starts(text, S(NOTICE_HEAD)))
        return false;
    *why = "The notice is damaged.";
    for (size_t at = sizeof(NOTICE_HEAD) - 1; at < text.n;) {
        Str rest      = str_sub(text, at, text.n);
        ptrdiff_t end = str_find_ch(rest, '\n');
        if (end < 0)
            return false;
        Str line     = str_sub(rest, 0, (size_t)end);
        ptrdiff_t sp = str_find_ch(line, ' ');
        if (sp < 0 ||
            !notice_line(out, str_sub(line, 0, (size_t)sp), str_sub(line, (size_t)sp + 1, line.n)))
            return false;
        at += (size_t)end + 1;
    }
    *why = notice_fault(out);
    return !*why;
}

/**
 * Decide about a notice whose signature is good: signed notices of last year are signed, too.
 * @param n (const Notice*)
 * @param m (const NoticeMemory*)
 * @param version (Str) the one that runs
 * @param now (i64) seconds since 1970
 * @param why (const char**) set when it is refused
 * @return (NoticeVerdict)
 */
NoticeVerdict notice_judge(const Notice* n, const NoticeMemory* m, Str version, i64 now,
                           const char** why) {
    *why = NULL;
    if (strcmp(n->platform, notice_platform()))
        *why = "The notice is for another kind of computer.";
    else if (now > n->until)
        *why = "The notice is out of date, or the clock of this computer is wrong.";
    else if (n->serial < m->serial)
        *why = "The notice is older than one that was already here.";
    if (*why)
        return NOTICE_REFUSE;
    if (!strcmp(n->version, m->bad))
        return NOTICE_NOTHING;
    bool ours = n->from[0] ? str_eq(str_c(n->from), version)
                           : version_order(str_c(n->version), version) > 0;
    return ours ? NOTICE_TAKE : NOTICE_NOTHING;
}

/**
 * Tell whether a package is the one that a notice is about.
 * @param package (Str)
 * @param n (const Notice*)
 * @return (bool)
 */
bool package_matches(Str package, const Notice* n) {
    u8 sum[EVP_MAX_MD_SIZE];
    return (i64)package.n == n->size &&
           EVP_Digest(package.p, package.n, sum, NULL, EVP_sha512(), NULL) == 1 &&
           !memcmp(sum, n->sha512, 64);
}

/**
 * Inflate a package; false when it is none or longer than max bytes.
 * @param package (Str)
 * @param max (size_t)
 * @param out (Buf*)
 * @return (bool)
 */
bool package_plain(Str package, size_t max, Buf* out) {
    return str_starts(package, S(PACKAGE_HEAD)) &&
           inflate_raw(str_sub(package, sizeof(PACKAGE_HEAD) - 1, package.n), out, max);
}
