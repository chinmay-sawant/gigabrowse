#include "passkeys.h"
#include "ctap.h"
#include "os.h"
#include <openssl/crypto.h>
#include <openssl/rand.h>
#include <openssl/x509.h>
#include <stdio.h>
#include <stdlib.h>

enum {
    F_KIND,
    F_ID,
    F_RP,
    F_USER,
    F_NAME,
    F_SHOWN,
    F_MADE,
    F_USED,
    F_HOW,
    F_KEY,
    F_SECRET,
    F_BLOB,
    F_REFUSED,
    F__N
};

#define LINE "passkey"
#define ENCLAVE "enclave"
#define SOFT "soft"
#define MOST 2000
#define BLOB_MOST 4096
#define SHOWN_NAME 200

static char* folder;
static VEC(Passkey) keys;
static SecretState state;
static bool tried;
static Buf removed;

/**
 * Return the name of the secret of this profile.
 * @return (char*) to be freed
 */
static char* store_name(void) {
    Buf b = {0};
    buf_printf(&b, "passkeys:%s", folder ? folder : "in memory");
    buf_putc(&b, 0);
    return b.p;
}

/**
 * Forget the list.
 * @return (void)
 */
static void drop(void) {
    for (size_t i = 0; i < keys.n; i++) {
        Passkey* k = &keys.p[i];
        free(k->rp);
        free(k->name);
        free(k->shown);
        free((char*)k->id.p);
        free((char*)k->user.p);
    }
    vec_free(&keys);
}

/**
 * Read the secret.
 * @param out (Buf*) free it with secret_free
 * @return (SecretState)
 */
static SecretState load(Buf* out) {
    if (!folder && secrets_live())
        return SECRET_FAILED;
    char* name          = store_name();
    const SecretState s = secret_read(name, out);
    free(name);
    return s;
}

/**
 * Decode a field.
 * @param s (Str)
 * @return (Str) malloc'd
 */
static Str unpacked(Str s) {
    Buf b = {0};
    if (!base64url_get(s, &b))
        b.n = 0;
    const Str out = str_n(str_dupz(buf_str(&b)), b.n);
    OPENSSL_cleanse(b.p, b.n);
    buf_free(&b);
    return out;
}

/**
 * Tell whether a line is a passkey, and has all that belongs to one.
 * @param f (const Str*)
 * @param n (int)
 * @return (bool)
 */
static bool whole(const Str* f, int n) {
    return n > F_KEY && str_eq(f[F_KIND], S(LINE)) && f[F_ID].n && f[F_RP].n && f[F_KEY].n;
}

/**
 * Order by site, then by name, then by age.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_site(const void* a, const void* b) {
    const Passkey *x = a, *y = b;
    int c = strcmp(x->rp, y->rp);
    c     = c ? c : strcmp(x->name, y->name);
    return c ? c : (x->made > y->made) - (x->made < y->made);
}

/**
 * Make the list from the secret.
 * @param text (Buf*) taken apart
 * @return (void)
 */
static void read_list(Buf* text) {
    drop();
    Str f[F__N];
    size_t pos = 0;
    for (int n; (n = next_rec(text, &pos, f, F__N)) != 0;) {
        if (!whole(f, n) || keys.n >= MOST)
            continue;
        vec_push(&keys, (Passkey){.rp      = str_dupz(f[F_RP]),
                                  .name    = str_dupz(f[F_NAME]),
                                  .shown   = str_dupz(f[F_SHOWN]),
                                  .id      = unpacked(f[F_ID]),
                                  .user    = unpacked(f[F_USER]),
                                  .made    = strtod(f[F_MADE].p, NULL),
                                  .used    = strtod(f[F_USED].p, NULL),
                                  .refused = n > F_REFUSED && str_eq(f[F_REFUSED], S("1"))});
    }
    if (keys.n)
        qsort(keys.p, keys.n, sizeof *keys.p, by_site);
}

/**
 * Read the list when that was not done.
 * @return (SecretState) SECRET_OK also when there is nothing yet
 */
