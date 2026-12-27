#include "vault.h"
#include "os.h"
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <stdio.h>

enum { SALT = 16, NONCE = 12, TAG = 16, PIECE = 1 << 20, DEEPEST = 16, PATH_LONGEST = 1024 };

#define MAGIC "GBLOCK1\n"

enum { E_END, E_DIR, E_FILE };

typedef struct Pack {
    int fd;
    u8 key[32];
    u64 at;
    Buf plain;
    size_t pos;
    u64 left;
    bool ok;
} Pack;

/**
 * Make the key of a file out of that of the profile and its salt.
 * @param key (const u8*) LOCK_KEY bytes
 * @param salt (const u8*)
 * @param out (u8[32])
 * @return (bool)
 */
static bool key_for(const u8* key, const u8* salt, u8 out[32]) {
    return HMAC(EVP_sha256(), key, LOCK_KEY, salt, SALT, out, NULL) != NULL;
}

/**
 * Seal or open a piece.
 * @param b (Pack*)
 * @param on (bool) seal
 * @param last (bool)
 * @param in (Str) with the tag at its end when it is opened
 * @param out (u8*) as many bytes, and TAG more for sealing
 * @return (bool)
 */
static bool piece(Pack* b, bool on, bool last, Str in, u8* out) {
    u8 nonce[NONCE]  = {[8] = last};
    const size_t len = on ? in.n : in.n - TAG;
    int n            = 0;
    for (int i = 0; i < 8; i++)
        nonce[i] = (u8)(b->at >> (8 * i));
    b->at++;
    EVP_CIPHER_CTX* c = EVP_CIPHER_CTX_new();
    const bool ok =
        c && EVP_CipherInit_ex(c, EVP_aes_256_gcm(), NULL, b->key, nonce, on) == 1 &&
        EVP_CipherUpdate(c, out, &n, (const u8*)in.p, (int)len) == 1 &&
        (on || EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_TAG, TAG, (void*)(in.p + len)) == 1) &&
        EVP_CipherFinal_ex(c, out + n, &n) == 1 &&
        (!on || EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_GET_TAG, TAG, out + len) == 1);
    EVP_CIPHER_CTX_free(c);
    return ok;
}

/**
 * Write the piece at hand.
 * @param b (Pack*)
 * @param last (bool)
 * @return (void)
 */
static void flush(Pack* b, bool last) {
    u8* out = xmalloc(b->plain.n + TAG);
    b->ok   = b->ok && piece(b, true, last, buf_str(&b->plain), out) &&
            os_write(b->fd, out, b->plain.n + TAG);
    b->plain.n = 0;
    free(out);
}

/**
 * Add bytes.
 * @param b (Pack*)
 * @param p (const void*)
 * @param n (size_t)
 * @return (void)
 */
static void put(Pack* b, const void* p, size_t n) {
    for (const char* s = p; n && b->ok;) {
        if (b->plain.n == PIECE)
            flush(b, false);
        const size_t some = MIN(n, PIECE - b->plain.n);
        buf_put(&b->plain, s, some);
        s += some;
        n -= some;
    }
}

/**
 * Add a file.
 * @param b (Pack*)
 * @param path (const char*)
 * @param head (const char*) what comes before its length
 * @param n (size_t)
 * @return (void)
 */
static void put_file(Pack* b, const char* path, const char* head, size_t n) {
    OsStat st;
    const int fd = os_open(path, OS_READ | OS_NOFOLLOW);
    char* some   = xmalloc(PIECE);
    b->ok        = b->ok && fd >= 0 && os_stat_fd(fd, &st);
    if (b->ok) {
        put(b, head, n);
        put(b, &st.size, sizeof st.size);
    }
    for (u64 left = b->ok ? st.size : 0; left && b->ok;) {
        const ptrdiff_t got = os_read(fd, some, MIN(left, (u64)PIECE));
        b->ok               = got > 0;
        if (got > 0) {
            put(b, some, (size_t)got);
            left -= (u64)got;
        }
    }
    if (fd >= 0)
        os_close(fd);
    OPENSSL_cleanse(some, PIECE);
    free(some);
}

