#include "import.h"
#include "vault.h"
#include <openssl/crypto.h>

#define WAL_HEAD 32
#define FRAME_HEAD 24
#define DEPTH_MAX 24

struct Sql {
    Str db, wal;
    u32 page, usable;
    u32 npages;
    u32* frame;
    u8* seen;
    u8 encoding;
    u64 left;
    bool bad;
    Buf row, text[SQL_COLUMNS];
};

typedef struct Table {
    u32 root;
    int n, at[SQL_COLUMNS];
    int rowid;
    SqlRow* row;
    void* ud;
} Table;

/**
 * Read n bytes as a big-endian number.
 * @param p (const char*)
 * @param n (int) up to 8
 * @return (u64)
 */
static u64 big(const char* p, int n) {
    u64 v = 0;
    for (int i = 0; i < n; i++)
        v = v << 8 | (u8)p[i];
    return v;
}

/**
 * Read a variable-length number at *at and move past it; false at the end of s.
 * @param s (Str)
 * @param at (size_t*)
 * @param out (u64*)
 * @return (bool)
 */
static bool varint(Str s, size_t* at, u64* out) {
    u64 v = 0;
    for (int i = 0; i < 9 && *at < s.n; i++) {
        u8 c = (u8)s.p[(*at)++];
        if (i == 8 || c < 0x80) {
            *out = i == 8 ? v << 8 | c : v << 7 | c;
            return true;
        }
        v = v << 7 | (c & 0x7F);
    }
    return false;
}

/**
 * Add bytes to the running checksum of the write-ahead log.
 * @param sum (u32*) two words
 * @param p (const char*)
 * @param n (size_t) a multiple of 8
 * @param big_endian (bool)
 * @return (void)
 */
static void checksum(u32* sum, const char* p, size_t n, bool big_endian) {
    for (size_t i = 0; i < n; i += 8) {
        u32 a = (u32)big(p + i, 4), b = (u32)big(p + i + 4, 4);
        sum[0] += (big_endian ? a : __builtin_bswap32(a)) + sum[1];
        sum[1] += (big_endian ? b : __builtin_bswap32(b)) + sum[0];
    }
}

/**
 * Return the header and page of a frame of the write-ahead log.
 * @param s (const Sql*)
 * @param i (size_t) within the log
 * @return (const char*)
 */
static const char* frame_at(const Sql* s, size_t i) {
    return s->wal.p + WAL_HEAD + i * (FRAME_HEAD + (size_t)s->page);
}

/**
 * Count the frames of the log up to the last whole transaction.
 * @param s (Sql*) npages becomes what that transaction says
 * @return (size_t)
 */
static size_t wal_committed(Sql* s) {
    const char* h = s->wal.p;
    if (s->wal.n < WAL_HEAD || (big(h, 4) & ~1ull) != 0x377F0682 || big(h + 8, 4) != s->page)
        return 0;
    bool be    = big(h, 4) & 1;
    u32 sum[2] = {0};
    checksum(sum, h, 24, be);
    if (sum[0] != big(h + 24, 4) || sum[1] != big(h + 28, 4))
        return 0;
    size_t n = (s->wal.n - WAL_HEAD) / (FRAME_HEAD + (size_t)s->page), done = 0;
    for (size_t i = 0; i < n; i++) {
        const char* f = frame_at(s, i);
        if (memcmp(f + 8, h + 16, 8))
            break;
        checksum(sum, f, 8, be);
        checksum(sum, f + FRAME_HEAD, s->page, be);
        if (sum[0] != big(f + 16, 4) || sum[1] != big(f + 20, 4))
            break;
        u64 size = big(f + 4, 4);
        if (size) {
            done      = i + 1;
            s->npages = (u32)size;
        }
    }
    return done;
}

/**
 * Find the pages that the write-ahead log replaces.
 * @param s (Sql*)
 * @return (void)
 */
static void wal_open(Sql* s) {
    size_t n = wal_committed(s), most = s->db.n / s->page + n;
    s->npages = (u32)MIN((size_t)s->npages, most);
    s->frame  = xcalloc((size_t)s->npages + 1, sizeof *s->frame);
    for (size_t i = 0; i < n; i++) {
        u64 no = big(frame_at(s, i), 4);
        if (no <= s->npages)
            s->frame[no] = (u32)i + 1;
    }
}

/**
 * Return a page that this scan has not visited yet, or an empty string.
 * @param s (Sql*)
 * @param no (u64) counted from 1
 * @return (Str)
 */
