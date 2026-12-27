#include "archive.h"

enum { LIST_MAX = 16 << 20, FOLDERS_MAX = 1 << 20, CODERS_MAX = 32, LAYERS = 4 };

enum {
    P_END,
    P_HEADER,
    P_PROPS,
    P_MORE_STREAMS,
    P_STREAMS,
    P_FILES,
    P_PACK,
    P_UNPACK,
    P_SUB,
    P_SIZES,
    P_SUMS,
    P_FOLDER,
    P_CODERS_SIZE,
    P_NUM_STREAMS,
    P_NAMES         = 0x11,
    P_ATTRIBUTES    = 0x15,
    P_PACKED_HEADER = 0x17
};

typedef struct Reader {
    Str s;
    bool bad;
} Reader;

typedef struct Streams {
    u64 at, packed, unpacked;
    Str coder, props;
    bool single, locked;
    u64 packs, folders;
    bool spread;
    u8* sums;
    u32* outs;
} Streams;

/**
 * Take bytes off.
 * @param r (Reader*)
 * @param n (u64)
 * @return (Str) empty when there are not so many
 */
static Str take(Reader* r, u64 n) {
    r->bad |= n > r->s.n;
    if (r->bad)
        return S("");
    Str t = str_sub(r->s, 0, (size_t)n);
    r->s  = str_sub(r->s, (size_t)n, r->s.n);
    return t;
}

/**
 * Take a byte off.
 * @param r (Reader*)
 * @return (u8)
 */
static u8 take_byte(Reader* r) {
    Str t = take(r, 1);
    return t.n ? (u8)t.p[0] : 0;
}

/**
 * Take a number off, whose first byte tells how many follow by its leading ones.
 * @param r (Reader*)
 * @return (u64)
 */
static u64 take_number(Reader* r) {
    u8 first = take_byte(r);
    int more = 0;
    while (more < 8 && first & (0x80 >> more))
        more++;
    Str t = take(r, (u64)more);
    return t.n < (size_t)more
               ? 0
               : le(t.p, more) | (more < 8 ? (u64)(first & (0x7f >> more)) << (8 * more) : 0);
}

/**
 * Take a list of bits off that may be left out when all are set.
 * @param r (Reader*)
 * @param n (u64)
 * @param set (u64*) gets the number of those that are
 * @return (Str) the bits; empty when all are set
 */
static Str take_bits(Reader* r, u64 n, u64* set) {
    *set = n;
    if (take_byte(r) || r->bad)
        return S("");
    Str t = take(r, n / 8 + (n % 8 != 0));
    *set  = 0;
    for (u64 i = 0; i < n && t.n; i++)
        *set += (u8)t.p[i / 8] >> (7 - i % 8) & 1;
    return t;
}

/**
 * Tell whether a bit is set in what take_bits returned.
 * @param bits (Str)
 * @param i (u64)
 * @return (bool)
 */
static bool has_bit(Str bits, u64 i) { return !bits.n || (u8)bits.p[i / 8] >> (7 - i % 8) & 1; }

/**
 * Read where the packed streams are.
 * @param r (Reader*)
 * @param st (Streams*)
 * @return (void)
 */
static void read_pack(Reader* r, Streams* st) {
    st->at    = take_number(r);
    st->packs = take_number(r);
    for (u8 p; (p = take_byte(r)) != P_END && !r->bad;) {
        u64 set;
        if (p == P_SIZES)
            for (u64 i = 0; i < st->packs && !r->bad; i++) {
                u64 n      = take_number(r);
                st->packed = i ? st->packed : n;
            }
        else if (p == P_SUMS) {
            take_bits(r, st->packs, &set);
            r->bad |= set > r->s.n;
            take(r, set * 4);
        } else
            r->bad = true;
    }
}

/**
 * Read how a folder is packed.
 * @param r (Reader*)
 * @param st (Streams*)
 * @param i (u64) its number
 * @return (void)
 */
static void read_folder(Reader* r, Streams* st, u64 i) {
    u64 coders = take_number(r), in = 0, out = 0;
    r->bad |= !coders || coders > CODERS_MAX;
    for (u64 k = 0; k < coders && !r->bad; k++) {
        u8 how    = take_byte(r);
        Str id    = take(r, how & 15);
        u64 ins   = how & 0x10 ? take_number(r) : 1;
        u64 outs  = how & 0x10 ? take_number(r) : 1;
        Str props = how & 0x20 ? take(r, take_number(r)) : S("");
        r->bad |= ins > CODERS_MAX || outs > CODERS_MAX || how & 0xc0;
        in += ins;
        out += outs;
        st->locked |= str_eq(id, S("\x06\xF1\x07\x01"));
        if (!i && !k) {
            st->coder = id;
            st->props = props;
        }
    }
    u64 pairs = out ? out - 1 : 0, packed = in >= pairs ? in - pairs : 0;
    for (u64 k = 0; k < pairs * 2 && !r->bad; k++)
        take_number(r);
    for (u64 k = 0; k < packed && packed > 1 && !r->bad; k++)
        take_number(r);
    st->outs[i] = (u32)out;
    st->single |= !i && coders == 1 && in == 1 && out == 1;
}

