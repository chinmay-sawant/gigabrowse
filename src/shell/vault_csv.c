#include "vault.h"
#include "dom.h"
#include "otp.h"

#define COLUMNS 64

typedef enum {
    C_URL,
    C_USER,
    C_PASS,
    C_NOTE,
    C_CODE,
    C_TYPE,
    C_MADE,
    C_USED,
    C_CHANGED,
    C__N
} Column;

/**
 * Tell whether a cell ends here, or the text does.
 * @param s (const Buf*)
 * @param i (size_t)
 * @param sep (char)
 * @return (bool)
 */
static bool cell_ends(const Buf* s, size_t i, char sep) {
    return i >= s->n || s->p[i] == sep || s->p[i] == '\n' || s->p[i] == '\r';
}

/**
 * Take the next cell, in place, so that no copies of secrets are made.
 * @param s (Buf*)
 * @param pos (size_t*) at its start; at what ends it afterwards
 * @param sep (char)
 * @return (Str)
 */
static Str next_cell(Buf* s, size_t* pos, char sep) {
    size_t i = *pos, w = 0, start = i;
    Str cell;
    if (i < s->n && s->p[i] == '"') {
        start = ++i;
        for (; i < s->n; i++) {
            if (s->p[i] == '"' && (i + 1 >= s->n || s->p[++i] != '"'))
                break;
            s->p[start + w++] = s->p[i];
        }
        cell = str_n(s->p + start, w);
        while (!cell_ends(s, i, sep))
            i++;
    } else {
        while (!cell_ends(s, i, sep))
            i++;
        cell = str_sub(buf_str(s), start, i);
    }
    *pos = i;
    return cell;
}

/**
 * Take the next row of a table apart.
 * @param s (Buf*)
 * @param pos (size_t*)
 * @param sep (char) between two cells
 * @param f (Str*) COLUMNS cells; those after them are skipped
 * @return (int) the number of cells, 0 at the end
 */
static int next_row(Buf* s, size_t* pos, char sep, Str* f) {
    int n = 0;
    while (*pos < s->n && (s->p[*pos] == '\n' || s->p[*pos] == '\r'))
        ++*pos;
    for (bool more = *pos < s->n; more; ++*pos) {
        const Str cell = next_cell(s, pos, sep);
        if (n < COLUMNS)
            f[n++] = cell;
        more = *pos < s->n && s->p[*pos] == sep;
        if (!more)
            break;
    }
    return n;
}

/**
 * Find out what a heading stands for.
 * @param s (Str)
 * @return (Column) C__N: nothing for us
 */
static Column column_of(Str s) {
    static const struct {
        const char* name;
        u8 column;
    } names[] = {{"url", C_URL},
                 {"login_uri", C_URL},
                 {"website", C_URL},
                 {"web site", C_URL},
                 {"username", C_USER},
                 {"login_username", C_USER},
                 {"user", C_USER},
                 {"password", C_PASS},
                 {"login_password", C_PASS},
                 {"note", C_NOTE},
                 {"notes", C_NOTE},
                 {"otpauth", C_CODE},
                 {"login_totp", C_CODE},
                 {"type", C_TYPE},
                 {"timecreated", C_MADE},
                 {"timelastused", C_USED},
                 {"timepasswordchanged", C_CHANGED}};

    for (size_t i = 0; i < ARRAY_LEN(names); i++)
        if (str_ieq(str_trim(s), str_c(names[i].name)))
            return (Column)names[i].column;
    return C__N;
}

/**
 * Parse a time in milliseconds, as Firefox writes them.
 * @param s (Str)
 * @return (f64) 0 when it is none
 */
static f64 when(Str s) {
    f64 v = 0;
    for (size_t i = 0; i < s.n && s.n < 16; i++) {
        if (!ch_digit(s.p[i]))
            return 0;
        v = v * 10 + (s.p[i] - '0');
    }
    return v;
}

/**
 * Return the first web address of a cell: Bitwarden puts several in one, with commas between them.
 * A name without a scheme is taken for a site on https.
 * @param s (Str)
 * @param a (Arena*)
 * @return (Str)
 */
static Str first_address(Str s, Arena* a) {
    s = str_trim(s);
    for (size_t i = 0; i < s.n; i++)
        if (s.p[i] == ',' && (str_starts(str_sub(s, i + 1, s.n), S("http")) ||
                              str_starts(str_sub(s, i + 1, s.n), S("android")) ||
                              str_starts(str_sub(s, i + 1, s.n), S("ios")))) {
            const Str one = str_sub(s, 0, i);
            if (str_starts(one, S("http")))
                return one;
            s = str_sub(s, i + 1, s.n);
            i = 0;
        }
    if (s.n && str_find(s, S(":")) < 0 && str_find_ch(s, '.') > 0 && str_find_ch(s, ' ') < 0)
        return arena_printf(a, "https://" STR_FMT, STR_ARG(s));
    return s;
}

/**
 * Take over one row.
 * @param c (CsvLogins*)
 * @param f (const Str*)
 * @param n (int)
 * @param at (const int*) where each column is, or -1
 * @return (void)
 */
