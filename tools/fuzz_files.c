#include "fuzz.h"
#include "image.h"
#include "../src/net/internal.h"
#include "../src/shell/archive.h"
#include "../src/shell/danger.h"
#include "../src/shell/filter.h"
#include "../src/shell/shell.h"
#include "../src/shell/import.h"
#include "../src/shell/release.h"
#include "../src/shell/sync.h"
#include "../src/shell/vault.h"
#include "../src/web/idb.h"
#include <ftw.h>
#include <openssl/evp.h>
#include <openssl/sha.h>

/**
 * Return the profile folder of this run, made at the first call.
 * @return (const char*)
 */
static const char* folder(void) {
    static Buf dir;
    if (!dir.n && !os_temp_dir("fuzz", &dir))
        panic("no temporary folder");
    return dir.p;
}

/**
 * Write a file of the profile, or remove it when there is nothing to write.
 * @param name (const char*)
 * @param data (Str)
 * @return (void)
 */
static void put(const char* name, Str data) {
    char path[1200];
    snprintf(path, sizeof path, "%s/%s", folder(), name);
    if (data.n)
        file_write(path, data);
    else
        os_remove(path);
}

/**
 * Load a profile's files, save them and load what was saved.
 * @param in (Str) a line for the name of the file, then what is in it
 * @return (void)
 */
static void run_profile(Str in) {
    static const char* const names[] = {"settings", "session", "history", "bookmarks", "downloads"};
    Str name                         = fuzz_line(&in);
    const char* file                 = names[name.n ? (u8)name.p[0] % ARRAY_LEN(names) : 0];
    for (size_t i = 0; i < ARRAY_LEN(names); i++) {
        if (str_eq(name, str_c(names[i])))
            file = names[i];
        put(names[i], S(""));
    }
    put(file, in);
    size_t marks = 0, wins = 0;
    for (int round = 0; round < 2; round++) {
        Profile p;
        Session s = {0};
        bool busy;
        if (!profile_open(&p, folder(), &busy))
            panic("the profile does not open");
        session_load(&p, &s);
        if (round && (p.marks.n != marks || s.n != wins))
            panic("what was saved reads differently");
        marks = p.marks.n;
        wins  = s.n;
        for (size_t i = 0; i < p.marks.n; i++)
            profile_mark_find(&p, str_c(p.marks.p[i].url));
        for (size_t i = 0; i < p.hist.n && i < 8; i++)
            profile_zoom(&p, url_host_of(str_c(p.hist.p[i]->url)));
        profile_save_settings(&p);
        profile_save_marks(&p);
        profile_save_downloads(&p);
        session_save(&p, &s);
        session_free(&s);
        profile_close(&p);
    }
}

/**
 * Free the values of a map from store_load.
 * @param m (Map*)
 * @return (void)
 */
static void drop_values(Map* m) {
    for (size_t i = 0; i < m->cap; i++)
        if (m->ents[i].used)
            free(m->ents[i].val);
    map_free(m);
}

/**
 * Start a network with a damaged file of cookies, permissions, HSTS or of a page's storage.
 * @param in (Str) a byte for the file, then what is in it
 * @return (void)
 */
static void run_jar(Str in) {
    static const char* const names[] = {"cookies", "site-access"};
    u8 kind                          = fuzz_byte(&in) % 3;
    put("cookies", S("")), put("site-access", S(""));
    if (kind < 2)
        put(names[kind], in);
    else {
        u8 h[SHA256_DIGEST_LENGTH];
        char name[64] = "storage/";
        Str origin    = S("https://a.test");
        SHA256((const u8*)origin.p, origin.n, h);
        for (size_t i = 0; i < 20; i++)
            snprintf(name + 8 + 2 * i, 3, "%02x", h[i]);
        char dir[1200];
        snprintf(dir, sizeof dir, "%s/storage", folder());
        os_make_dir(dir);
        put(name, in);
    }
    Net* n = net_new(&(NetConfig){.profile_dir = folder()});
    Url u;
    Buf out = {0};
    Map m   = {0};
    url_parse(S("https://a.test/dir/"), NULL, &u);
    cookies_get(n, &u, true, &out);
    net_storage_access(n, S("https://b.test"), &u);
    net_protection(n, S("https://a.test"));
    if (store_load(n, S("https://a.test"), &m))
        store_save(n, S("https://a.test"), &m);
    cookies_set(n, &u, S("z=1; Max-Age=100"), true);
    net_site_cookies(n, S("a.test"), false, &(u64){0});
    drop_values(&m);
    url_free(&u);
    buf_free(&out);
    net_free(n);
}

