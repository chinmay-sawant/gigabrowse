#include "ext.h"
#include "image.h"
#include "os.h"
#include <openssl/evp.h>
#include <openssl/sha.h>
#include <openssl/x509.h>
#include <stdio.h>

enum { FILES_MAX = 20000, HEADER_MAX = 1 << 20, PROOFS_MAX = 16 };

#define ARCHIVE_MAX ((size_t)512 << 20)
#define FILE_MAX ((size_t)128 << 20)

typedef struct PackFile {
    u32 at, packed, size;
    u16 method;
} PackFile;

struct ExtPack {
    Str map;
    Str zip;
    Map files;
    VEC(PackFile) list;
    Buf key;
    char* folder;
};

/**
 * Read a little-endian number of two bytes.
 * @param p (const char*)
 * @return (u32)
 */
static u32 le16(const char* p) { return (u32)(u8)p[0] | (u32)(u8)p[1] << 8; }

/**
 * Read a little-endian number of four bytes.
 * @param p (const char*)
 * @return (u32)
 */
static u32 le32(const char* p) { return le16(p) | le16(p + 2) << 16; }

/**
 * Tell whether a name is a path that stays inside the package.
 * @param name (Str)
 * @return (bool)
 */
bool ext_name_ok(Str name) {
    if (!name.n || name.n > 1000 || name.p[0] == '/' || memchr(name.p, 0, name.n) ||
        memchr(name.p, '\\', name.n))
        return false;
    for (size_t a = 0; a <= name.n;) {
        size_t b = a;
        while (b < name.n && name.p[b] != '/')
            b++;
        Str part = str_sub(name, a, b);
        if (!part.n || str_eq(part, S(".")) || str_eq(part, S("..")))
            return false;
        a = b + 1;
    }
    return true;
}

/**
 * Write the identifier that belongs to a public key: half its hash in the letters a to p.
 * @param bytes (Str)
 * @param out (char[33])
 * @return (void)
 */
void ext_id_of(Str bytes, char out[33]) {
    u8 sum[SHA256_DIGEST_LENGTH];
    SHA256((const u8*)bytes.p, bytes.n, sum);
    for (int i = 0; i < 32; i++)
        out[i] = (char)('a' + (sum[i / 2] >> (i % 2 ? 0 : 4) & 15));
    out[32] = 0;
}

/**
 * Take the next field off a message; only fields that hold bytes come back.
 * @param s (Str*)
 * @param field (u64*)
 * @param bytes (Str*)
 * @return (bool) false at the end or when it is damaged
 */
static bool next_field(Str* s, u64* field, Str* bytes) {
    u64 v[2] = {0};
    for (int k = 0; k < 2; k++) {
        int shift = 0;
        u8 b      = 0x80;
        for (; s->n && b & 0x80 && shift < 63; shift += 7) {
            b = (u8)s->p[0];
            v[k] |= (u64)(b & 0x7f) << shift;
            *s = str_sub(*s, 1, s->n);
        }
        if (b & 0x80)
            return false;
    }
    if ((v[0] & 7) != 2 || v[1] > s->n)
        return false;
    *field = v[0] >> 3;
    *bytes = str_sub(*s, 0, (size_t)v[1]);
    *s     = str_sub(*s, (size_t)v[1], s->n);
    return true;
}

/**
 * Tell whether a signature with SHA-256 over the parts of a text fits a public key.
 * @param key (Str) SubjectPublicKeyInfo
 * @param sig (Str)
 * @param type (int) EVP_PKEY_RSA or EVP_PKEY_EC
 * @param parts (const Str*)
 * @param n (int)
 * @return (bool)
 */
static bool signature_ok(Str key, Str sig, int type, const Str* parts, int n) {
    const u8* p     = (const u8*)key.p;
    EVP_PKEY* pk    = d2i_PUBKEY(NULL, &p, (long)key.n);
    EVP_MD_CTX* ctx = EVP_MD_CTX_new();
    bool ok         = pk && ctx && p == (const u8*)key.p + key.n && EVP_PKEY_base_id(pk) == type &&
              EVP_DigestVerifyInit(ctx, NULL, EVP_sha256(), NULL, pk) == 1;
    for (int i = 0; i < n && ok; i++)
        ok = EVP_DigestVerifyUpdate(ctx, parts[i].p, parts[i].n) == 1;
    ok = ok && EVP_DigestVerifyFinal(ctx, (const u8*)sig.p, sig.n) == 1;
    EVP_MD_CTX_free(ctx);
    EVP_PKEY_free(pk);
    return ok;
}

