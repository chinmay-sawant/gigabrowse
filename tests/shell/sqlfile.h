#ifndef TEST_SQLFILE_H
#define TEST_SQLFILE_H
#include "../test.h"

#define PAGE 1024

typedef struct Val {
    char kind;
    i64 i;
    f64 r;
    Str s;
} Val;

#define NUL ((Val){0})
#define INT(v) ((Val){.kind = 'i', .i = (v)})
#define REAL(v) ((Val){.kind = 'r', .r = (v)})
#define TEXT(z) ((Val){.kind = 's', .s = str_c(z)})
#define BYTES(v) ((Val){.kind = 'b', .s = (v)})

typedef struct Db {
    Buf out, schema;
    int tables;
    Buf leaf, right;
    int cells, leaves;
    u16 at[PAGE / 4], root_at[PAGE / 4];
    i64 rowid;
} Db;

/**
 * Write a number big-endian.
 * @param p (char*)
 * @param n (int)
 * @param v (u64)
 * @return (void)
 */
__attribute__((unused)) static void set_big(char* p, int n, u64 v) {
    for (int i = n; i-- > 0; v >>= 8)
        p[i] = (char)v;
}

/**
 * Append a number of variable length.
 * @param b (Buf*)
 * @param v (u64) below 2^56
 * @return (void)
 */
__attribute__((unused)) static void put_varint(Buf* b, u64 v) {
    int n = 1;
    while (v >> (7 * n))
        n++;
    for (int i = n; i-- > 0;)
        buf_putc(b, (char)((v >> (7 * i) & 0x7F) | (i ? 0x80 : 0)));
}

/**
 * Append a big-endian number.
 * @param b (Buf*)
 * @param n (int)
 * @param v (u64)
 * @return (void)
 */
__attribute__((unused)) static void put_big(Buf* b, int n, u64 v) {
    char t[8];
    set_big(t, n, v);
    buf_put(b, t, (size_t)n);
}

/**
 * Append a zeroed page to a database and return its number.
 * @param d (Db*)
 * @return (u32)
 */
__attribute__((unused)) static u32 new_page(Db* d) {
    char zero[PAGE] = {0};
    buf_put(&d->out, zero, PAGE);
    return (u32)(d->out.n / PAGE);
}

/**
 * Append a record.
 * @param b (Buf*)
 * @param v (const Val*)
 * @param n (int)
 * @return (void)
 */
__attribute__((unused)) static void put_record(Buf* b, const Val* v, int n) {
    Buf types = {0}, body = {0};
    for (int i = 0; i < n; i++) {
        if (v[i].kind == 's' || v[i].kind == 'b') {
            put_varint(&types, (v[i].kind == 's' ? 13 : 12) + 2 * v[i].s.n);
            buf_puts(&body, v[i].s);
        } else if (v[i].kind == 'r') {
            u64 bits;
            memcpy(&bits, &v[i].r, 8);
            put_varint(&types, 7);
            put_big(&body, 8, bits);
        } else if (v[i].kind == 'i') {
            put_varint(&types, v[i].i == 1 ? 9 : v[i].i > 100 || v[i].i < -100 ? 6 : 1);
            if (v[i].i != 1)
                put_big(&body, v[i].i > 100 || v[i].i < -100 ? 8 : 1, (u64)v[i].i);
        } else
            put_varint(&types, 0);
    }
    CHECK(types.n < 127);
    put_varint(b, types.n + 1);
    buf_puts(b, buf_str(&types));
    buf_puts(b, buf_str(&body));
    buf_free(&types);
    buf_free(&body);
}

/**
 * Lay out a page of a tree: header, list of cells, and the cells at its end.
 * @param p (char*) where the header goes
 * @param page (char*) where the page begins
 * @param type (char) 13 leaf, 5 inner
 * @param cells (Str)
 * @param at (const u16*) offsets in cells
 * @param n (int)
 * @return (void)
 */
__attribute__((unused)) static void lay_out(char* p, char* page, char type, Str cells,
                                            const u16* at, int n) {
    p[0]          = type;
    size_t begins = PAGE - cells.n;
    set_big(p + 3, 2, (u64)n);
    set_big(p + 5, 2, begins);
    memcpy(page + begins, cells.p, cells.n);
    for (int i = 0; i < n; i++)
        set_big(p + (type == 5 ? 12 : 8) + 2 * i, 2, begins + at[i]);
}

/**
 * Write the current leaf page and note it in the root.
 * @param d (Db*)
 * @return (void)
 */
__attribute__((unused)) static void end_leaf(Db* d) {
    if (!d->cells)
        return;
    u32 no  = new_page(d);
    char* p = d->out.p + (no - 1) * PAGE;
    lay_out(p, p, 13, buf_str(&d->leaf), d->at, d->cells);
    d->root_at[d->leaves++] = (u16)d->right.n;
    put_big(&d->right, 4, no);
    put_varint(&d->right, (u64)d->rowid);
    d->leaf.n = 0;
    d->cells  = 0;
}

/**
 * Add a row to the table being written; its number follows the last one.
 * @param d (Db*)
 * @param v (const Val*)
 * @param n (int)
 * @return (void)
 */