static Str page_at(Sql* s, u64 no) {
    if (!no || no > s->npages || (s->seen[no / 8] >> (no % 8) & 1))
        return (Str){0};
    s->seen[no / 8] |= (u8)(1 << (no % 8));
    if (s->frame[no])
        return str_n(frame_at(s, s->frame[no] - 1) + FRAME_HEAD, s->usable);
    size_t from = (size_t)(no - 1) * s->page;
    return from + s->page <= s->db.n ? str_n(s->db.p + from, s->usable) : (Str){0};
}

/**
 * Return the number of bytes that a value of a serial type has in a record.
 * @param type (u64)
 * @return (u64)
 */
static u64 value_size(u64 type) {
    static const u8 size[12] = {0, 1, 2, 3, 4, 6, 8, 8, 0, 0, 0, 0};
    return type < 12 ? size[type] : (type - 12) / 2;
}

/**
 * Return a text of the database as UTF-8.
 * @param s (Sql*)
 * @param k (int) which wanted column: its buffer keeps the text
 * @param t (Str)
 * @return (Str)
 */
static Str text_of(Sql* s, int k, Str t) {
    if (s->encoding < 2)
        return t;
    size_t n = t.n / 2;
    u16* u   = xreallocarray(NULL, n + 1, sizeof *u);
    for (size_t i = 0; i < n; i++) {
        u8 a = (u8)t.p[2 * i], b = (u8)t.p[2 * i + 1];
        u[i] = (u16)(s->encoding == 2 ? a | b << 8 : a << 8 | b);
    }
    secret_free(&s->text[k]);
    utf16_to_utf8(u, n, &s->text[k]);
    OPENSSL_cleanse(u, n * sizeof *u);
    free(u);
    return buf_str(&s->text[k]);
}

/**
 * Decode a value.
 * @param s (Sql*)
 * @param k (int) which wanted column
 * @param type (u64) serial type
 * @param b (Str) its bytes
 * @return (SqlValue)
 */
static SqlValue value_of(Sql* s, int k, u64 type, Str b) {
    SqlValue v = {0};
    if (type >= 12) {
        v.s = type & 1 ? text_of(s, k, b) : b;
    } else if (type == 7) {
        u64 bits = big(b.p, 8);
        memcpy(&v.r, &bits, sizeof v.r);
        v.i = v.r > -9e18 && v.r < 9e18 ? (i64)v.r : 0;
    } else if (type == 9)
        v.i = 1;
    else if (b.n) {
        int shift = 64 - 8 * (int)b.n;
        v.i       = (i64)(big(b.p, (int)b.n) << shift) >> shift;
    }
    if (type != 7)
        v.r = (f64)v.i;
    return v;
}

/**
 * Decode the wanted columns of a record and pass them on.
 * @param s (Sql*)
 * @param t (const Table*)
 * @param rowid (i64)
 * @param rec (Str)
 * @return (void)
 */
static void record(Sql* s, const Table* t, i64 rowid, Str rec) {
    SqlValue v[SQL_COLUMNS] = {0};
    size_t at               = 0;
    u64 head                = 0;
    if (!varint(rec, &at, &head) || head > rec.n) {
        s->bad = true;
        return;
    }
    Str types = str_sub(rec, 0, (size_t)head);
    u64 body  = head, type;
    for (int col = 0; at < types.n; col++) {
        if (!varint(types, &at, &type) || value_size(type) > rec.n - body) {
            s->bad = true;
            return;
        }
        Str bytes = str_n(rec.p + body, (size_t)value_size(type));
        body += bytes.n;
        for (int k = 0; k < t->n; k++)
            if (t->at[k] == col)
                v[k] = value_of(s, k, type, bytes);
    }
    for (int k = 0; k < t->n; k++)
        if (t->at[k] >= 0 && t->at[k] == t->rowid)
            v[k] = (SqlValue){.i = rowid, .r = (f64)rowid};
    t->row(t->ud, v);
}

/**
 * Put together the payload of a row that goes on in overflow pages.
 * @param s (Sql*)
 * @param local (Str) its first part, followed by the number of the next page
 * @param n (u64) all of it
 * @return (Str) in s->row; empty when the chain is broken
 */
static Str overflow(Sql* s, Str local, u64 n) {
    secret_free(&s->row);
    buf_reserve(&s->row, (size_t)n + 1);
    buf_puts(&s->row, local);
    u64 next = big(local.p + local.n, 4);
    while (s->row.n < n) {
        Str p = page_at(s, next);
        if (!p.n)
            return (Str){0};
        next = big(p.p, 4);
        buf_put(&s->row, p.p + 4, MIN(p.n - 4, (size_t)n - s->row.n));
    }
    return buf_str(&s->row);
}