SecretState passkeys_state(void) {
    if (!tried) {
        Buf b = {0};
        state = load(&b);
        read_list(&b);
        secret_free(&b);
        if (state == SECRET_NONE)
            state = SECRET_OK;
        tried = true;
    }
    return state;
}

/**
 * Use the passkeys of a profile from now on.
 * @param dir (const char*)
 * @return (void)
 */
void passkeys_open(const char* dir) {
    passkeys_close();
    Buf real = {0};
    folder   = os_full_path(dir, &real) ? str_dupz(str_c(real.p)) : NULL;
    buf_free(&real);
}

/**
 * Have the store read again: the user may have let us meanwhile.
 * @return (void)
 */
void passkeys_retry(void) { tried = false; }

/**
 * Forget all that is in memory.
 * @return (void)
 */
void passkeys_close(void) {
    drop();
    secret_free(&removed);
    free(folder);
    folder = NULL;
    tried  = false;
}

/**
 * Return how many there are.
 * @return (size_t)
 */
size_t passkeys_count(void) { return passkeys_state() == SECRET_OK ? keys.n : 0; }

/**
 * Return one of them.
 * @param i (size_t)
 * @return (const Passkey*)
 */
const Passkey* passkey_at(size_t i) { return &keys.p[i]; }

/**
 * Write the secret with one line changed, and read the list again.
 * @param id (Str) whose line goes; empty: none
 * @param line (Str) what comes instead; empty: nothing
 * @param was (Buf*) gets the line that went, or NULL
 * @return (bool) false: nothing has changed
 */
static bool change(Str id, Str line, Buf* was) {
    Buf text = {0}, next = {0}, one = {0}, packed = {0};
    const SecretState s = load(&text);
    if (s != SECRET_OK && s != SECRET_NONE)
        return false;
    base64url_put(id, &packed);
    for (Str rest = buf_str(&text); rest.n;) {
        const ptrdiff_t end = str_find_ch(rest, '\n');
        const Str raw       = end < 0 ? rest : str_sub(rest, 0, (size_t)end);
        rest                = end < 0 ? S("") : str_sub(rest, (size_t)end + 1, rest.n);
        Str f[F__N];
        size_t pos = 0;
        one.n      = 0;
        buf_puts(&one, raw);
        const int n = next_rec(&one, &pos, f, F__N);
        if (whole(f, n) && id.n && str_eq(f[F_ID], buf_str(&packed))) {
            if (was)
                buf_puts(was, raw);
            if (line.n)
                buf_puts(&next, line);
            line = S("");
            continue;
        }
        if (raw.n) {
            buf_puts(&next, raw);
            buf_putc(&next, '\n');
        }
    }
    if (line.n)
        buf_puts(&next, line);
    if (!next.n)
        buf_puts(&next, S("empty\n"));
    char* name    = store_name();
    const bool ok = secret_write(name, buf_str(&next)) == SECRET_OK;
    free(name);
    if (ok) {
        state = SECRET_OK;
        tried = true;
        read_list(&next);
        KEEP_APP;
        app_enter(app_home());
        pages_touch(LIB_PASSKEYS);
    }
    secret_free(&text);
    secret_free(&next);
    secret_free(&one);
    buf_free(&packed);
    return ok;
}

typedef struct KeyLine {
    Buf text;
    Str f[F__N];
} KeyLine;

/**
 * Read the line of a passkey.
 * @param id (Str)
 * @param out (KeyLine*) free its text with secret_free
 * @return (bool)
 */
static bool line_of(Str id, KeyLine* out) {
    Buf packed = {0};
    *out       = (KeyLine){0};
    if (load(&out->text) != SECRET_OK)
        return false;
    base64url_put(id, &packed);
    size_t pos = 0;
    bool found = false;
    for (int n; !found && (n = next_rec(&out->text, &pos, out->f, F__N)) != 0;) {
        found = whole(out->f, n) && str_eq(out->f[F_ID], buf_str(&packed));
        for (int i = n; i < F__N; i++)
            out->f[i] = S("");
    }
    buf_free(&packed);
    return found;
}

