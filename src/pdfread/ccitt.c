#include "ccitt.h"
#include "internal.h"

static const char* const white_codes[] = {
    "00110101",  "000111",    "0111",      "1000",      "1011",      "1100",      "1110",
    "1111",      "10011",     "10100",     "00111",     "01000",     "001000",    "000011",
    "110100",    "110101",    "101010",    "101011",    "0100111",   "0001100",   "0001000",
    "0010111",   "0000011",   "0000100",   "0101000",   "0101011",   "0010011",   "0100100",
    "0011000",   "00000010",  "00000011",  "00011010",  "00011011",  "00010010",  "00010011",
    "00010100",  "00010101",  "00010110",  "00010111",  "00101000",  "00101001",  "00101010",
    "00101011",  "00101100",  "00101101",  "00000100",  "00000101",  "00001010",  "00001011",
    "01010010",  "01010011",  "01010100",  "01010101",  "00100100",  "00100101",  "01011000",
    "01011001",  "01011010",  "01011011",  "01001010",  "01001011",  "00110010",  "00110011",
    "00110100",  "11011",     "10010",     "010111",    "0110111",   "00110110",  "00110111",
    "01100100",  "01100101",  "01101000",  "01100111",  "011001100", "011001101", "011010010",
    "011010011", "011010100", "011010101", "011010110", "011010111", "011011000", "011011001",
    "011011010", "011011011", "010011000", "010011001", "010011010", "011000",    "010011011"};
static const char* const black_codes[] = {"0000110111",
                                          "010",
                                          "11",
                                          "10",
                                          "011",
                                          "0011",
                                          "0010",
                                          "00011",
                                          "000101",
                                          "000100",
                                          "0000100",
                                          "0000101",
                                          "0000111",
                                          "00000100",
                                          "00000111",
                                          "000011000",
                                          "0000010111",
                                          "0000011000",
                                          "0000001000",
                                          "00001100111",
                                          "00001101000",
                                          "00001101100",
                                          "00000110111",
                                          "00000101000",
                                          "00000010111",
                                          "00000011000",
                                          "000011001010",
                                          "000011001011",
                                          "000011001100",
                                          "000011001101",
                                          "000001101000",
                                          "000001101001",
                                          "000001101010",
                                          "000001101011",
                                          "000011010010",
                                          "000011010011",
                                          "000011010100",
                                          "000011010101",
                                          "000011010110",
                                          "000011010111",
                                          "000001101100",
                                          "000001101101",
                                          "000011011010",
                                          "000011011011",
                                          "000001010100",
                                          "000001010101",
                                          "000001010110",
                                          "000001010111",
                                          "000001100100",
                                          "000001100101",
                                          "000001010010",
                                          "000001010011",
                                          "000000100100",
                                          "000000110111",
                                          "000000111000",
                                          "000000100111",
                                          "000000101000",
                                          "000001011000",
                                          "000001011001",
                                          "000000101011",
                                          "000000101100",
                                          "000001011010",
                                          "000001100110",
                                          "000001100111",
                                          "0000001111",
                                          "000011001000",
                                          "000011001001",
                                          "000001011011",
                                          "000000110011",
                                          "000000110100",
                                          "000000110101",
                                          "0000001101100",
                                          "0000001101101",
                                          "0000001001010",
                                          "0000001001011",
                                          "0000001001100",
                                          "0000001001101",
                                          "0000001110010",
                                          "0000001110011",
                                          "0000001110100",
                                          "0000001110101",
                                          "0000001110110",
                                          "0000001110111",
                                          "0000001010010",
                                          "0000001010011",
                                          "0000001010100",
                                          "0000001010101",
                                          "0000001011010",
                                          "0000001011011",
                                          "0000001100100",
                                          "0000001100101"};
static const char* const long_codes[]  = {
    "00000001000",  "00000001100",  "00000001101",  "000000010010", "000000010011",
    "000000010100", "000000010101", "000000010110", "000000010111", "000000011100",
    "000000011101", "000000011110", "000000011111"};

#define RUN_BITS 13

typedef struct RunCode {
    i16 run;
    u8 len;
} RunCode;

static RunCode g_runs[2][1 << RUN_BITS];

/**
 * Enter a code, written as digits, for all that can follow it.
 * @param t (RunCode*)
 * @param code (const char*)
 * @param run (int)
 * @return (void)
 */
static void add_code(RunCode* t, const char* code, int run) {
    int len = (int)strlen(code), v = 0;
    for (int i = 0; i < len; i++)
        v = v << 1 | (code[i] == '1');
    int first = v << (RUN_BITS - len);
    for (int i = 0; i < 1 << (RUN_BITS - len); i++)
        t[first + i] = (RunCode){(i16)run, (u8)len};
}

/**
 * Build the tables of the run lengths once.
 * @return (void)
 */