/**
 * Compute the check sum of idb_store.c.
 * @param s (Str)
 * @return (u32)
 */
static u32 record_sum(Str s) {
    u32 c = ~0u;
    for (size_t i = 0; i < s.n; i++) {
        c ^= (u8)s.p[i];
        for (int k = 0; k < 8; k++)
            c = c & 1 ? 0xEDB88320u ^ c >> 1 : c >> 1;
    }
    return ~c;
}

/**
 * Read a database whose records are damaged but have good check sums.
 * @param in (Str) records, each behind its length in two bytes
 * @return (void)
 */
static void run_idb(Str in) {
    u8 h[SHA256_DIGEST_LENGTH], g[SHA256_DIGEST_LENGTH];
    char name[100] = "idb/", dir[1200];
    SHA256((const u8*)"https://a.test", 14, h);
    SHA256((const u8*)"db", 2, g);
    for (size_t i = 0; i < 16; i++) {
        snprintf(name + 4 + 2 * i, 3, "%02x", h[i]);
        snprintf(name + 37 + 2 * i, 4, "%02x", g[i]);
    }
    name[36] = '-';
    memcpy(name + 69, ".db", 4);
    snprintf(dir, sizeof dir, "%s/idb", folder());
    os_make_dir(dir);
    Buf f = {0};
    buf_puts(&f, S("CBIDB01\n"));
    while (in.n > 2) {
        u32 n = (u32)(u8)in.p[0] | (u32)(u8)in.p[1] << 8;
        in    = str_sub(in, 2, in.n);
        n     = MIN(n, (u32)in.n);
        u32 c = record_sum(str_sub(in, 0, n));
        buf_put(&f, &n, 4);
        buf_put(&f, &c, 4);
        buf_puts(&f, str_sub(in, 0, n));
        in = str_sub(in, n, in.n);
    }
    put(name, buf_str(&f));
    buf_free(&f);
    DbInfos l = {0};
    idb_lock();
    idb_list(str_c(folder()), S("https://a.test"), &l);
    idb_usage(str_c(folder()), S("https://a.test"));
    Db* db     = idb_db(str_c(folder()), S("https://a.test"), S("db"));
    OpenReq* r = xcalloc(1, sizeof *r);
    r->del     = true;
    idb_open(db, r);
    idb_unlock();
    for (size_t i = 0; i < l.n; i++)
        free((char*)l.p[i].name.p);
    vec_free(&l);
}

/**
 * Append a number, little end first.
 * @param b (Buf*)
 * @param v (u64)
 * @param n (int) bytes
 * @return (void)
 */
static void put_le(Buf* b, u64 v, int n) {
    for (; n--; v >>= 8)
        buf_putc(b, (char)v);
}

/**
 * Append a string behind its length.
 * @param b (Buf*)
 * @param s (Str)
 * @return (void)
 */
static void put_text(Buf* b, Str s) {
    put_le(b, s.n, 4);
    buf_puts(b, s);
}

/**
 * Append a record behind its length and empty it.
 * @param b (Buf*)
 * @param rec (Buf*)
 * @return (void)
 */
static void put_record(Buf* b, Buf* rec) {
    put_le(b, rec->n, 2);
    buf_puts(b, buf_str(rec));
    rec->n = 0;
}

/**
 * Make a database with a store, an index and some entries.
 * @param give (void (*)(Str seed))
 * @return (void)
 */
static void idb_seeds(void (*give)(Str seed)) {
    Buf b = {0}, r = {0};
    buf_putc(&r, 'S');
    put_text(&r, S("https://a.test"));
    put_text(&r, S("db"));
    put_le(&r, 3, 8);
    put_le(&r, 3, 4);
    put_le(&r, 1, 4);
    put_le(&r, 1, 4);
    put_text(&r, S("store"));
    buf_putc(&r, 1);
    put_le(&r, 1, 4);
    put_text(&r, S("id"));
    buf_putc(&r, 1);
    put_le(&r, 0x4014000000000000ull, 8);
    put_le(&r, 1, 4);
    put_le(&r, 2, 4);
    put_text(&r, S("ix"));
    buf_putc(&r, 0);
    put_le(&r, 0, 4);
    buf_putc(&r, 3);
    put_record(&b, &r);
    for (int round = 0; round < 3; round++) {
        buf_putc(&r, 'T');
        for (u32 tree = 1; tree < 3; tree++) {
            buf_putc(&r, round == 2 ? 'D' : 'P');
            put_le(&r, tree, 4);
            put_le(&r, tree == 2 ? 3 : 0, 4);
            put_text(&r, tree == 2 ? S("\x30z\0\x30k\0") : S("\x30k\0"));
            if (round < 2)
                put_text(&r, tree == 1 ? S("value") : S(""));
        }
        buf_putc(&r, 'G');
        put_le(&r, 1, 4);
        put_le(&r, 0x4014000000000000ull, 8);
        put_record(&b, &r);
    }
    give(buf_str(&b));
    buf_free(&b);
    buf_free(&r);
}