/**
 * Write the line of a passkey again.
 * @param id (Str)
 * @param l (const KeyLine*)
 * @return (bool)
 */
static bool line_put(Str id, const KeyLine* l) {
    Buf b = {0};
    put_rec(&b, F__N, l->f);
    const bool ok = change(id, buf_str(&b), NULL);
    secret_free(&b);
    return ok;
}

/**
 * Remove a passkey for good, but for passkey_undo().
 * @param id (Str)
 * @return (bool)
 */
bool passkey_remove(Str id) {
    Buf was = {0};
    if (!change(id, S(""), &was) || !was.n) {
        secret_free(&was);
        return false;
    }
    secret_free(&removed);
    buf_putc(&was, '\n');
    removed = was;
    return true;
}

/**
 * Bring back the one that was removed last.
 * @return (bool)
 */
bool passkey_undo(void) {
    if (!removed.n || !change(S(""), buf_str(&removed), NULL))
        return false;
    secret_free(&removed);
    return true;
}

/**
 * Tell whether a list of a request has an id.
 * @param a (const AuthnAsk*)
 * @param id (Str)
 * @return (bool)
 */
static bool listed(const AuthnAsk* a, Str id) {
    for (size_t i = 0; i < a->ids.n; i++)
        if (str_eq(a->ids.p[i].id, id))
            return true;
    return false;
}

/**
 * Return when a passkey was used last, or made.
 * @param k (const Passkey*)
 * @return (f64)
 */
static f64 last_of(const Passkey* k) { return MAX(k->used, k->made); }

/**
 * List the passkeys that a request to sign in can be answered with, used last first.
 * @param a (const AuthnAsk*)
 * @param out (const Passkey**)
 * @param max (size_t)
 * @return (size_t) how many there are, which may be more
 */
size_t passkeys_for(const AuthnAsk* a, const Passkey** out, size_t max) {
    size_t n = 0;
    for (size_t i = 0; i < passkeys_count(); i++) {
        const Passkey* k = &keys.p[i];
        if (!str_eq(str_c(k->rp), a->rp) || (a->ids.n ? !listed(a, k->id) : k->refused))
            continue;
        size_t at = MIN(n, max);
        for (; at && last_of(out[at - 1]) < last_of(k); at--)
            if (at < max)
                out[at] = out[at - 1];
        if (at < max)
            out[at] = k;
        n++;
    }
    return n;
}

/**
 * Tell whether one of the credentials that are not to be made again is here.
 * @param a (const AuthnAsk*)
 * @return (bool)
 */
bool passkeys_excluded(const AuthnAsk* a) {
    const Passkey* one;
    return a->create && a->ids.n && passkeys_for(a, &one, 1) > 0;
}

/**
 * Tell whether a passkey of the kind that is asked for can be made here.
 * @param a (const AuthnAsk*)
 * @return (bool)
 */
bool passkeys_can(const AuthnAsk* a) {
    enum { ES256 = -7 };

    for (int i = 0; i < a->nalgs; i++)
        if (a->algs[i] == ES256)
            return a->attach != ATTACH_KEY && secret_proves() && passkeys_state() == SECRET_OK;
    return !a->create;
}

/**
 * Compute the results of prf for a passkey.
 * @param a (const AuthnAsk*)
 * @param id (Str)
 * @param secret (Str) of the passkey
 * @param out (AuthnAnswer*)
 * @return (void)
 */
static void do_prf(const AuthnAsk* a, Str id, Str secret, AuthnAnswer* out) {
    const AuthnSalts* s = NULL;
    u8 salt[32], got[32];
    for (size_t i = 0; i < a->salts.n; i++)
        if (str_eq(a->salts.p[i].id, id) || (!s && !a->salts.p[i].id.n))
            s = &a->salts.p[i];
    out->prf_on = secret.n == 32;
    if (!s || !out->prf_on)
        return;
    prf_salt(s->first, salt);
    hmac256(secret, str_n((char*)salt, sizeof salt), got);
    out->prf_first = arena_str(&out->mem, str_n((char*)got, sizeof got));
    if (s->two) {
        prf_salt(s->second, salt);
        hmac256(secret, str_n((char*)salt, sizeof salt), got);
        out->prf_second = arena_str(&out->mem, str_n((char*)got, sizeof got));
    }
    OPENSSL_cleanse(got, sizeof got);
}