/**
 * Read the row in a cell of a leaf page.
 * @param s (Sql*)
 * @param t (const Table*)
 * @param p (Str) the page
 * @param at (size_t) where the cell begins
 * @return (void)
 */
static void cell(Sql* s, const Table* t, Str p, size_t at) {
    u64 n = 0, rowid = 0;
    if (!varint(p, &at, &n) || !varint(p, &at, &rowid) || n > s->left) {
        s->bad = true;
        return;
    }
    s->left -= n;
    u32 u = s->usable, most = u - 35, least = (u - 12) * 32 / 255 - 23;
    u64 local = n;
    if (n > most) {
        local = least + (n - least) % (u - 4);
        if (local > most)
            local = least;
    }
    Str rec = str_n(p.p + at, (size_t)local);
    if (local + (n > most ? 4 : 0) > p.n - at)
        rec.n = 0;
    else if (n > most)
        rec = overflow(s, rec, n);
    if (rec.n)
        record(s, t, (i64)rowid, rec);
    else
        s->bad = true;
}

/**
 * Read the rows below a page of a table.
 * @param s (Sql*)
 * @param t (const Table*)
 * @param no (u64)
 * @param depth (int)
 * @return (void)
 */
static void walk(Sql* s, const Table* t, u64 no, int depth) {
    Str p       = depth < DEPTH_MAX ? page_at(s, no) : (Str){0};
    size_t h    = no == 1 ? 100 : 0;
    char type   = p.n ? p.p[h] : 0;
    size_t list = h + (type == 5 ? 12 : 8), n = p.n ? (size_t)big(p.p + h + 3, 2) : 0;
    if ((type != 5 && type != 13) || list + 2 * n > p.n) {
        s->bad = true;
        return;
    }
    for (size_t i = 0; i < n; i++) {
        size_t at = (size_t)big(p.p + list + 2 * i, 2);
        if (at + 4 > p.n)
            s->bad = true;
        else if (type == 13)
            cell(s, t, p, at);
        else
            walk(s, t, big(p.p + at, 4), depth + 1);
    }
    if (type == 5)
        walk(s, t, big(p.p + h + 8, 4), depth + 1);
}

/**
 * Read a table from its root page; false when part of it is damaged.
 * @param s (Sql*)
 * @param t (const Table*)
 * @return (bool)
 */
static bool scan(Sql* s, const Table* t) {
    memset(s->seen, 0, (size_t)s->npages / 8 + 1);
    s->left = s->db.n + s->wal.n;
    s->bad  = false;
    walk(s, t, t->root, 0);
    return !s->bad;
}

/**
 * Move past white space and comments.
 * @param q (Str)
 * @param i (size_t)
 * @return (size_t)
 */
static size_t skip_blank(Str q, size_t i) {
    for (;;) {
        while (i < q.n && ch_ws(q.p[i]))
            i++;
        Str rest    = str_sub(q, i, q.n);
        bool line   = str_starts(rest, S("--"));
        ptrdiff_t e = line                        ? str_find(rest, S("\n"))
                      : str_starts(rest, S("/*")) ? str_find(rest, S("*/"))
                                                  : -2;
        if (e == -2)
            return i;
        i = e < 0 ? q.n : i + (size_t)e + (line ? 1 : 2);
    }
}

/**
 * Read the next word, quoted name or sign of a statement.
 * @param q (Str)
 * @param i (size_t*)
 * @param quoted (bool*)
 * @return (Str) without its quotes, so it may be empty; null at the end
 */
static Str token(Str q, size_t* i, bool* quoted) {
    size_t a = *i = skip_blank(q, *i);
    *quoted       = false;
    if (a >= q.n)
        return (Str){0};
    char c = q.p[a], close = c == '[' ? ']' : c;
    if (strchr("\"'`[", c) && c) {
        ptrdiff_t e = str_find_ch(str_sub(q, a + 1, q.n), close);
        *quoted     = true;
        *i          = e < 0 ? q.n : a + (size_t)e + 2;
        return str_sub(q, a + 1, e < 0 ? q.n : a + 1 + (size_t)e);
    }
    while (*i < q.n && (ch_alpha(q.p[*i]) || ch_digit(q.p[*i]) || q.p[*i] == '_' || q.p[*i] < 0))
        ++*i;
    if (*i == a)
        ++*i;
    return str_sub(q, a, *i);
}

/**
 * Tell whether a word begins a constraint of a table instead of a column.
 * @param word (Str)
 * @return (bool)
 */