/**
 * Look at a selector that a filter list hides.
 * @param ud (void*)
 * @param selector (Str)
 * @return (void)
 */
static void on_hidden(void* ud, Str selector) {
    Selector* s = selector_parse(selector, false, false);
    ++*(int*)ud;
    if (s)
        selector_free(s);
}

/**
 * Compile a filter list and ask it about some addresses.
 * @param in (Str)
 * @return (void)
 */
static void run_filters(Str in) {
    static const char* const urls[] = {"https://ads.b.test/banner/ad.js?x=1", "http://a.test/",
                                       "wss://sub.sub.a.test:8080/%61d^x", ""};
    Filters* f                      = filters_new();
    int hidden                      = 0;
    filters_add(f, in);
    filters_build(f);
    FilterPage p;
    filters_page(f, S("https://www.a.test/dir"), &p);
    for (size_t i = 0; i < ARRAY_LEN(urls); i++) {
        filters_ask(f, &p, str_c(urls[i]), S("script"));
        filters_ask(f, &p, str_c(urls[i]), S("image"));
    }
    for (HideKind k = HIDE_PLAIN; k <= HIDE_SCRIPT; k++) {
        filters_hide(f, NULL, k, on_hidden, &hidden);
        filters_hide(f, &p, k, on_hidden, &hidden);
    }
    filters_free(f);
}

/**
 * Read the data of another browser.
 * @param in (Str) a byte for the kind, then the file
 * @return (void)
 */
static void run_import(Str in) {
    Import im = {0};
    u8 kind   = fuzz_byte(&in);
    Str wal   = str_sub(in, 0, MIN(in.n, (size_t)4152));
    switch (kind % 9) {
    case 0:
        import_chromium_marks(&im, in);
        break;
    case 1:
        import_chromium_history(&im, in, S(""));
        break;
    case 2:
        import_chromium_history(&im, str_sub(in, wal.n, in.n), wal);
        break;
    case 3:
        import_arc_sidebar(&im, in);
        break;
    case 4:
        import_safari_marks(&im, in);
        break;
    case 5:
        import_safari_history(&im, in, S(""));
        break;
    case 6:
        import_gecko(&im, in, S(""), true);
        break;
    case 7:
        import_gecko(&im, in, S(""), false);
        break;
    default:
        import_html(&im, in);
        break;
    }
    import_sort_history(&im);
    import_free(&im);
}

/**
 * Judge a downloaded file, and its name also as that of a host.
 * @param in (Str) a line for its name, then what is in it
 * @return (void)
 */
static void run_kind(Str in) {
    Str name = fuzz_line(&in);
    char path[1200];
    Buf words = {0};
    put("download", in);
    snprintf(path, sizeof path, "%s/download", folder());
    FileVerdict v = file_judge(path, name, name);
    if (v.kind >= FK__N || v.trick >= TRICK__N || (v.trick && v.kind == FK_PLAIN))
        panic("there is no such verdict");
    file_words(v, &words);
    if (!words.n || !file_hint(v))
        panic("a verdict without words");
    lookalike(name);
    buf_free(&words);
}

/**
 * Make archives and documents for the target `kind`.
 * @param give (void (*)(Str seed))
 * @return (void)
 */