/**
 * Check the header of a .crx file: every signature in it has to be good, and the key that the
 * extension is named after has to be among them.
 * @param p (ExtPack*) zip is what was signed; gets the key
 * @param header (Str)
 * @return (bool)
 */
static bool header_ok(ExtPack* p, Str header) {
    enum { RSA = 2, ECDSA = 3, SIGNED = 10000 };

    u64 field, inner;
    Str bytes, value, data = {0}, id = {0};
    for (Str s = header; next_field(&s, &field, &bytes);)
        if (field == SIGNED)
            data = bytes;
    for (Str s = data; next_field(&s, &field, &bytes);)
        if (field == 1)
            id = bytes;
    char size[4] = {(char)data.n, (char)(data.n >> 8), (char)(data.n >> 16), (char)(data.n >> 24)};
    Str parts[]  = {S("CRX3 SignedData\0"), str_n(size, 4), data, p->zip};
    int proofs   = 0;
    for (Str s = header; id.n == 16 && next_field(&s, &field, &bytes);) {
        if (field != RSA && field != ECDSA)
            continue;
        Str key = {0}, sig = {0};
        for (Str x = bytes; next_field(&x, &inner, &value);)
            *(inner == 1 ? &key : &sig) = value;
        if (++proofs > PROOFS_MAX ||
            !signature_ok(key, sig, field == RSA ? EVP_PKEY_RSA : EVP_PKEY_EC, parts, 4))
            return false;
        u8 sum[SHA256_DIGEST_LENGTH];
        SHA256((const u8*)key.p, key.n, sum);
        if (!p->key.n && !memcmp(sum, id.p, 16))
            buf_puts(&p->key, key);
    }
    return p->key.n > 0;
}

/**
 * Find the end record of an archive.
 * @param z (Str)
 * @return (const char*) or NULL
 */
static const char* end_record(Str z) {
    for (size_t back = 22; back <= z.n && back < 22 + 65536; back++) {
        const char* p = z.p + z.n - back;
        if (le32(p) == 0x06054b50 && le16(p + 20) + 22 == back)
            return p;
    }
    return NULL;
}

/**
 * Add an entry of the directory of an archive, unless it is a folder.
 * @param p (ExtPack*)
 * @param h (const char*) its record
 * @param name (Str)
 * @return (bool) false when it is none that an extension can have
 */
static bool file_add(ExtPack* p, const char* h, Str name) {
    if (name.n && name.p[name.n - 1] == '/')
        return true;
    PackFile f = {.at     = le32(h + 42),
                  .packed = le32(h + 20),
                  .size   = le32(h + 24),
                  .method = (u16)le16(h + 10)};
    if (!ext_name_ok(name) || map_has(&p->files, name) || le16(h + 8) & 1 ||
        (f.method != 0 && f.method != 8) || f.size > FILE_MAX || (!f.method && f.packed != f.size))
        return false;
    vec_push(&p->list, f);
    map_set(&p->files, name, (void*)(uintptr_t)p->list.n);
    return true;
}

/**
 * Read the directory of an archive.
 * @param p (ExtPack*)
 * @return (bool)
 */
static bool read_directory(ExtPack* p) {
    Str z           = p->zip;
    const char* end = end_record(z);
    if (!end)
        return false;
    const u32 n = le16(end + 10), size = le32(end + 12), from = le32(end + 16);
    const size_t limit = (size_t)(end - z.p);
    if (n > FILES_MAX || from > limit || size > limit - from || le16(end + 8) != n)
        return false;
    const char *h = z.p + from, *stop = h + size;
    for (u32 i = 0; i < n; i++) {
        if (stop - h < 46 || le32(h) != 0x02014b50)
            return false;
        const size_t name = le16(h + 28), more = le16(h + 30) + le16(h + 32);
        if ((size_t)(stop - h) < 46 + name + more || !file_add(p, h, str_n(h + 46, name)))
            return false;
        h += 46 + name + more;
    }
    return true;
}

