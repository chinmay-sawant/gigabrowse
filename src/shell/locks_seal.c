#include "vault.h"
#include "window_priv.h"
#include "os.h"
#include "package.h"
#include <errno.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <stdio.h>

enum { KEY = LOCK_KEY, NONCE = 12, TAG = 16 };

typedef enum { KEY_ASK, KEY_THERE, KEY_NONE, KEY_KEPT_BACK } KeyState;

static struct {
    char* dir;
    KeyState is;
    u8 key[KEY];
} known = {.is = KEY_ASK};

typedef struct Held {
    char file;
    char* sealed;
} Held;

static VEC(Held) held;

/**
 * Write the path of the key in the profile.
 * @param b (Buf*) empty; ends with a NUL
 * @param dir (const char*)
 * @return (const char*)
 */
static const char* key_path(Buf* b, const char* dir) {
    buf_printf(b, "%s/session.key", dir);
    buf_putc(b, 0);
    return b->p;
}

/**
 * Read the key in the profile.
 * @param dir (const char*)
 * @param key (u8*)
 * @return (KeyState)
 */
static KeyState file_key(const char* dir, u8* key) {
    Buf path     = {0};
    const int fd = os_open(key_path(&path, dir), OS_READ | OS_NOFOLLOW);

    KeyState is = fd >= 0 || errno == ENOENT ? KEY_NONE : KEY_KEPT_BACK;
    if (fd >= 0) {
        is = os_read(fd, key, KEY) == KEY ? KEY_THERE : KEY_NONE;
        os_close(fd);
    }
    buf_free(&path);
    return is;
}

/**
 * Write the key into the profile.
 * @param dir (const char*)
 * @param key (const u8*)
 * @return (bool)
 */
static bool file_key_put(const char* dir, const u8* key) {
    Buf path = {0};
    os_remove(key_path(&path, dir));
    const int fd  = os_open(path.p, OS_WRITE | OS_CREATE | OS_NEW);
    const bool ok = fd >= 0 && os_write(fd, key, KEY) && os_sync(fd);
    if (fd >= 0)
        os_close(fd);
    buf_free(&path);
    return ok;
}

/**
 * Read the key in the store of the system.
 * @param dir (const char*)
 * @param key (u8*)
 * @return (KeyState)
 */
static KeyState store_key(const char* dir, u8* key) {
    Buf name = {0}, text = {0};
    buf_printf(&name, "locks:%s", dir);
    buf_putc(&name, 0);
    const SecretState s = secret_read(name.p, &text);
    KeyState is         = s == SECRET_NONE || s == SECRET_NO_STORE ? KEY_NONE : KEY_KEPT_BACK;
    if (s == SECRET_OK)
        is = hex_read(buf_str(&text), key, KEY) ? KEY_THERE : KEY_NONE;
    secret_free(&text);
    buf_free(&name);
    return is;
}

/**
 * Put the key into the store of the system, and look whether it is there.
 * @param dir (const char*)
 * @param key (const u8*)
 * @return (bool)
 */
static bool store_key_put(const char* dir, const u8* key) {
    Buf name = {0}, text = {0};
    u8 back[KEY];
    buf_printf(&name, "locks:%s", dir);
    buf_putc(&name, 0);
    buf_reserve(&text, 2 * KEY + 1);
    hex_put(&text, key, KEY);
    const bool ok = secret_write(name.p, buf_str(&text)) == SECRET_OK &&
                    store_key(dir, back) == KEY_THERE && !memcmp(back, key, KEY);
    OPENSSL_cleanse(back, KEY);
    secret_free(&text);
    buf_free(&name);
    return ok;
}

/**
 * Look for the key of a profile. One in the profile is that of an earlier version, or of a time
 * when the system had no store: it counts, and moves.
 * @param dir (const char*)
 * @return (void)
 */
static void look_for_key(const char* dir) {
    set_z(&known.dir, str_c(dir));
    known.is = file_key(dir, known.key);
    if (known.is == KEY_THERE && store_key_put(dir, known.key)) {
        Buf path = {0};
        os_remove(key_path(&path, dir));
        buf_free(&path);
    }
    if (known.is == KEY_NONE)
        known.is = store_key(dir, known.key);
}

/**
 * Return the key of a profile for what is encrypted because of locks.
 * @param dir (const char*)
 * @param make (bool) one, if there is none
 * @param key (u8*) LOCK_KEY bytes
 * @return (bool)
 */
bool session_key(const char* dir, bool make, u8* key) {
    if (known.is == KEY_ASK || strcmp(known.dir, dir))
        look_for_key(dir);
    if (known.is == KEY_NONE && make && RAND_bytes(known.key, KEY) == 1 &&
        (store_key_put(dir, known.key) || file_key_put(dir, known.key)))
        known.is = KEY_THERE;
    if (known.is == KEY_THERE)
        memcpy(key, known.key, KEY);
    return known.is == KEY_THERE;
}