static void build_tables(void) {
    if (g_runs[0][0].run)
        return;
    for (int color = 0; color < 2; color++) {
        const char* const* codes = color ? black_codes : white_codes;
        for (int i = 0; i < 1 << RUN_BITS; i++)
            g_runs[color][i].run = -1;
        for (int i = 0; i < (int)ARRAY_LEN(white_codes); i++)
            add_code(g_runs[color], codes[i], i < 64 ? i : (i - 63) * 64);
        for (int i = 0; i < (int)ARRAY_LEN(long_codes); i++)
            add_code(g_runs[color], long_codes[i], 1792 + 64 * i);
    }
}

/**
 * Start reading a fax picture of cols columns.
 * @param f (Fax*)
 * @param in (Str)
 * @param cols (int)
 * @return (void)
 */
void fax_init(Fax* f, Str in, int cols) {
    build_tables();
    *f        = (Fax){.p = (const u8*)in.p, .nbits = (u64)in.n * 8, .cols = cols};
    f->ref    = xcalloc((size_t)cols + 4, sizeof *f->ref);
    f->cur    = xcalloc((size_t)cols + 4, sizeof *f->cur);
    f->ref[0] = f->ref[1] = f->ref[2] = cols;
}

/**
 * Free what fax_init made.
 * @param f (Fax*)
 * @return (void)
 */
void fax_free(Fax* f) {
    free(f->ref);
    free(f->cur);
}

/**
 * Look at the next n bits, at most 24; zeros follow the end.
 * @param f (const Fax*)
 * @param n (int)
 * @return (u32)
 */
static u32 peek(const Fax* f, int n) {
    u32 v    = 0;
    u64 byte = f->at >> 3;
    for (u64 i = 0; i < 4; i++)
        v = v << 8 | (byte + i < f->nbits / 8 ? f->p[byte + i] : 0);
    return v << (f->at & 7) >> (32 - n);
}

/**
 * Read a run length of a colour, or -1 for a bad code.
 * @param f (Fax*)
 * @param color (int)
 * @return (int)
 */
static int read_run(Fax* f, int color) {
    int total = 0;
    for (;;) {
        RunCode r = g_runs[color][peek(f, RUN_BITS)];
        if (r.run < 0 || f->at >= f->nbits)
            return -1;
        f->at += r.len;
        total += r.run;
        if (r.run < 64)
            return total;
        if (total > f->cols + 2560)
            return -1;
    }
}

/**
 * Read a row coded by itself into cur, as the columns where the colour changes.
 * @param f (Fax*)
 * @return (bool)
 */
static bool row_1d(Fax* f) {
    int x = 0, n = 0, color = 0;
    bool ok = true;
    while (x < f->cols) {
        int run = read_run(f, color);
        if (run < 0) {
            ok = false;
            break;
        }
        x           = MIN(x + run, f->cols);
        f->cur[n++] = x;
        color ^= 1;
        if (n > f->cols)
            break;
    }
    f->n = n;
    return ok;
}

typedef enum { MODE_PASS, MODE_HORIZONTAL, MODE_VERTICAL, MODE_END } Mode;

/**
 * Read a mode code of two-dimensional coding; *by: the offset of a vertical one.
 * @param f (Fax*)
 * @param by (int*)
 * @return (Mode)
 */
static Mode read_mode(Fax* f, int* by) {
    static const struct {
        u8 bits, len;
        i8 by;
    } vertical[] = {{1, 1, 0}, {3, 3, 1}, {2, 3, -1}, {3, 6, 2}, {2, 6, -2}, {3, 7, 3}, {2, 7, -3}};

    u32 v = peek(f, 7);
    if (f->at >= f->nbits)
        return MODE_END;
    for (size_t i = 0; i < ARRAY_LEN(vertical); i++)
        if (v >> (7 - vertical[i].len) == vertical[i].bits) {
            f->at += vertical[i].len;
            *by = vertical[i].by;
            return MODE_VERTICAL;
        }
    if (v >> 4 == 1) {
        f->at += 3;
        return MODE_HORIZONTAL;
    }
    if (v >> 3 == 1) {
        f->at += 4;
        return MODE_PASS;
    }
    return MODE_END;
}

/**
 * Read a row coded relative to ref into cur. False at the end of the data or a bad code.
 * @param f (Fax*)
 * @return (bool)
 */