static void kind_seeds(void (*give)(Str seed)) {
    Buf b = {0};
    buf_puts(&b, S("a.pdf.zip\nPK\3\4\x14\0\0\0\0\0"));
    for (int i = 0; i < 8; i++)
        put_le(&b, 0, 1);
    put_le(&b, 1, 4);
    put_le(&b, 1, 4);
    put_le(&b, 7, 4);
    buf_puts(&b, S("a/b.exexPK\1\2\x14\3\x14\0"));
    put_le(&b, 0, 8);
    put_le(&b, 0, 4);
    put_le(&b, 1, 4);
    put_le(&b, 1, 4);
    put_le(&b, 7, 4);
    put_le(&b, 0, 6);
    put_le(&b, 0100755u << 16, 4);
    put_le(&b, 0, 4);
    buf_puts(&b, S("a/b.exePK\5\6"));
    put_le(&b, 0, 4);
    put_le(&b, 1 | 1 << 16, 4);
    put_le(&b, 53, 4);
    put_le(&b, 38, 4);
    put_le(&b, 0, 2);
    give(buf_str(&b));
    b.n = 0;
    buf_puts(&b, S("xn--pple-43d.com\n"));
    size_t at = b.n;
    for (int i = 0; i < 2048; i++)
        buf_putc(&b, 0);

    static const struct {
        u16 at;
        const char* text;
    } parts[] = {{0, "long"},           {100, "0000755"},
                 {124, "00000000022"},  {156, "x"},
                 {257, "ustar"},        {512, "18 path=x.app/y/z\n"},
                 {1024, "run.command"}, {1124, "0000755"},
                 {1148, "00000000001"}, {1180, "0"},
                 {1281, "ustar"},       {1369, "folder"}};

    for (size_t i = 0; i < ARRAY_LEN(parts); i++)
        memcpy(b.p + at + parts[i].at, parts[i].text, strlen(parts[i].text));
    give(buf_str(&b));
    Buf z = {0};
    buf_puts(&z, S("t.tgz\n\x1F\x8B\x08\0\0\0\0\0\0\3"));
    deflate_raw(str_sub(buf_str(&b), at, b.n), &z);
    give(buf_str(&z));
    buf_free(&z);
    b.n = 0;
    buf_puts(&b, S("a.doc\n\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1"));
    for (int i = 0; i < 120; i++)
        buf_putc(&b, 0);
    buf_puts(&b, S("R\0o\0o\0t\0 \0E\0n\0t\0r\0y"));
    for (int i = 0; i < 107; i++)
        buf_putc(&b, 0);
    buf_puts(&b, S("_\0V\0B\0A\0_\0P\0R\0O\0J\0E\0C\0T"));
    for (int i = 0; i < 105; i++)
        buf_putc(&b, 0);
    give(buf_str(&b));
    buf_free(&b);
}

/**
 * Take a name out of an archive.
 * @param ud (void*) a u32*, a sum over all of them
 * @param name (Str)
 * @param runs (bool)
 * @return (void)
 */
static void on_name(void* ud, Str name, bool runs) {
    *(u32*)ud = str_hash(name) + *(u32*)ud * 31 + runs;
}

/**
 * List a RAR or 7z archive; everything else is LZMA data, its five bytes of properties first.
 * @param in (Str)
 * @return (void)
 */
static void run_archive(Str in) {
    enum { UNPACK = 1 << 18 };

    size_t spare = 4 * UNPACK;
    u32 names    = 0;
    Source s     = {.fd = -1, .mem = in, .size = in.n, .spare = &spare};
    Buf out      = {0};
    if (!in.n)
        return;
    if (is_rar(in))
        rar_list(&s, on_name, &names);
    else if (is_7z(in))
        sevenz_list(&s, on_name, &names);
    else if (lzma_unpack(str_sub(in, 5, in.n), str_sub(in, 0, 5), UNPACK, &out) !=
             (out.n == UNPACK))
        panic("%zu bytes came out", out.n);
    if (spare > 4 * UNPACK)
        panic("more was unpacked than there may be");
    buf_free(&out);
}

/**
 * Read a table of passwords, write it and read it again.
 * @param in (Str)
 * @return (void)
 */
static void run_table(Str in) {
    Buf text = {0}, back = {0};
    CsvLogins a = {0}, b = {0};
    buf_puts(&text, in);
    if (csv_read(&text, &a)) {
        csv_put(&back, NULL, true);
        for (size_t i = 0; i < a.rows.n; i++)
            csv_put(&back, &a.rows.p[i], true);
        if (!csv_read(&back, &b) || b.rows.n != a.rows.n)
            panic("%zu passwords were written, %zu read", a.rows.n, b.rows.n);
        for (size_t i = 0; i < a.rows.n; i++) {
            const LoginRow *x = &a.rows.p[i], *y = &b.rows.p[i];
            fuzz_same(x->url, y->url, "an address");
            fuzz_same(x->user, y->user, "a name");
            fuzz_same(x->pass, y->pass, "a password");
            fuzz_same(x->note, y->note, "a note");
            if (!x->code.n != !y->code.n)
                panic("a key for codes is lost or made up");
        }
        VaultCount n;
        vault_open(folder());
        vault_unlock("fuzz");
        vault_add(a.rows.p, a.rows.n, &n);
        vault_check();
    }
    csv_free(&a);
    csv_free(&b);
    buf_free(&text);
    buf_free(&back);
}