/**
 * Forget the key, as the profile is closed, and lines that wait for it.
 * @return (void)
 */
void session_key_forget(void) {
    OPENSSL_cleanse(known.key, KEY);
    free(known.dir);
    known.dir = NULL;
    known.is  = KEY_ASK;
    for (size_t i = 0; i < held.n; i++)
        free(held.p[i].sealed);
    vec_free(&held);
}

/**
 * Keep a line that could not be opened, if that is for want of the key: it is written again as it
 * is, and opened by a later run that gets the key.
 * @param file (char)
 * @param sealed (Str)
 * @return (void)
 */
void session_hold(char file, Str sealed) {
    if (known.is != KEY_KEPT_BACK)
        return;
    for (size_t i = 0; i < held.n; i++)
        if (held.p[i].file == file && str_eq(str_c(held.p[i].sealed), sealed))
            return;
    vec_push(&held, (Held){file, str_dupz(sealed)});
}

/**
 * Append the lines that wait for the key.
 * @param file (char)
 * @param out (Buf*)
 * @return (void)
 */
void session_held(char file, Buf* out) {
    for (size_t i = 0; i < held.n; i++)
        if (held.p[i].file == file)
            put_rec(out, 2, (Str[]){S("sealed"), str_c(held.p[i].sealed)});
}

/**
 * Run the cipher over some bytes.
 * @param on (bool) seal, not open
 * @param key (const u8*)
 * @param nonce (const u8*)
 * @param in (Str)
 * @param out (u8*) as many bytes
 * @param tag (u8*) is made, or has to fit
 * @return (bool)
 */
static bool run(bool on, const u8* key, const u8* nonce, Str in, u8* out, u8* tag) {
    EVP_CIPHER_CTX* c = EVP_CIPHER_CTX_new();
    int n             = 0;
    bool ok           = c && EVP_CipherInit_ex(c, EVP_aes_256_gcm(), NULL, key, nonce, on) == 1 &&
              EVP_CipherUpdate(c, out, &n, (const u8*)in.p, (int)in.n) == 1 &&
              (on || EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_TAG, TAG, tag) == 1) &&
              EVP_CipherFinal_ex(c, out + n, &n) == 1 &&
              (!on || EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_GET_TAG, TAG, tag) == 1);
    EVP_CIPHER_CTX_free(c);
    return ok;
}

/**
 * Append text in a form that only the key of the profile opens, in letters and digits.
 * @param dir (const char*) of the profile
 * @param text (Str)
 * @param out (Buf*)
 * @return (bool) false: nothing was appended
 */
bool session_seal(const char* dir, Str text, Buf* out) {
    u8 key[KEY], nonce[NONCE];
    if (!dir || !text.n || text.n > 1 << 28 || !session_key(dir, true, key) ||
        RAND_bytes(nonce, NONCE) != 1)
        return false;
    u8* box = xcalloc(NONCE + text.n + TAG, 1);
    memcpy(box, nonce, NONCE);
    bool ok = run(true, key, nonce, text, box + NONCE, box + NONCE + text.n);
    if (ok) {
        size_t n = NONCE + text.n + TAG;
        buf_reserve(out, (n + 2) / 3 * 4 + 1);
        out->n += (size_t)EVP_EncodeBlock((u8*)out->p + out->n, box, (int)n);
    }
    free(box);
    return ok;
}

/**
 * Open what session_seal made.
 * @param dir (const char*)
 * @param sealed (Str)
 * @param out (Buf*) gets the text
 * @return (bool) false when it was changed, or the key is another
 */
bool session_unseal(const char* dir, Str sealed, Buf* out) {
    u8 key[KEY];
    if (!dir || sealed.n % 4 || sealed.n < 40 || sealed.n > 1 << 29 ||
        !session_key(dir, false, key))
        return false;
    u8* box = xcalloc(sealed.n / 4 * 3 + 1, 1);
    int got = EVP_DecodeBlock(box, (const u8*)sealed.p, (int)sealed.n);
    for (size_t i = sealed.n; got > 0 && i > sealed.n - 2 && sealed.p[i - 1] == '='; i--)
        got--;
    bool ok = got > NONCE + TAG;
    if (ok) {
        size_t n = (size_t)got - NONCE - TAG;
        buf_reserve(out, n + 1);
        ok = run(false, key, box, (Str){(char*)box + NONCE, n}, (u8*)out->p + out->n,
                 box + NONCE + n);
        out->n += ok ? n : 0;
    }
    free(box);
    return ok;
}