__attribute__((unused)) static void add_row(Db* d, const Val* v, int n) {
    Buf rec = {0}, cell = {0};
    put_record(&rec, v, n);
    u32 most = PAGE - 35, least = (PAGE - 12) * 32 / 255 - 23;
    size_t local = rec.n;
    if (rec.n > most) {
        local = least + (rec.n - least) % (PAGE - 4);
        local = local > most ? least : local;
    }
    put_varint(&cell, rec.n);
    put_varint(&cell, (u64)d->rowid + 1);
    buf_put(&cell, rec.p, local);
    u32 before = 0;
    for (size_t i = local; i < rec.n; i += PAGE - 4) {
        u32 no = new_page(d);
        if (before)
            set_big(d->out.p + (before - 1) * PAGE, 4, no);
        else
            put_big(&cell, 4, no);
        memcpy(d->out.p + (no - 1) * PAGE + 4, rec.p + i, MIN(rec.n - i, (size_t)PAGE - 4));
        before = no;
    }
    if (8 + d->leaf.n + cell.n + 2 * ((size_t)d->cells + 1) > PAGE)
        end_leaf(d);
    d->rowid++;
    d->at[d->cells++] = (u16)d->leaf.n;
    buf_puts(&d->leaf, buf_str(&cell));
    buf_free(&rec);
    buf_free(&cell);
}

#define ROW(d, ...) add_row(d, (Val[]){__VA_ARGS__}, (int)ARRAY_LEN(((Val[]){__VA_ARGS__})))

/**
 * End the table being written and name it in the schema.
 * @param d (Db*)
 * @param name (const char*)
 * @param sql (const char*)
 * @return (void)
 */
__attribute__((unused)) static void end_table(Db* d, const char* name, const char* sql) {
    end_leaf(d);
    u32 root = new_page(d);
    char* p  = d->out.p + (root - 1) * PAGE;
    CHECK(d->leaves > 0 && d->right.n + 12 + 2 * (size_t)d->leaves < PAGE);
    u32 last = (u32)(((u8)d->right.p[d->root_at[d->leaves - 1]] << 24) |
                     ((u8)d->right.p[d->root_at[d->leaves - 1] + 1] << 16) |
                     ((u8)d->right.p[d->root_at[d->leaves - 1] + 2] << 8) |
                     (u8)d->right.p[d->root_at[d->leaves - 1] + 3]);
    lay_out(p, p, 5, buf_str(&d->right), d->root_at, d->leaves - 1);
    set_big(p + 8, 4, last);
    Buf rec = {0};
    put_record(&rec, (Val[]){TEXT("table"), TEXT(name), TEXT(name), INT(root), TEXT(sql)}, 5);
    u16 at = (u16)d->schema.n;
    put_varint(&d->schema, rec.n);
    put_varint(&d->schema, (u64)++d->tables);
    buf_puts(&d->schema, buf_str(&rec));
    buf_free(&rec);
    set_big(d->out.p + 108 + 2 * (d->tables - 1), 2, at);
    d->right.n = 0;
    d->leaves  = 0;
    d->rowid   = 0;
}

/**
 * Begin a database.
 * @param d (Db*)
 * @return (void)
 */
__attribute__((unused)) static void begin_db(Db* d) {
    *d = (Db){0};
    new_page(d);
    memcpy(d->out.p, "SQLite format 3", 16);
    set_big(d->out.p + 16, 2, PAGE);
    set_big(d->out.p + 56, 4, 1);
}

/**
 * End a database and return its bytes.
 * @param d (Db*)
 * @return (Buf) freed by the caller
 */
__attribute__((unused)) static Buf end_db(Db* d) {
    u16 at[8];
    for (int i = 0; i < d->tables; i++)
        at[i] = (u16)((u8)d->out.p[108 + 2 * i] << 8 | (u8)d->out.p[109 + 2 * i]);
    lay_out(d->out.p + 100, d->out.p, 13, buf_str(&d->schema), at, d->tables);
    buf_free(&d->schema);
    buf_free(&d->leaf);
    buf_free(&d->right);
    return d->out;
}

/**
 * Append a frame to a write-ahead log, which begins with its header.
 * @param wal (Buf*)
 * @param sum (u32*) running checksum
 * @param no (u32) page
 * @param commit (u32) pages of the database when this ends a transaction, or 0
 * @param page (const char*)
 * @return (void)
 */
__attribute__((unused)) static void put_frame(Buf* wal, u32* sum, u32 no, u32 commit,
                                              const char* page) {
    Buf add = {0};
    if (!wal->n) {
        put_big(wal, 4, 0x377F0683);
        put_big(wal, 4, 3007000);
        put_big(wal, 4, PAGE);
        put_big(wal, 4, 0);
        put_big(wal, 8, 0x1122334455667788);
        buf_puts(&add, buf_str(wal));
    }
    for (int part = wal->n == 24 ? 0 : 1; part < 2; part++) {
        if (part) {
            add.n = 0;
            put_big(&add, 4, no);
            put_big(&add, 4, commit);
            buf_put(&add, page, PAGE);
        }
        for (size_t i = 0; i < add.n; i += 8) {
            u32 w[2];
            memcpy(w, add.p + i, 8);
            sum[0] += __builtin_bswap32(w[0]) + sum[1];
            sum[1] += __builtin_bswap32(w[1]) + sum[0];
        }
        if (part) {
            buf_put(wal, add.p, 8);
            put_big(wal, 8, 0x1122334455667788);
        }
        put_big(wal, 4, sum[0]);
        put_big(wal, 4, sum[1]);
    }
    buf_put(wal, page, PAGE);
    buf_free(&add);
}
#endif