/**
 * Append what the user is asked for by macOS, after "... is trying to".
 * @param b (Buf*)
 * @param what (const char*)
 * @param rp (Str)
 * @return (const char*)
 */
static const char* reason(Buf* b, const char* what, Str rp) {
    buf_puts(b, tr_text(str_c(what)));
    buf_puts(b, str_cut(rp, 100));
    buf_putc(b, 0);
    return b->p;
}

/**
 * Make a key in software, for a Mac without a Secure Enclave and for tests.
 * @param blob (Buf*) its private half
 * @param xy (u8[64])
 * @return (bool)
 */
static bool soft_make(Buf* blob, u8 xy[64]) {
    EVP_PKEY* key = ec_new();
    u8* der       = NULL;
    const int n   = key ? i2d_PrivateKey(key, &der) : 0;
    if (n > 0) {
        buf_put(blob, der, (size_t)n);
        ec_point(key, xy);
        OPENSSL_clear_free(der, (size_t)n);
    }
    EVP_PKEY_free(key);
    return n > 0;
}

/**
 * Sign with a key in software.
 * @param blob (Str)
 * @param data (Str)
 * @param sig (Buf*)
 * @return (bool)
 */
static bool soft_sign(Str blob, Str data, Buf* sig) {
    const u8* p   = (const u8*)blob.p;
    EVP_PKEY* key = d2i_AutoPrivateKey(NULL, &p, (long)blob.n);
    EVP_MD_CTX* m = EVP_MD_CTX_new();
    u8 out[200];
    size_t n      = sizeof out;
    const bool ok = key && EVP_DigestSignInit(m, NULL, EVP_sha256(), NULL, key) == 1 &&
                    EVP_DigestSign(m, out, &n, (const u8*)data.p, data.n) == 1;
    if (ok)
        buf_put(sig, out, n);
    EVP_MD_CTX_free(m);
    EVP_PKEY_free(key);
    return ok;
}

/**
 * Append bytes in base64url to an arena.
 * @param mem (Arena*)
 * @param s (Str)
 * @return (Str)
 */
static Str packed(Arena* mem, Str s) {
    Buf b = {0};
    base64url_put(s, &b);
    const Str out = arena_str(mem, b.n ? buf_str(&b) : S(""));
    secret_free(&b);
    return out;
}

/**
 * Overwrite and free an arena with secrets.
 * @param f (const Str[F__N]) the fields that are secret
 * @param mem (Arena*)
 * @return (void)
 */
static void wipe(const Str f[F__N], Arena* mem) {
    OPENSSL_cleanse((char*)f[F_KEY].p, f[F_KEY].n);
    OPENSSL_cleanse((char*)f[F_SECRET].p, f[F_SECRET].n);
    arena_free(mem);
}

/**
 * Make a passkey and keep it. One of the same user on the same site goes.
 * @param a (const AuthnAsk*)
 * @param client (Str)
 * @param wanted (bool (*)(const void* ud)) asked once the owner has agreed, or NULL
 * @param ud (const void*) for wanted
 * @param out (AuthnAnswer*)
 * @return (AuthnResult)
 */