/**
 * Count a password that vault_each gives.
 * @param ud (void*) a size_t
 * @param r (const LoginRow*)
 * @return (void)
 */
static void count_login(void* ud, const LoginRow* r) { *(size_t*)ud += r->pass.n > 0; }

/**
 * Open a store of passwords, change it and open what was written.
 * @param in (Str)
 * @return (void)
 */
static void run_store(Str in) {
    size_t had = 0, has = 0;
    vault_open(folder());
    if (vault_state() != SECRET_OK || !vault_unlock("fuzz"))
        return;
    vault_each(count_login, &had);
    vault_check();
    const Login* one;
    LoginSecret secret;
    for (size_t i = 0; i < MIN(vault_count(), (size_t)3); i++) {
        if (vault_secret(vault_at(i)->id, &secret))
            login_secret_free(&secret);
        vault_for(str_c(vault_at(i)->origin), &one, 1);
    }
    if (!vault_put(S("https://new.test"), fuzz_line(&in), S("secret")))
        return;
    size_t n = vault_count();
    vault_open(folder());
    vault_unlock("fuzz");
    if (vault_state() != SECRET_OK || vault_count() != n)
        panic("%zu passwords were kept, %zu are there", n, vault_count());
    vault_each(count_login, &has);
    if (has < had)
        panic("%zu passwords were there, now %zu", had, has);
    if (n && vault_remove(vault_at(0)->id))
        vault_undo();
}

/**
 * Do something with passwords: tables of other browsers, the store, or the rules of a field.
 * @param in (Str) a byte for which, then the text
 * @return (void)
 */
static void run_logins(Str in) {
    u8 which = fuzz_byte(&in);
    Buf out  = {0};
    secret_free(&secret_stand_in.data);
    if (which % 3 == 0)
        run_table(in);
    else if (which % 3 == 1) {
        buf_puts(&secret_stand_in.data, in);
        run_store(in);
    } else {
        GenPrefs p = {.length = fuzz_byte(&in), .kinds = which >> 2 & 15, .readable = which & 64};
        int least = fuzz_byte(&in), most = fuzz_byte(&in);
        pass_generate(&p, in, least, most, &out);
        if (!out.n)
            panic("no password was made");
    }
    vault_close();
    secret_free(&secret_stand_in.data);
    buf_free(&out);
}