static bool row_2d(Fax* f) {
    int a0 = -1, n = 0, color = 0, r = 0, by = 0;
    while (a0 < f->cols && n <= f->cols) {
        while (r > 0 && f->ref[r - 1] > a0)
            r--;
        while (f->ref[r] < f->cols && (f->ref[r] <= a0 || (r & 1) != color))
            r++;
        int b1 = f->ref[r], b2 = b1 < f->cols ? f->ref[r + 1] : f->cols;
        Mode m = read_mode(f, &by);
        if (m == MODE_END) {
            f->n = n;
            return false;
        }
        if (m == MODE_PASS)
            a0 = b2;
        else if (m == MODE_VERTICAL) {
            a0          = CLAMP(b1 + by, MAX(a0, 0), f->cols);
            f->cur[n++] = a0;
            color ^= 1;
        } else {
            int x = MAX(a0, 0);
            for (int k = 0; k < 2; k++) {
                int run = read_run(f, color ^ k);
                if (run < 0) {
                    f->n = n;
                    return false;
                }
                x = MIN(x + run, f->cols);
                if (n <= f->cols)
                    f->cur[n++] = x;
            }
            a0 = x;
        }
        if (a0 >= f->cols)
            break;
    }
    f->n = n;
    return true;
}

/**
 * Close the row in cur, so that it can be the reference of the next.
 * @param f (Fax*)
 * @return (void)
 */
static void end_row(Fax* f) {
    int n = MIN(f->n, f->cols + 1);
    for (int i = 0; i < 3; i++)
        f->cur[n + i] = f->cols;
    int* t = f->ref;
    f->ref = f->cur;
    f->cur = t;
}

/**
 * Read the next row of T.6 data; true when there was one.
 * @param f (Fax*)
 * @return (bool)
 */
bool fax_row_g4(Fax* f) {
    if (!row_2d(f))
        return false;
    end_row(f);
    return true;
}

/**
 * Skip end-of-line codes and their fill; true when there was one.
 * @param f (Fax*)
 * @return (bool)
 */
static bool skip_eol(Fax* f) {
    u64 at    = f->at;
    int zeros = 0;
    while (f->at < f->nbits && !peek(f, 1)) {
        f->at++;
        zeros++;
    }
    if (zeros >= 11 && f->at < f->nbits) {
        f->at++;
        return true;
    }
    f->at = at;
    return false;
}

/**
 * Go to the next end-of-line code after a damaged row.
 * @param f (Fax*)
 * @return (bool)
 */
static bool resync(Fax* f) {
    while (f->at < f->nbits) {
        if (skip_eol(f))
            return true;
        f->at++;
    }
    return false;
}

/**
 * Turn the changes of the last row into bits, 1 for black.
 * @param f (const Fax*)
 * @param row (u8*)
 * @return (void)
 */
void fax_bits(const Fax* f, u8* row) {
    for (int i = 0; i < f->n; i += 2) {
        int x0 = f->ref[i], x1 = i + 1 < f->n ? f->ref[i + 1] : f->cols;
        for (int x = x0; x < x1;) {
            if (!(x & 7) && x1 - x >= 8) {
                memset(row + (x >> 3), 0xFF, (size_t)((x1 - x) >> 3));
                x += (x1 - x) & ~7;
            } else {
                row[x >> 3] |= (u8)(0x80 >> (x & 7));
                x++;
            }
        }
    }
}

/**
 * Read one row by the K parameter of the filter; false at the end.
 * @param f (Fax*)
 * @param k (int)
 * @param align (bool)
 * @return (bool)
 */
static bool fax_row(Fax* f, int k, bool align) {
    if (align)
        f->at = (f->at + 7) & ~(u64)7;
    if (k < 0)
        return fax_row_g4(f);
    int eols = 0;
    while (skip_eol(f)) {
        if (k > 0) {
            f->two_d = !peek(f, 1);
            f->at++;
        }
        if (++eols == 6)
            return false;
    }
    if (f->at >= f->nbits)
        return false;
    if (!(k > 0 && eols && f->two_d ? row_2d(f) : row_1d(f)) && !resync(f))
        return false;
    end_row(f);
    return true;
}

/**
 * Decode a fax picture to rows of bits. rows 0: as many as there are. Missing rows are white.
 * @param in (Str)
 * @param k (int)
 * @param cols (int)
 * @param rows (int)
 * @param align (bool)
 * @param black_is_1 (bool)
 * @param out (Buf*)
 * @return (void)
 */
void ccitt_decode(Str in, int k, int cols, int rows, bool align, bool black_is_1, Buf* out) {
    if (cols < 1 || cols > 1 << 16 || rows > 1 << 17)
        return;
    size_t stride = ((size_t)cols + 7) / 8, start = out->n;
    Fax f;
    fax_init(&f, in, cols);
    for (int y = 0; (!rows || y < rows) && out->n - start < MAX_STREAM && fax_row(&f, k, align);
         y++) {
        buf_reserve(out, stride);
        memset(out->p + out->n, 0, stride);
        fax_bits(&f, (u8*)out->p + out->n);
        out->n += stride;
    }
    fax_free(&f);
    size_t want = stride * (size_t)MAX(rows, 0), got = out->n - start;
    if (got < want && want <= MAX_STREAM) {
        buf_reserve(out, want - got);
        memset(out->p + out->n, 0, want - got);
        out->n += want - got;
    }
    for (size_t i = start; !black_is_1 && i < out->n; i++)
        out->p[i] = (char)~out->p[i];
}