AuthnResult passkey_make(const AuthnAsk* a, Str client, bool (*wanted)(const void* ud),
                         const void* ud, AuthnAnswer* out) {
    static const u8 no_make[16] = {0};
    u8 id[32], secret[32], xy[64];
    Buf why = {0}, blob = {0}, cose = {0}, data = {0}, line = {0};
    char made[40];
    Arena mem = {0};
    const bool owner =
        secret_owner(reason(&why, "create a passkey for ", a->rp)) && (!wanted || wanted(ud));
    const bool enclaved = owner && enclave_make(&blob, xy);
    const Str name      = str_n((char*)id, sizeof id);
    bool ok = owner && (enclaved || soft_make(&blob, xy)) && RAND_bytes(id, sizeof id) == 1 &&
              RAND_bytes(secret, sizeof secret) == 1;
    if (ok) {
        cose_put(&cose, -7, xy);
        authdata_put(&data, a->rp, AUTH_UP | AUTH_UV | AUTH_AT, 0);
        authdata_put_key(&data, no_make, name, buf_str(&cose));
        ok = answer_made(out, buf_str(&data));
    }
    if (ok) {
        snprintf(made, sizeof made, "%.0f", wall_ms());
        const Str f[F__N] = {[F_KIND]    = S(LINE),
                             [F_ID]      = packed(&mem, name),
                             [F_RP]      = a->rp,
                             [F_USER]    = packed(&mem, a->user),
                             [F_NAME]    = str_cut(a->user_name, SHOWN_NAME),
                             [F_SHOWN]   = str_cut(a->user_shown, SHOWN_NAME),
                             [F_MADE]    = str_c(made),
                             [F_USED]    = S("0"),
                             [F_HOW]     = enclaved ? S(ENCLAVE) : S(SOFT),
                             [F_KEY]     = packed(&mem, buf_str(&blob)),
                             [F_SECRET]  = packed(&mem, str_n((char*)secret, sizeof secret)),
                             [F_BLOB]    = S(""),
                             [F_REFUSED] = S("")};
        Str old           = S("");
        for (size_t i = 0; i < passkeys_count(); i++)
            if (str_eq(str_c(keys.p[i].rp), a->rp) && str_eq(keys.p[i].user, a->user))
                old = arena_str(&mem, keys.p[i].id);
        put_rec(&line, F__N, f);
        ok = keys.n < MOST && change(old, buf_str(&line), NULL);
        if (a->prf)
            do_prf(a, name, str_n((char*)secret, sizeof secret), out);
        wipe(f, &mem);
    }
    out->client   = arena_str(&out->mem, client);
    out->resident = 1;
    out->here     = true;
    out->via      = VIA_INTERNAL;
    out->blob_can = a->large;
    OPENSSL_cleanse(secret, sizeof secret);
    buf_free(&why);
    secret_free(&blob);
    secret_free(&line);
    buf_free(&cose);
    buf_free(&data);
    return ok ? AUTHN_OK : AUTHN_DENIED;
}

/**
 * Do what largeBlob asks for.
 * @param a (const AuthnAsk*)
 * @param l (KeyLine*) its field is changed when something is written
 * @param mem (Arena*)
 * @param out (AuthnAnswer*)
 * @return (void)
 */
static void do_blob(const AuthnAsk* a, KeyLine* l, Arena* mem, AuthnAnswer* out) {
    if (a->blob_read && l->f[F_BLOB].n) {
        Buf b         = {0};
        out->blob_has = base64url_get(l->f[F_BLOB], &b);
        out->blob     = arena_str(&out->mem, buf_str(&b));
        buf_free(&b);
    }
    if (a->blob_write && a->blob.n <= BLOB_MOST) {
        l->f[F_BLOB]    = packed(mem, a->blob);
        out->blob_wrote = true;
    }
}

/**
 * Sign in with a passkey.
 * @param a (const AuthnAsk*)
 * @param id (Str)
 * @param client (Str)
 * @param out (AuthnAnswer*)
 * @return (AuthnResult)
 */