/**
 * Add what is in a folder. Links and the like are left out: no part of the browser makes any.
 * @param b (Pack*)
 * @param folder (const char*) the one that is sealed
 * @param below (const char*) of it, "" or with a "/" at its end
 * @param depth (int)
 * @return (void)
 */
static void put_folder(Pack* b, const char* folder, const char* below, int depth) {
    Buf path = {0}, name = {0};
    buf_printf(&path, "%s/%s", folder, below);
    buf_putc(&path, 0);
    OsDir* d = os_dir_open(path.p);
    b->ok    = b->ok && d && depth < DEEPEST;
    for (const char* e; b->ok && (e = os_dir_next(d));) {
        OsStat st;
        if (!*below && !strcmp(e, "cache"))
            continue;
        path.n = name.n = 0;
        buf_printf(&path, "%s/%s%s", folder, below, e);
        buf_putc(&path, 0);
        if (!os_stat(path.p, &st) || !(st.dir || st.file))
            continue;
        const u16 n = (u16)(strlen(below) + strlen(e));
        b->ok       = strlen(below) + strlen(e) < PATH_LONGEST;
        buf_putc(&name, st.dir ? E_DIR : E_FILE);
        buf_put(&name, &n, sizeof n);
        buf_printf(&name, "%s%s", below, e);
        if (st.file) {
            put_file(b, path.p, name.p, name.n);
            continue;
        }
        put(b, name.p, name.n);
        buf_puts(&name, S("/"));
        buf_putc(&name, 0);
        put_folder(b, folder, name.p + 3, depth + 1);
    }
    os_dir_close(d);
    buf_free(&path);
    buf_free(&name);
}

/**
 * Write a folder into an encrypted file. The folder stays; the file is there whole or not at all.
 * @param folder (const char*)
 * @param file (const char*)
 * @param key (const u8*) LOCK_KEY bytes
 * @return (bool)
 */
bool folder_seal(const char* folder, const char* file, const u8* key) {
    Buf tmp = {0};
    u8 salt[SALT];
    buf_printf(&tmp, "%s.new", file);
    buf_putc(&tmp, 0);
    os_remove(tmp.p);
    Pack b = {.fd = os_open(tmp.p, OS_WRITE | OS_CREATE | OS_NEW), .ok = true};
    buf_reserve(&b.plain, PIECE);
    b.ok = b.fd >= 0 && RAND_bytes(salt, SALT) == 1 && key_for(key, salt, b.key) &&
           os_write(b.fd, MAGIC, sizeof MAGIC - 1) && os_write(b.fd, salt, SALT);
    put_folder(&b, folder, "", 0);
    put(&b, &(char){E_END}, 1);
    flush(&b, true);
    b.ok = b.ok && os_sync(b.fd);
    if (b.fd >= 0)
        os_close(b.fd);
    b.ok = b.ok && os_rename(tmp.p, file);
    if (!b.ok)
        os_remove(tmp.p);
    OPENSSL_cleanse(b.key, sizeof b.key);
    secret_free(&b.plain);
    buf_free(&tmp);
    return b.ok;
}

/**
 * Read bytes of the file itself.
 * @param fd (int)
 * @param p (char*)
 * @param n (size_t)
 * @return (bool) false when it has less
 */
static bool read_all(int fd, char* p, size_t n) {
    for (ptrdiff_t got; n; p += got, n -= (size_t)got)
        if ((got = os_read(fd, p, n)) <= 0)
            return false;
    return true;
}

/**
 * Read and open the next piece.
 * @param b (Pack*)
 * @return (void)
 */
static void fill(Pack* b) {
    const size_t n = (size_t)MIN(b->left, (u64)(PIECE + TAG));
    Buf in         = {0};
    buf_reserve(&in, n + 1);
    b->left -= n;
    b->plain.n = b->pos = 0;
    b->ok               = b->ok && n > TAG && read_all(b->fd, in.p, n) &&
            piece(b, false, !b->left, str_n(in.p, n), (u8*)b->plain.p);
    b->plain.n = b->ok ? n - TAG : 0;
    buf_free(&in);
}

/**
 * Take bytes.
 * @param b (Pack*)
 * @param p (void*) of n bytes
 * @param n (size_t)
 * @return (bool)
 */