static bool is_constraint(Str word) {
    static const char* const words[] = {"CONSTRAINT", "PRIMARY", "UNIQUE", "CHECK", "FOREIGN"};
    for (size_t i = 0; i < ARRAY_LEN(words); i++)
        if (str_ieq(word, str_c(words[i])))
            return true;
    return false;
}

/**
 * Find the wanted columns in a CREATE TABLE statement.
 * @param q (Str)
 * @param want (const char* const*) t->n names
 * @param t (Table*)
 * @return (void)
 */
static void find_columns(Str q, const char* const* want, Table* t) {
    size_t i = 0;
    bool quoted;
    Str w = token(q, &i, &quoted);
    while (w.p && (quoted || w.p[0] != '('))
        w = token(q, &i, &quoted);
    for (int col = 0; w.p; col++) {
        Str name = token(q, &i, &quoted);
        if (!name.n || (!quoted && is_constraint(name)))
            return;
        for (int k = 0; k < t->n; k++)
            if (str_ieq(name, str_c(want[k])))
                t->at[k] = col;
        bool integer = false;
        int depth = 0, word = 0;
        while ((w = token(q, &i, &quoted)).p) {
            if (!quoted && (w.p[0] == ',' || w.p[0] == ')') && !depth)
                break;
            depth += quoted ? 0 : (w.p[0] == '(') - (w.p[0] == ')');
            if (!word++)
                integer = str_ieq(w, S("INTEGER"));
            else if (integer && !quoted && str_ieq(w, S("PRIMARY")))
                t->rowid = col;
        }
        if (w.p && w.p[0] == ')')
            return;
    }
}

typedef struct Lookup {
    Str name;
    const char* const* want;
    Table* t;
} Lookup;

/**
 * Row of the schema: note where the table that is looked for begins and what it has.
 * @param ud (void*)
 * @param v (const SqlValue*) type, name, root page, statement
 * @return (void)
 */
static void on_schema(void* ud, const SqlValue* v) {
    Lookup* l = ud;
    if (l->t->root || !str_eq(v[0].s, S("table")) || !str_ieq(v[1].s, l->name) || v[2].i <= 0 ||
        v[2].i > UINT32_MAX)
        return;
    l->t->root = (u32)v[2].i;
    find_columns(v[3].s, l->want, l->t);
}

/**
 * Open a database that is in memory; NULL when it is none.
 * @param db (Str)
 * @param wal (Str) its write-ahead log, or empty
 * @return (Sql*)
 */
Sql* sql_open(Str db, Str wal) {
    if (db.n < 512 || memcmp(db.p, "SQLite format 3", 16))
        return NULL;
    u32 page = (u32)big(db.p + 16, 2), reserved = (u8)db.p[20];
    page = page == 1 ? 65536 : page;
    if (page < 512 || page & (page - 1) || page - reserved < 480)
        return NULL;
    Sql* s    = xcalloc(1, sizeof *s);
    s->db     = db;
    s->wal    = wal;
    s->page   = page;
    s->usable = page - reserved;
    s->npages = (u32)MIN(db.n / page, (size_t)UINT32_MAX - 1);
    wal_open(s);
    s->seen     = xcalloc((size_t)s->npages / 8 + 1, 1);
    Str first   = page_at(s, 1);
    s->encoding = first.n ? (u8)big(first.p + 56, 4) : 1;
    return s;
}

/**
 * Pass the wanted columns of every row of a table to a function.
 * @param s (Sql*)
 * @param table (const char*)
 * @param columns (const char* const*)
 * @param n (int) up to SQL_COLUMNS
 * @param row (SqlRow*)
 * @param ud (void*)
 * @return (bool) false when the table is missing or part of it is damaged
 */
bool sql_scan(Sql* s, const char* table, const char* const* columns, int n, SqlRow* row, void* ud) {
    Table t  = {.n = n, .rowid = -1, .row = row, .ud = ud};
    Lookup l = {str_c(table), columns, &t};
    for (int k = 0; k < n; k++)
        t.at[k] = -1;
    Table schema = {.root = 1, .n = 4, .at = {0, 1, 3, 4}, .rowid = -1, .row = on_schema, .ud = &l};
    scan(s, &schema);
    return t.root && scan(s, &t);
}

/**
 * Free a database; the bytes it was opened with stay.
 * @param s (Sql*) may be NULL
 * @return (void)
 */
void sql_close(Sql* s) {
    if (!s)
        return;
    for (int k = 0; k < SQL_COLUMNS; k++)
        secret_free(&s->text[k]);
    secret_free(&s->row);
    free(s->frame);
    free(s->seen);
    free(s);
}