static const Str logins_seeds[] = {
    S("\0name,url,username,password,note\na.test,https://a.test/"
      ",me,\"p,\"\"w\",\nb,b.test,you,x,n\n"),
    S("\0\"url\",\"username\",\"password\",\"httpRealm\",\"formActionOrigin\",\"guid\","
      "\"timeCreated\","
      "\"timeLastUsed\",\"timePasswordChanged\"\r\n\"https://a.test\",\"u\",\"p\",,\"\",\"{1}\","
      "\"1700000000000\",\"1700000000000\",\"1700000000000\"\r\n"),
    S("\0folder;favorite;type;name;notes;fields;login_uri;login_username;login_password;login_"
      "totp\n"
      ";;login;A;;;https://a.test,http://b.test;u;p;otpauth://x\n"),
    S("\1vault\t1\nlogin\tk\thttps://"
      "a.test\tme\tp\\tw\tnote\told\t1700000000000\t1700000000000\t0\n"
      "login\tk\thttp://b.test\t\tpw\nnever\thttps://c.test\nlater\tx\n"),
    S("\x3E\x14\x08\x20required: lower, upper; required: digit; allowed: [-!#]; max-consecutive: "
      "2; "
      "minlength: 8; maxlength: 30;"),
};
static const Str kind_plain[] = {
    S("holiday\xE2\x80\xAEgpj.command\n#!/bin/sh\n"),
    S("a.webloc\n<plist><key>PayloadContent</key><key>PayloadType</key></plist>"),
    S("paypa1.com\nMZ"),
};
static const Str profile_seeds[] = {
    S("settings\nsearch\tDuckDuckGo\nbookmarks-bar\t1\nrestore\t0\ntheme\t2\nzoom\ta.test\t150\n"
      "sidebar\t1\nside-width\t300\nblock\t0\ntext-size\t2\nunblocked\ta.test\nspace\tWork\t3\n"
      "start-pin\thttps://a.test/\t4\nstart-without\tb.test\nsleep\t1\nawake\tc.test\n"
      "reader-size\t5\nboost\ta.test\tdark\nboost\ta.test\thide .ad\n"),
    S("session\nw\t10\t20\t1280\t800\t1\nspace\t1\nfolder\t0\t1\t1\tNews\\tand more\nt\thttps://"
      "a.test/\tA\n+\t1\t0\t1\t1.7e12\thttps://a.test/\nin\t1\nh\t1\t0\t300\thttps://a.test/b\n"
      "t\thttps://b.test/\tB\n+\t0\t2\t0\t0\n"),
    S("history\ne\thttps://a.test/\tA\t1700000000000\t5\t1\nv\thttps://b.test/\t1700000000001\t1\n"
      "t\thttps://b.test/\tB\nd\thttps://a.test/\n"),
    S("bookmarks\nhttps://a.test/\tA\nhttps://b.test/\n"),
    S("downloads\nhttps://a.test/f.zip\t/tmp/f.zip\t1\t1000\t1700000000000\n"),
};
static const Str jar_seeds[] = {
    S("\0a.test\t/\t\tk\tv%20w\t1700000000000\t1700000000000\t4000000000000\t1012\n.b.test\t/x\t"
      "https%3A//c.test\tk\tv\t1\t2\t4000000000000\t0103\n"),
    S("\1off a.test\ngrant 4000000000000 https://b.test a.test\ngrant 99999999999999999999 x y\n"),
    S("\2\x6b\x56\x53\x31\x0e\0\0\0https://a.test\2\0\0\0\1\0\0\0a\1\0\0\0b\0\0\0\0\2\0\0\0cd"),
};
static const Str idb_none[]      = {S("\1\0S")};
static const Str filters_seeds[] = {
    S("[Adblock Plus 2.0]\n! x\n||ads.b.test^$third-party,script,domain=a.test|~x.a.test\n"
      "@@||b.test^$document\n/banner/*/ad\n|https://a.test/|\n/ad[0-9]+\\.js/$match-case\n"
      "a.test,~www.a.test##.ad:not(.x) > div[id^=\"y\"]\n##.banner\na.test#@#.banner\n"
      "a.test#?#div:has(> p)\n-ad-$~image,important\n*$popup\n@@||a.test^$generichide,elemhide\n"),
};
static const Str import_seeds[] = {
    S("\0{\"roots\":{\"bookmark_bar\":{\"type\":\"folder\",\"children\":[{\"type\":\"url\",\"url\":"
      "\"https://a.test/\",\"name\":\"A\\u00e9\\ud83d\\ude00\"},{\"type\":\"folder\",\"children\":"
      "[]}]},\"other\":{\"children\":[]}}}"),
    S("\3{\"sidebar\":{\"containers\":[{\"spaces\":[\"S\",{\"id\":\"S\",\"title\":\"Work\","
      "\"containerIDs\":[\"pinned\",\"P\",\"unpinned\",\"U\"]}],\"items\":[{\"id\":\"f\","
      "\"parentID\":\"P\",\"childrenIds\":[\"g\"],\"title\":\"F\",\"data\":{\"list\":{}}},{\"id\":"
      "\"g\",\"parentID\":\"f\",\"data\":{\"tab\":{\"savedURL\":\"https://a.test/\"}}}]}]}}"),
    S("\4bplist00\xD1\1\2XChildren\xA1\3\xD2\4\5\6\7YURLStringZTitle\x5Fx\x10\x0Fhttps://a.test/"
      "\x51"
      "A\x08\x0B\x14\x16\x1B\x25\x30\x42\0\0\0\0\0\0\1\1\0\0\0\0\0\0\0\x08\0\0\0\0\0\0\0\0\0"
      "\0\0\0\0\0\0\x44"),
    S("\x08<!DOCTYPE NETSCAPE-Bookmark-file-1><DL><p><DT><H3>F</H3><DL><p><DT><A "
      "HREF=\"https://a.test/\" ADD_DATE=\"1\">A &amp; b</A></DL></DL>"),
};

/**
 * Read a notice that is signed with a key of ours; what is written of it reads the same.
 * @param in (Str) all of it but the signature
 * @return (void)
 */