static bool get(Pack* b, void* p, size_t n) {
    for (char* s = p; n && b->ok;) {
        if (b->pos == b->plain.n)
            fill(b);
        const size_t some = MIN(n, b->plain.n - b->pos);
        memcpy(s, b->plain.p + b->pos, some);
        b->pos += some;
        s += some;
        n -= some;
    }
    return b->ok;
}

/**
 * Write a file out of the bytes that follow.
 * @param b (Pack*)
 * @param path (const char*)
 * @return (void)
 */
static void get_file(Pack* b, const char* path) {
    u64 left     = 0;
    const int fd = os_open(path, OS_WRITE | OS_CREATE | OS_NEW | OS_NOFOLLOW);
    char* some   = xmalloc(PIECE);
    get(b, &left, sizeof left);
    b->ok = b->ok && fd >= 0;
    while (left && b->ok) {
        const size_t n = (size_t)MIN(left, (u64)PIECE);
        b->ok          = get(b, some, n) && os_write(fd, some, n);
        left -= n;
    }
    b->ok = b->ok && os_sync(fd);
    if (fd >= 0)
        os_close(fd);
    OPENSSL_cleanse(some, PIECE);
    free(some);
}

/**
 * Tell whether a name stays inside the folder.
 * @param s (Str)
 * @return (bool)
 */
static bool stays_in(Str s) {
    if (!s.n || s.p[0] == '/' || memchr(s.p, 0, s.n))
        return false;
    for (size_t i = 0; i < s.n;) {
        const ptrdiff_t end = str_find_ch(str_sub(s, i, s.n), '/');
        const Str part      = end < 0 ? str_sub(s, i, s.n) : str_sub(s, i, i + (size_t)end);
        if (!part.n || str_eq(part, S("..")))
            return false;
        i += part.n + 1;
    }
    return true;
}

/**
 * Write what is in an opened file into a folder.
 * @param b (Pack*)
 * @param folder (const char*)
 * @return (void)
 */
static void get_folder(Pack* b, const char* folder) {
    Buf path = {0};
    for (;;) {
        char kind, name[PATH_LONGEST];
        u16 n;
        if (!get(b, &kind, 1) || kind == E_END)
            break;
        b->ok = (kind == E_DIR || kind == E_FILE) && get(b, &n, sizeof n) && n <= sizeof name &&
                get(b, name, n) && stays_in(str_n(name, n));
        if (!b->ok)
            break;
        path.n = 0;
        buf_printf(&path, "%s/" STR_FMT, folder, STR_ARG(str_n(name, n)));
        buf_putc(&path, 0);
        if (kind == E_FILE)
            get_file(b, path.p);
        else
            b->ok = os_make_dir(path.p);
    }
    b->ok = b->ok && !b->left && b->pos == b->plain.n;
    buf_free(&path);
}

/**
 * Make a folder out of an encrypted file, which stays. It is there whole or not at all.
 * @param file (const char*)
 * @param folder (const char*) that is not there
 * @param key (const u8*) LOCK_KEY bytes
 * @return (bool)
 */
bool folder_unseal(const char* file, const char* folder, const u8* key) {
    Buf tmp = {0};
    char head[sizeof MAGIC - 1 + SALT];
    OsStat st;
    Pack b = {.fd = os_open(file, OS_READ | OS_NOFOLLOW)};
    buf_reserve(&b.plain, PIECE + TAG);
    buf_printf(&tmp, "%s.new", folder);
    buf_putc(&tmp, 0);
    if (os_exists(tmp.p))
        file_remove_all(tmp.p);
    b.ok = b.fd >= 0 && os_stat_fd(b.fd, &st) && st.size > sizeof head &&
           read_all(b.fd, head, sizeof head) && !memcmp(head, MAGIC, sizeof MAGIC - 1) &&
           key_for(key, (u8*)head + sizeof MAGIC - 1, b.key) && os_make_dir(tmp.p);
    if (b.ok) {
        b.left = st.size - sizeof head;
        get_folder(&b, tmp.p);
        b.ok = b.ok && os_rename(tmp.p, folder);
        if (!b.ok)
            file_remove_all(tmp.p);
    }
    if (b.fd >= 0)
        os_close(b.fd);
    OPENSSL_cleanse(b.key, sizeof b.key);
    secret_free(&b.plain);
    buf_free(&tmp);
    return b.ok;
}