/**
 * Take the only folder at the top off all names when the manifest is in it, as in archives made of
 * a folder.
 * @param p (ExtPack*)
 * @return (void)
 */
static void strip_top(ExtPack* p) {
    Str top = {0};
    if (map_has(&p->files, S("manifest.json")))
        return;
    for (size_t i = 0; i < p->files.cap; i++) {
        Str name        = p->files.ents[i].used ? p->files.ents[i].key : S("");
        ptrdiff_t slash = str_find_ch(name, '/');
        if (slash > 0 && str_eq(str_sub(name, (size_t)slash + 1, name.n), S("manifest.json"))) {
            if (top.n)
                return;
            top = str_sub(name, 0, (size_t)slash + 1);
        }
    }
    Map files = {0};
    for (size_t i = 0; i < p->files.cap && top.n; i++)
        if (p->files.ents[i].used && str_starts(p->files.ents[i].key, top))
            map_set(&files, str_sub(p->files.ents[i].key, top.n, p->files.ents[i].key.n),
                    p->files.ents[i].val);
    if (top.n) {
        map_free(&p->files);
        p->files = files;
    }
}

/**
 * Map a file into memory.
 * @param path (const char*)
 * @param out (Str*)
 * @return (bool)
 */
static bool map_file(const char* path, Str* out) {
    const int fd = os_open(path, OS_READ);
    OsStat st;
    const bool ok = fd >= 0 && os_stat_fd(fd, &st) && st.file && st.size && st.size <= ARCHIVE_MAX;
    const void* p = ok ? os_map(fd, (size_t)st.size) : NULL;
    if (fd >= 0)
        os_close(fd);
    if (!p)
        return false;
    *out = str_n(p, (size_t)st.size);
    return true;
}

/**
 * Find the archive in a file that may begin with a signature, and check that.
 * @param p (ExtPack*)
 * @return (const char*) what is wrong, or NULL
 */
static const char* find_archive(ExtPack* p) {
    p->zip = p->map;
    if (!str_starts(p->map, S("Cr24")))
        return NULL;
    if (p->map.n < 12 || le32(p->map.p + 4) != 3)
        return "This package is in an old format that proves nothing about who made it.";
    const u32 size = le32(p->map.p + 8);
    if (size > HEADER_MAX || size > p->map.n - 12)
        return "The file is damaged.";
    p->zip = str_sub(p->map, 12 + (size_t)size, p->map.n);
    return header_ok(p, str_n(p->map.p + 12, size))
               ? NULL
               : "The signature of this package is wrong: it was changed after it was made.";
}

/**
 * Open a .crx or .zip file or a folder.
 * @param path (const char*)
 * @param why (const char**) gets what is wrong, in words for the user
 * @return (ExtPack*) or NULL
 */
ExtPack* pack_open(const char* path, const char** why) {
    OsStat st;
    ExtPack* p = xcalloc(1, sizeof *p);
    *why       = NULL;
    if (!os_stat(path, &st))
        *why = "The file could not be read.";
    else if (st.dir) {
        Buf real  = {0};
        p->folder = os_full_path(path, &real) ? str_dupz(str_c(real.p)) : NULL;
        buf_free(&real);
        *why = p->folder ? NULL : "The folder could not be read.";
    } else if (!map_file(path, &p->map))
        *why = "The file could not be read, or is too large.";
    else if (!(*why = find_archive(p)) && !read_directory(p))
        *why = "The file is damaged or is no package of an extension.";
    if (!*why && !p->folder)
        strip_top(p);
    if (!*why && !pack_has(p, S("manifest.json")))
        *why = "There is no extension in it: manifest.json is missing.";
    if (*why) {
        pack_free(p);
        return NULL;
    }
    return p;
}

/**
 * Free a package; NULL is allowed.
 * @param p (ExtPack*)
 * @return (void)
 */
void pack_free(ExtPack* p) {
    if (!p)
        return;
    if (p->map.p)
        os_unmap(p->map.p, p->map.n);
    map_free(&p->files);
    vec_free(&p->list);
    buf_free(&p->key);
    free(p->folder);
    free(p);
}