AuthnResult passkey_sign(const AuthnAsk* a, Str id, Str client, AuthnAnswer* out) {
    KeyLine l;
    Buf key = {0}, secret = {0}, data = {0}, sig = {0}, why = {0};
    Arena mem = {0};
    char used[40];
    u8 hash[32], digest[32];
    bool ok = line_of(id, &l) && str_eq(l.f[F_RP], a->rp) && base64url_get(l.f[F_KEY], &key) &&
              base64url_get(l.f[F_SECRET], &secret);
    if (ok) {
        sha256(client, hash);
        authdata_put(&data, a->rp, AUTH_UP | AUTH_UV, 0);
        out->auth = arena_str(&out->mem, buf_str(&data));
        buf_put(&data, hash, sizeof hash);
        sha256(buf_str(&data), digest);
        const char* say = reason(&why, "sign in to ", a->rp);
        ok              = str_eq(l.f[F_HOW], S(ENCLAVE))
                              ? enclave_sign(buf_str(&key), digest, say, &sig)
                              : secret_owner(say) && soft_sign(buf_str(&key), buf_str(&data), &sig);
    }
    if (ok) {
        Buf user    = {0};
        out->id     = arena_str(&out->mem, id);
        out->sig    = arena_str(&out->mem, buf_str(&sig));
        out->client = arena_str(&out->mem, client);
        out->here   = true;
        base64url_get(l.f[F_USER], &user);
        out->user = arena_str(&out->mem, user.n ? buf_str(&user) : S(""));
        buf_free(&user);
        if (a->prf)
            do_prf(a, id, buf_str(&secret), out);
        do_blob(a, &l, &mem, out);
        if (!app.prof.incognito || out->blob_wrote) {
            snprintf(used, sizeof used, "%.0f", wall_ms());
            l.f[F_USED]    = app.prof.incognito ? l.f[F_USED] : str_c(used);
            l.f[F_REFUSED] = S("");
            out->blob_wrote &= line_put(id, &l);
        }
    }
    secret_free(&l.text);
    secret_free(&key);
    secret_free(&secret);
    buf_free(&data);
    buf_free(&sig);
    buf_free(&why);
    arena_free(&mem);
    return ok ? AUTHN_OK : AUTHN_DENIED;
}

/**
 * Note whether a site still takes a passkey.
 * @param k (const Passkey*)
 * @param refused (bool)
 * @return (void)
 */
static void mark(const Passkey* k, bool refused) {
    if (k->refused == refused)
        return;
    Str id = str_n(str_dupz(k->id), k->id.n);
    KeyLine l;
    if (line_of(id, &l)) {
        l.f[F_REFUSED] = refused ? S("1") : S("");
        line_put(id, &l);
    }
    secret_free(&l.text);
    free((char*)id.p);
}

/**
 * Take a new name of a user over.
 * @param k (const Passkey*)
 * @param s (const AuthnSignal*)
 * @return (void)
 */
static void rename_user(const Passkey* k, const AuthnSignal* s) {
    const Str name = str_cut(s->name, SHOWN_NAME), shown = str_cut(s->shown, SHOWN_NAME);
    if (str_eq(str_c(k->name), name) && str_eq(str_c(k->shown), shown))
        return;
    Str id = str_n(str_dupz(k->id), k->id.n);
    KeyLine l;
    if (line_of(id, &l)) {
        l.f[F_NAME]  = name;
        l.f[F_SHOWN] = shown;
        line_put(id, &l);
    }
    secret_free(&l.text);
    free((char*)id.p);
}

/**
 * Take note of what a site says about its passkeys. None is deleted for that: it is only no longer
 * offered, and the user can look at it. What is said in a private window is not written down.
 * @param s (const AuthnSignal*)
 * @return (void)
 */
void passkeys_signal(const AuthnSignal* s) {
    if (app.prof.incognito)
        return;
    for (size_t i = 0; i < passkeys_count(); i++) {
        const Passkey* k = &keys.p[i];
        bool named       = false;
        if (!str_eq(str_c(k->rp), s->rp))
            continue;
        for (size_t n = 0; n < s->n; n++)
            named |= str_eq(s->ids[n], k->id);
        if (s->kind == SIGNAL_UNKNOWN && named)
            mark(k, true);
        else if (s->kind == SIGNAL_ACCEPTED && str_eq(k->user, s->user))
            mark(k, !named);
        else if (s->kind == SIGNAL_DETAILS && str_eq(k->user, s->user))
            rename_user(k, s);
    }
}