static void run_notice(Str in) {
    static const u8 secret[32] = {7};
    u8 open[32], sig[64];
    size_t n = sizeof sig;
    Buf file = {0}, again = {0};
    EVP_PKEY* k   = EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, NULL, secret, 32);
    EVP_MD_CTX* c = EVP_MD_CTX_new();
    if (!update_open_key(secret, open) || EVP_DigestSignInit(c, NULL, NULL, NULL, k) != 1 ||
        EVP_DigestSign(c, sig, &n, (const u8*)in.p, in.n) != 1)
        panic("no signature");
    EVP_MD_CTX_free(c);
    EVP_PKEY_free(k);
    hex_put(&file, sig, 64);
    buf_putc(&file, '\n');
    buf_puts(&file, in);
    Notice a, b;
    const char* why;
    if (notice_read(buf_str(&file), open, &a, &why)) {
        const NoticeMemory memory = {.serial = 3, .bad = "2.0"};
        notice_judge(&a, &memory, S("1.9"), 1766000000, &why);
        if (!notice_write(&a, secret, &again, &why) ||
            !notice_read(buf_str(&again), open, &b, &why) || strcmp(a.version, b.version) ||
            strcmp(a.file, b.file) || a.size != b.size || a.serial != b.serial)
            panic("a notice reads differently: %s", why ? why : "");
    } else if (!why)
        panic("a notice is refused without a reason");
    ListHead h;
    Str list = {0};
    if (list_read(buf_str(&file), open, &h, &list, &why)) {
        again.n = 0;
        ListHead g;
        Str same;
        list_judge(&h, "threats", 3, 1766000000);
        if (!list_write(&h, list, secret, &again) ||
            !list_read(buf_str(&again), open, &g, &same, &why) || g.serial != h.serial ||
            g.until != h.until || !str_eq(list, same))
            panic("a signed list reads differently");
    } else if (!why)
        panic("a list is refused without a reason");
    buf_free(&file);
    buf_free(&again);
}

/**
 * Merge records of another device, twice, and write and read what came of it.
 * @param in (Str)
 * @return (void)
 */
static void run_sync(Str in) {
    SyncLog a = {.me = 1}, b = {.me = 2};
    Buf out = {0}, again = {0};
    sync_put(&a, "s:1", S("theme\t1"));
    sync_put(&a, "b:1", S("0\t0\t1\thttps://a.example/\tA"));
    if (sync_read(&a, in, false)) {
        SyncTree t = {0};
        sync_tree_list(&a, 'b', &t);
        sync_tree_free(&t);
        sync_write(&a, false, &out);
        a.changed = false;
        if (!sync_read(&b, buf_str(&out), false) || !sync_read(&a, buf_str(&out), false) ||
            a.changed)
            panic("records do not merge with themselves");
    }
    sync_free(&a);
    sync_free(&b);
    buf_free(&out);
    buf_free(&again);
}

/**
 * Remove a file or an empty folder (nftw callback).
 * @param path (const char*)
 * @param st (const struct stat*)
 * @param kind (int)
 * @param at (struct FTW*)
 * @return (int)
 */
static int remove_one(const char* path, const struct stat* st, int kind, struct FTW* at) {
    UNUSED(st), UNUSED(kind), UNUSED(at);
    return remove(path);
}

/**
 * Unpack a list of files as an update brings it.
 * @param in (Str)
 * @return (void)
 */
static void run_package(Str in) {
    Buf b = {0}, dir = {0};
    buf_puts(&b, S(PACKAGE_HEAD));
    in = str_sub(in, 0, MIN(in.n, 65535));
    buf_putc(&b, 1);
    for (int i = 0; i < 4; i++)
        buf_putc(&b, (char)((i < 2 ? in.n : ~in.n) >> i % 2 * 8));
    buf_puts(&b, in);
    if (!os_temp_dir("fuzz-app", &dir))
        panic("no temporary folder");
    nftw(dir.p, remove_one, 16, FTW_DEPTH | FTW_PHYS);
    const char* why;
    if (!package_open(buf_str(&b), dir.p, (i64)MAX(in.n, 1), &why) && !why)
        panic("a package is refused without a reason");
    nftw(dir.p, remove_one, 16, FTW_DEPTH | FTW_PHYS);
    buf_free(&b);
    buf_free(&dir);
}

/**
 * Begin a run after one that left this on the disk when it died.
 * @param in (Str) a line with how often, then what the signal wrote
 * @return (void)
 */
static void run_death(Str in) {
    put("running", fuzz_line(&in));
    put("crashes/x", S(""));
    crash_begin(folder());
    put("crashes/raw", in);
    crash_begin(folder());
    CrashReports l;
    crash_list(&l);
    for (size_t i = 0; i < l.n; i++) {
        Buf b = {0};
        if (!crash_read(l.p[i].name, &b))
            panic("a report that is in the list cannot be read");
        buf_free(&b);
        crash_drop(l.p[i].name);
    }
    vec_free(&l);
    crash_end();
}

