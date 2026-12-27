#include "otp.h"
#include "net.h"
#include <math.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <stdio.h>

/**
 * Read a key in Base32 (RFC 4648) as people copy it: in any case, with spaces or hyphens between
 * groups, with or without = at the end.
 * @param s (Str)
 * @param o (Otp*)
 * @return (bool)
 */
static bool read_key(Str s, Otp* o) {
    u32 bits = 0;
    int have = 0;
    bool end = false;
    o->n     = 0;
    for (size_t i = 0; i < s.n; i++) {
        const char c = s.p[i];
        if (c == ' ' || c == '-')
            continue;
        const char up = (char)(c >= 'a' && c <= 'z' ? c - 32 : c);
        const int v = up >= 'A' && up <= 'Z' ? up - 'A' : c >= '2' && c <= '7' ? c - '2' + 26 : -1;
        end |= c == '=';
        if (end && c == '=')
            continue;
        if (v < 0 || end || o->n >= sizeof o->key)
            return false;
        bits = bits << 5 | (u32)v;
        have += 5;
        if (have >= 8) {
            have -= 8;
            o->key[o->n++] = (u8)(bits >> have);
        }
    }
    return o->n >= 5;
}

/**
 * Read a number that has to be within limits.
 * @param s (Str)
 * @param least (int)
 * @param most (int)
 * @return (int) 0 when it is not
 */
static int number(Str s, int least, int most) {
    int v = 0;
    for (size_t i = 0; i < s.n; i++) {
        if (!ch_digit(s.p[i]) || v > most)
            return 0;
        v = v * 10 + (s.p[i] - '0');
    }
    return v >= least && v <= most ? v : 0;
}

/**
 * Take over one parameter of a link.
 * @param name (Str)
 * @param v (Str)
 * @param o (Otp*)
 * @return (bool) false when it cannot be done
 */
static bool take(Str name, Str v, Otp* o) {
    if (str_ieq(name, S("secret")))
        return read_key(v, o);
    if (str_ieq(name, S("digits")))
        return (o->digits = number(v, 6, 8)) != 0;
    if (str_ieq(name, S("period")))
        return (o->period = number(v, 1, 3600)) != 0;
    if (str_ieq(name, S("algorithm")))
        return (o->hash = str_ieq(v, S("SHA1"))     ? 1
                          : str_ieq(v, S("SHA256")) ? 256
                          : str_ieq(v, S("SHA512")) ? 512
                                                    : 0) != 0;
    return true;
}

/**
 * Read a key or a link.
 * @param s (Str)
 * @param out (Otp*)
 * @return (bool)
 */
bool otp_parse(Str s, Otp* out) {
    static const Str start = S("otpauth://totp/");
    s                      = str_trim(s);
    *out                   = (Otp){.hash = 1, .digits = 6, .period = 30};
    if (s.n > OTP_LONGEST)
        return false;
    if (s.n < start.n || !str_ieq(str_sub(s, 0, start.n), start))
        return read_key(s, out);
    const ptrdiff_t from = str_find_ch(s, '?'), hash = str_find_ch(s, '#');
    Str q = from < 0 ? S("") : str_sub(s, (size_t)from + 1, s.n);
    if (hash >= from && hash >= 0 && from >= 0)
        q = str_sub(s, (size_t)from + 1, (size_t)hash);
    bool ok = true;
    char hold[OTP_LONGEST + 1];
    while (q.n && ok) {
        const ptrdiff_t amp = str_find_ch(q, '&');
        const Str one       = amp < 0 ? q : str_sub(q, 0, (size_t)amp);
        const ptrdiff_t eq  = str_find_ch(one, '=');
        q                   = amp < 0 ? S("") : str_sub(q, (size_t)amp + 1, q.n);
        if (eq < 0)
            continue;
        size_t n = 0;
        for (size_t i = (size_t)eq + 1; i < one.n; i++) {
            const bool hex = one.p[i] == '%' && i + 2 < one.n && ch_hex(one.p[i + 1]) >= 0 &&
                             ch_hex(one.p[i + 2]) >= 0;
            hold[n++] = hex               ? (char)(ch_hex(one.p[i + 1]) << 4 | ch_hex(one.p[i + 2]))
                        : one.p[i] == '+' ? ' '
                                          : one.p[i];
            i += hex ? 2 : 0;
        }
        ok = take(str_sub(one, 0, (size_t)eq), str_n(hold, n), out);
    }
    OPENSSL_cleanse(hold, sizeof hold);
    return ok && out->n > 0;
}

/**
 * Tell whether a text is a key or a link that can be used.
 * @param s (Str)
 * @return (bool)
 */
bool otp_known(Str s) {
    Otp o;
    const bool ok = otp_parse(s, &o);
    OPENSSL_cleanse(&o, sizeof o);
    return ok;
}

/**
 * Compute the code for a moment.
 * @param o (const Otp*)
 * @param at (f64) wall_ms
 * @param out (char[12]) gets the digits
 * @return (bool)
 */
bool otp_code(const Otp* o, f64 at, char out[12]) {
    u8 count[8], mac[EVP_MAX_MD_SIZE];
    unsigned n         = 0;
    const EVP_MD* hash = o->hash == 512 ? EVP_sha512() : o->hash == 256 ? EVP_sha256() : EVP_sha1();
    u64 step           = (u64)floor(MAX(at, 0) / 1000 / o->period);
    for (int i = 7; i >= 0; i--, step >>= 8)
        count[i] = (u8)step;
    if (!HMAC(hash, o->key, (int)o->n, count, sizeof count, mac, &n) || n < 20)
        return false;
    const u8* p = mac + (mac[n - 1] & 15);
    u32 v       = (u32)(p[0] & 0x7f) << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
    v %= o->digits == 8 ? 100000000 : o->digits == 7 ? 10000000 : 1000000;
    snprintf(out, 12, "%0*u", o->digits, v);
    OPENSSL_cleanse(mac, sizeof mac);
    return true;
}

/**
 * Tell how long a code is good for.
 * @param o (const Otp*)
 * @param at (f64) wall_ms
 * @return (int) s
 */
int otp_left(const Otp* o, f64 at) {
    return o->period - (int)((u64)(MAX(at, 0) / 1000) % (u64)o->period);
}

/**
 * Append the link that stands for a key.
 * @param s (Str) a key, or a link already
 * @param site (Str)
 * @param user (Str)
 * @param out (Buf*)
 * @return (void)
 */
void otp_link(Str s, Str site, Str user, Buf* out) {
    s = str_trim(s);
    if (str_find(s, S("://")) >= 0) {
        buf_puts(out, s);
        return;
    }
    buf_puts(out, S("otpauth://totp/"));
    url_percent_encode(site, "component", out);
    buf_putc(out, ':');
    url_percent_encode(user, "component", out);
    buf_puts(out, S("?secret="));
    for (size_t i = 0; i < s.n; i++)
        if (s.p[i] != ' ' && s.p[i] != '-' && s.p[i] != '=')
            buf_putc(out, s.p[i]);
    buf_puts(out, S("&issuer="));
    url_percent_encode(site, "component", out);
}