/**
 * Read the folders.
 * @param r (Reader*)
 * @param st (Streams*)
 * @return (void)
 */
static void read_unpack(Reader* r, Streams* st) {
    r->bad |= take_byte(r) != P_FOLDER || st->outs;
    st->folders = take_number(r);
    r->bad |= take_byte(r) || st->folders > FOLDERS_MAX || st->folders > r->s.n;
    if (r->bad)
        return;
    st->outs = xcalloc(st->folders + 1, sizeof *st->outs);
    st->sums = xcalloc(st->folders + 1, 1);
    for (u64 i = 0; i < st->folders && !r->bad; i++)
        read_folder(r, st, i);
    r->bad |= take_byte(r) != P_CODERS_SIZE;
    for (u64 i = 0; i < st->folders; i++)
        for (u32 k = 0; k < st->outs[i] && !r->bad; k++) {
            u64 n        = take_number(r);
            st->unpacked = i || k ? st->unpacked : n;
        }
    bool summed = false;
    for (u8 p; (p = take_byte(r)) != P_END && !r->bad;) {
        u64 set;
        r->bad |= p != P_SUMS || summed;
        summed   = true;
        Str bits = r->bad ? S("") : take_bits(r, st->folders, &set);
        if (r->bad)
            break;
        take(r, set * 4);
        for (u64 i = 0; i < st->folders; i++)
            st->sums[i] = has_bit(bits, i);
    }
}

/**
 * Read how the files are spread over the folders.
 * @param r (Reader*)
 * @param st (Streams*)
 * @return (void)
 */
static void read_sub(Reader* r, Streams* st) {
    u8 p = take_byte(r);
    for (u64 i = 0; i < st->folders; i++) {
        u64 n = p == P_NUM_STREAMS && !r->bad ? take_number(r) : 1;
        r->bad |= n > LIST_MAX;
        st->outs[i] = (u32)n;
    }
    p        = p == P_NUM_STREAMS ? take_byte(r) : p;
    u32 seen = 0;
    for (; p != P_END && !r->bad; p = take_byte(r)) {
        u64 sums = 0, set;
        r->bad |= (p != P_SIZES && p != P_SUMS) || seen >> p & 1;
        seen |= 1u << (p & 31);
        for (u64 i = 0; i < st->folders && !r->bad; i++) {
            sums += st->outs[i] == 1 && st->sums[i] ? 0 : st->outs[i];
            for (u32 k = 1; k < st->outs[i] && p == P_SIZES && !r->bad; k++)
                take_number(r);
        }
        if (p != P_SUMS || r->bad)
            continue;
        take_bits(r, sums, &set);
        take(r, set * 4);
    }
}

/**
 * Read the description of the packed streams.
 * @param r (Reader*)
 * @param st (Streams*) empty; free it with streams_free
 * @return (void)
 */
static void read_streams(Reader* r, Streams* st) {
    for (u8 p; (p = take_byte(r)) != P_END && !r->bad;)
        switch (p) {
        case P_PACK:
            read_pack(r, st);
            break;
        case P_UNPACK:
            read_unpack(r, st);
            break;
        case P_SUB:
            r->bad |= st->spread || (st->folders && !st->outs);
            st->spread = true;
            if (!r->bad)
                read_sub(r, st);
            break;
        default:
            r->bad = true;
        }
}

/**
 * Free what read_streams has allocated.
 * @param st (Streams*)
 * @return (void)
 */
static void streams_free(Streams* st) {
    free(st->outs);
    free(st->sums);
    *st = (Streams){0};
}

/**
 * Pass on the names of the files.
 * @param names (Reader) UTF-16, each with a zero at its end
 * @param marks (Reader) what the system said of each file, for those with a bit in `with`
 * @param with (Str)
 * @param n (u64) files
 * @param add (ArchiveName*)
 * @param ud (void*)
 * @return (bool) false when there are fewer names
 */
static bool put_names(Reader names, Reader marks, Str with, u64 n, ArchiveName* add, void* ud) {
    Buf units = {0}, name = {0};
    bool all = true;
    for (u64 i = 0; i < n && all; i++) {
        size_t end = 0;
        while (end + 2 <= names.s.n && (names.s.p[end] || names.s.p[end + 1]))
            end += 2;
        all     = end + 2 <= names.s.n;
        units.n = name.n = 0;
        buf_puts(&units, str_sub(names.s, 0, MIN(end, (size_t)65536)));
        names.s = str_sub(names.s, end + 2, names.s.n);
        utf16_to_utf8((const u16*)(const void*)units.p, units.n / 2, &name);
        Str mark = marks.s.n && has_bit(with, i) ? take(&marks, 4) : S("");
        u32 bits = mark.n ? (u32)le(mark.p, 4) : 0;
        if (bits & 0x10)
            buf_putc(&name, '/');
        u32 mode = bits & 0x8000 ? bits >> 16 : 0;
        if (all)
            add(ud, buf_str(&name), (mode & 0170000) == 0100000 && mode & 0111);
    }
    buf_free(&units);
    buf_free(&name);
    return all;
}