static const Str sync_seeds[] = {
    S("\004\000\000\000\000\003\142\072\061\011\000\000\000\000\000\000\000\002\000\000\000\000\000"
      "\000\000\001\002\000\000\000\000\000\000\000\001\000\000\000\032\000\000\000\060\011\060\011"
      "\061\011\150\164\164\160\163\072\057\057\142\056\145\170\141\155\160\154\145\057\011\102\000"
      "\003\142\072\062\011\000\000\000\000\000\000\000\002\000\000\000\000\000\000\000\001\002\000"
      "\000\000\000\000\000\000\001\000\000\000\007\000\000\000\061\011\063\011\061\011\106\000\003"
      "\142\072\063\011\000\000\000\000\000\000\000\002\000\000\000\000\000\000\000\001\002\000\000"
      "\000\000\000\000\000\001\000\000\000\007\000\000\000\061\011\062\011\062\011\107\001\003\160"
      "\072\061\011\000\000\000\000\000\000\000\002\000\000\000\000\000\000\000\002\001\000\000\000"
      "\000\000\000\000\001\000\000\000\002\000\000\000\000\000\000\000\002\000\000\000\000\000\000"
      "\000")};
static const Str notice_seeds[] = {
    S("update-notice 1\napp io.github.jaywyawhare.gigabrowse\nplatform linux-x86_64\nversion 2.1\n"
      "serial 4\nuntil 1866000000\nfile a-2.1.package\nsize 1000\nunpacked 2000\nsha512 "
      "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff"
      "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff\nnew x\n"),
    S("update-notice 1\napp a\nplatform b\nversion 1.0\nback-from 1.9\nserial 9\nuntil 9\nfile a\n"
      "size 1\nunpacked 1\n")};
static const Str package_seeds[] = {S("d\1\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0a"
                                      "x\3\0\0\0\0\0\0\0\2\0\0\0\0\0\0\0a/bhi"
                                      "f\1\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0c"
                                      "e\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0")};
static const Str death_seeds[]   = {
    S("1\nsignal 11 main 1 null 0 build 0123456789abcdef0123456789abcdef\nat 1f40 app\n"
          "at 22 libc.so.6\n")};

static const Str archive_seeds[] = {
    S("7z\xBC\xAF\x27\x1C\0\4\0\0\0\0\4\0\0\0\0\0\0\0\x3A\0\0\0\0\0\0\0\0\0\0\0"
      "data\1\4\6\0\1\x09\4\0\7\x0B\2\0\1\x23\3\1\1\5\x5D\0\0\1\0\1\1\0\x0C\4\4\x0A\1xxxxyyyy"
      "\0\x08\x0D\2\1\x09\2\x0A\1sum1sum2\0\0\5\1\x11\7\0a\0/\0\0\0\x15\6\1\0\x20\x80\xED\x81\0\0"),
    S("7z\xBC\xAF\x27\x1C\0\4\0\0\0\0\x0B\0\0\0\0\0\0\0\x14\0\0\0\0\0\0\0\0\0\0\0"
      "\1\5\1\x11\5\0a\0\0\0\0\0\x17\6\0\1\x09\x0B\0\7\x0B\1\0\1\1\0\x0C\x0B\0\0"),
    S("Rar!\x1A\7\1\0sum1\3\1\0\0sum2\x13\2\2\4\4\4\xED\x83\2SUM4\0\1\5a.exedatasum3\3\5\0\0"),
    S("Rar!\x1A\7\0xx\x74\0\x82\x2C\0\4\0\0\0\4\0\0\0\2\0\0\0\0\0\0\0\0\x1D\x33\x0C\0\x20\0\0\0"
      "run.txt\0\0\xC0\2edataxx\x7B\0\0\7\0"),
    S("\x5D\0\0\1\0\0\x30\x98\x88\x98\x46\x7E\x1E\xB2\xFF\xFA\x1C\x80\0"),
};
#define TARGET(name) {#name, run_##name, name##_seeds, ARRAY_LEN(name##_seeds), NULL}

const FuzzTarget fuzz_targets[] = {
    TARGET(profile),
    TARGET(notice),
    TARGET(sync),
    TARGET(package),
    TARGET(death),
    TARGET(jar),
    {"idb", run_idb, idb_none, 1, idb_seeds},
    TARGET(logins),
    TARGET(filters),
    TARGET(import),
    TARGET(archive),
    {"kind", run_kind, kind_plain, ARRAY_LEN(kind_plain), kind_seeds},
    {0}};