static void take_row(CsvLogins* c, const Str* f, int n, const int* at) {
    Str v[C__N];
    for (int i = 0; i < C__N; i++)
        v[i] = at[i] >= 0 && at[i] < n ? f[at[i]] : S("");
    if (v[C_TYPE].n && !str_ieq(v[C_TYPE], S("login"))) {
        c->others++;
        return;
    }
    const Str code  = str_trim(v[C_CODE]);
    const bool good = code.n && otp_known(code);
    c->code_keys += code.n && !good;
    vec_push(&c->rows, (LoginRow){.url     = first_address(v[C_URL], &c->a),
                                  .user    = v[C_USER],
                                  .pass    = v[C_PASS],
                                  .note    = v[C_NOTE],
                                  .code    = good ? code : S(""),
                                  .made    = when(v[C_MADE]),
                                  .used    = when(v[C_USED]),
                                  .changed = when(v[C_CHANGED])});
}

/**
 * Turn a file into UTF-8 when it is not: spreadsheets save tables as UTF-16 or Windows-1252.
 * @param t (Buf*)
 * @return (void)
 */
static void as_utf8(Buf* t) {
    const Str s      = buf_str(t);
    const char* from = str_starts(s, S("\xFF\xFE"))   ? "UTF-16LE"
                       : str_starts(s, S("\xFE\xFF")) ? "UTF-16BE"
                                                      : NULL;
    Buf out          = {0};
    bool ok          = false;
    buf_reserve(&out, 3 * t->n + 4);
    if (!from) {
        EncDecoder* d = enc_decoder_new("UTF-8", true, true);
        ok            = enc_decode(d, s, true, &out);
        enc_decoder_free(d);
        out.n = ok ? out.n : 0;
    }
    if (!ok) {
        EncDecoder* d = enc_decoder_new(from ? from : "windows-1252", false, false);
        enc_decode(d, s, true, &out);
        enc_decoder_free(d);
    }
    secret_free(t);
    *t = out;
}

/**
 * Read a table of passwords.
 * @param table (Buf*) the file; it is changed, and has to live as long as out
 * @param out (CsvLogins*) free it with csv_free in any case
 * @return (bool) false when it has no columns for addresses and passwords
 */
bool csv_read(Buf* table, CsvLogins* out) {
    enum { ROWS_MAX = 100000 };

    *out = (CsvLogins){0};
    as_utf8(table);
    const ptrdiff_t nl = str_find_ch(buf_str(table), '\n');
    const Str heading  = nl < 0 ? buf_str(table) : str_sub(buf_str(table), 0, (size_t)nl);
    const char sep     = str_find_ch(heading, ',') >= 0   ? ','
                         : str_find_ch(heading, ';') >= 0 ? ';'
                                                          : '\t';
    Str f[COLUMNS];
    int at[C__N];
    size_t pos = str_starts(heading, S("\xEF\xBB\xBF")) ? 3 : 0;
    int n      = next_row(table, &pos, sep, f);
    for (int i = 0; i < C__N; i++)
        at[i] = -1;
    for (int i = 0; i < n; i++) {
        const Column c = column_of(f[i]);
        if (c < C__N && at[c] < 0)
            at[c] = i;
    }
    if (at[C_URL] < 0 || at[C_PASS] < 0)
        return false;
    while ((n = next_row(table, &pos, sep, f)) > 0) {
        if (out->rows.n < ROWS_MAX)
            take_row(out, f, n, at);
        else
            out->over++;
    }
    return true;
}

/**
 * Free a table.
 * @param c (CsvLogins*)
 * @return (void)
 */
void csv_free(CsvLogins* c) {
    vec_free(&c->rows);
    arena_free(&c->a);
}

/**
 * Append a cell, in quotation marks when it needs them.
 * @param b (Buf*)
 * @param s (Str)
 * @param last (bool)
 * @return (void)
 */
static void put_cell(Buf* b, Str s, bool last) {
    bool quote = s.n && (s.p[0] == ' ' || s.p[s.n - 1] == ' ');
    for (size_t i = 0; i < s.n && !quote; i++)
        quote = s.p[i] == '"' || s.p[i] == ',' || s.p[i] == '\n' || s.p[i] == '\r';
    if (quote)
        buf_putc(b, '"');
    for (size_t i = 0; i < s.n; i++) {
        if (s.p[i] == '"')
            buf_putc(b, '"');
        buf_putc(b, s.p[i]);
    }
    if (quote)
        buf_putc(b, '"');
    buf_putc(b, last ? '\n' : ',');
}

/**
 * Append a row of a table as Chrome writes it, which all others can read.
 * @param b (Buf*)
 * @param r (const LoginRow*) or NULL for the headings
 * @param codes (bool) with a column for the keys of one-time codes, called as Apple and 1Password
 * do
 * @return (void)
 */
void csv_put(Buf* b, const LoginRow* r, bool codes) {
    if (!r) {
        buf_puts(b, S("name,url,username,password,note"));
        buf_puts(b, codes ? S(",OTPAuth\n") : S("\n"));
        return;
    }
    put_cell(b, url_host_of(r->url), false);
    put_cell(b, r->url, false);
    put_cell(b, r->user, false);
    put_cell(b, r->pass, false);
    put_cell(b, r->note, !codes);
    if (!codes)
        return;
    Buf link = {0};
    buf_reserve(&link, OTP_LONGEST + 6 * (r->url.n + r->user.n) + 64);
    if (r->code.n)
        otp_link(r->code, url_host_of(r->url), r->user, &link);
    put_cell(b, buf_str(&link), true);
    secret_free(&link);
}