/**
 * Read the list of files.
 * @param r (Reader*)
 * @param add (ArchiveName*)
 * @param ud (void*)
 * @return (ArchiveEnd)
 */
static ArchiveEnd read_files(Reader* r, ArchiveName* add, void* ud) {
    u64 n        = take_number(r), set;
    Reader names = {0}, marks = {0};
    Str with = {0};
    r->bad |= n > r->s.n;
    for (u8 p; (p = take_byte(r)) != P_END && !r->bad;) {
        Reader part = {.s = take(r, take_number(r))};
        if (p == P_NAMES) {
            part.bad |= take_byte(&part) != 0;
            names = part;
        } else if (p == P_ATTRIBUTES) {
            with = take_bits(&part, n, &set);
            part.bad |= take_byte(&part) != 0;
            marks = part;
        }
    }
    bool all = !names.bad && put_names(names, marks.bad ? (Reader){0} : marks, with, n, add, ud);
    return all && !r->bad ? ARCHIVE_ALL : ARCHIVE_PART;
}

/**
 * Tell whether a file begins like a 7z archive.
 * @param head (Str)
 * @return (bool)
 */
bool is_7z(Str head) { return str_starts(head, S("7z\xBC\xAF\x27\x1C")); }

/**
 * Unpack a header that is packed itself.
 * @param s (const Source*)
 * @param r (Reader*) after its mark
 * @param out (Buf*) gets it
 * @return (ArchiveEnd) ARCHIVE_ALL when that worked
 */
static ArchiveEnd unpack_header(const Source* s, Reader* r, Buf* out) {
    Streams st = {0};
    Buf b      = {0};
    bool ok    = false;
    read_streams(r, &st);
    out->n      = 0;
    size_t most = s->spare ? MIN(*s->spare, (size_t)LIST_MAX) : LIST_MAX;
    if (!r->bad && st.single && st.packed <= LIST_MAX && st.unpacked <= most && st.at <= s->size) {
        if (s->spare)
            *s->spare -= (size_t)st.unpacked;
        Str in = source_read(s, 32 + st.at, (size_t)st.packed, &b);
        if (str_eq(st.coder, S("\3\1\1")))
            ok = lzma_unpack(in, st.props, (size_t)st.unpacked, out);
        else if (st.coder.n == 1 && !st.coder.p[0]) {
            buf_puts(out, in);
            ok = true;
        }
    }
    ArchiveEnd end = ok ? ARCHIVE_ALL : st.locked && !r->bad ? ARCHIVE_HIDDEN : ARCHIVE_PART;
    streams_free(&st);
    buf_free(&b);
    return end;
}

/**
 * List the files of a 7z archive.
 * @param s (const Source*) for which is_7z is true
 * @param add (ArchiveName*)
 * @param ud (void*)
 * @return (ArchiveEnd)
 */
ArchiveEnd sevenz_list(const Source* s, ArchiveName* add, void* ud) {
    Buf header = {0}, next = {0};
    Str h          = source_read(s, 0, 32, &header);
    ArchiveEnd end = ARCHIVE_PART;
    u64 at = h.n == 32 ? le(h.p + 12, 8) : 0, n = h.n == 32 ? le(h.p + 20, 8) : 0;
    if (!n || at > s->size || n > LIST_MAX) {
        buf_free(&header);
        return end;
    }
    Reader r = {.s = source_read(s, 32 + at, (size_t)n, &header)};
    u8 mark  = take_byte(&r);
    for (int i = 0; i < LAYERS && mark == P_PACKED_HEADER; i++) {
        end = unpack_header(s, &r, &next);
        if (end != ARCHIVE_ALL)
            break;
        Buf old = header;
        header  = next;
        next    = old;
        r       = (Reader){.s = buf_str(&header)};
        mark    = take_byte(&r);
        end     = ARCHIVE_PART;
    }
    Streams st = {0};
    u8 p       = mark == P_HEADER ? take_byte(&r) : P_END;
    while (p != P_END && p != P_FILES && !r.bad) {
        r.bad |= p != P_STREAMS || st.outs;
        if (!r.bad)
            read_streams(&r, &st);
        p = take_byte(&r);
    }
    if (p == P_FILES && !r.bad)
        end = read_files(&r, add, ud);
    streams_free(&st);
    buf_free(&header);
    buf_free(&next);
    return end;
}