/**
 * Open a file of a folder without following any link.
 * @param folder (const char*)
 * @param name (Str) checked by ext_name_ok
 * @return (int) -1 when there is none
 */
static int open_inside(const char* folder, Str name) {
    char* path = str_dupz(name);
    int fd     = os_open_inside(folder, path);
    free(path);
    OsStat st;
    if (fd >= 0 && (!os_stat_fd(fd, &st) || st.size > FILE_MAX)) {
        os_close(fd);
        return -1;
    }
    return fd;
}

/**
 * Append a file of a folder.
 * @param p (const ExtPack*)
 * @param name (Str)
 * @param out (Buf*)
 * @return (bool)
 */
static bool folder_read(const ExtPack* p, Str name, Buf* out) {
    int fd = open_inside(p->folder, name);
    if (fd < 0)
        return false;
    const size_t start = out->n;
    ptrdiff_t got;
    do {
        buf_reserve(out, 65536);
        got = os_read(fd, out->p + out->n, 65536);
        out->n += got > 0 ? (size_t)got : 0;
    } while (got > 0 && out->n - start <= FILE_MAX);
    os_close(fd);
    return !got;
}

/**
 * Append a file of a package.
 * @param p (const ExtPack*)
 * @param name (Str) from the top of the package
 * @param out (Buf*)
 * @return (bool) false when there is no such file or it is damaged
 */
bool pack_read(const ExtPack* p, Str name, Buf* out) {
    if (!ext_name_ok(name))
        return false;
    if (p->folder)
        return folder_read(p, name, out);
    const size_t i = (size_t)(uintptr_t)map_get(&p->files, name);
    if (!i)
        return false;
    const PackFile f = p->list.p[i - 1];
    if (f.at > p->zip.n || p->zip.n - f.at < 30)
        return false;
    const char* h     = p->zip.p + f.at;
    const size_t skip = 30 + le16(h + 26) + le16(h + 28), left = p->zip.n - f.at;
    if (le32(h) != 0x04034b50 || skip > left || f.packed > left - skip)
        return false;
    Str data           = str_n(h + skip, f.packed);
    const size_t start = out->n;
    if (!f.method)
        buf_puts(out, data);
    else {
        buf_reserve(out, f.size + 1);
        if (!inflate_raw(data, out, f.size))
            return false;
    }
    return out->n - start == f.size;
}

/**
 * Tell whether a package has a file.
 * @param p (const ExtPack*)
 * @param name (Str)
 * @return (bool)
 */
bool pack_has(const ExtPack* p, Str name) {
    if (!p->folder)
        return map_has(&p->files, name);
    int fd = ext_name_ok(name) ? open_inside(p->folder, name) : -1;
    if (fd >= 0)
        os_close(fd);
    return fd >= 0;
}

/**
 * Call fn with the name of every file of an archive, in no order.
 * @param p (const ExtPack*)
 * @param fn (void (*)(void* ud, Str name))
 * @param ud (void*)
 * @return (void)
 */
void pack_each(const ExtPack* p, void (*fn)(void* ud, Str name), void* ud) {
    for (size_t i = 0; i < p->files.cap; i++)
        if (p->files.ents[i].used)
            fn(ud, p->files.ents[i].key);
}

/**
 * Return the public key that signed a package and names the extension.
 * @param p (const ExtPack*)
 * @return (Str) empty when it is not signed
 */
Str pack_key(const ExtPack* p) { return buf_str(&p->key); }

/**
 * Return the folder of a package that is no archive.
 * @param p (const ExtPack*)
 * @return (Str) or empty
 */
Str pack_folder(const ExtPack* p) { return str_c(p->folder); }

/**
 * Write the archive of a package to a file, without the signature.
 * @param p (const ExtPack*)
 * @param path (const char*)
 * @return (bool)
 */
bool pack_save(const ExtPack* p, const char* path) {
    char tmp[4096];
    snprintf(tmp, sizeof tmp, "%s.new", path);
    return !p->folder && file_write(tmp, p->zip) && os_rename(tmp, path);
}
