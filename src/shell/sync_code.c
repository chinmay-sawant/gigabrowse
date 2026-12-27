#include "sync.h"
#include <openssl/crypto.h>
#include <openssl/sha.h>

enum { WORDS = 12, WIDTH = 8, LIST = 2048, BITS = 11 };

/**
 * Return a word of the list.
 * @param i (int)
 * @return (Str)
 */
static Str word_at(int i) {
    const char* p = sync_words + (size_t)i * WIDTH;
    return str_n(p, strnlen(p, WIDTH));
}

/**
 * Append the checked root: four bits of its hash follow it.
 * @param root (const u8*)
 * @param all (u8*) SYNC_ROOT + 1 bytes
 * @return (void)
 */
static void check_bits(const u8* root, u8* all) {
    u8 sum[SHA256_DIGEST_LENGTH];
    SHA256(root, SYNC_ROOT, sum);
    memcpy(all, root, SYNC_ROOT);
    all[SYNC_ROOT] = sum[0] & 0xF0;
}

/**
 * Append the words of a root, with a space between two.
 * @param root (const u8[SYNC_ROOT])
 * @param out (Buf*)
 * @return (void)
 */
void sync_words_of(const u8 root[SYNC_ROOT], Buf* out) {
    u8 all[SYNC_ROOT + 1];
    check_bits(root, all);
    for (int w = 0; w < WORDS; w++) {
        int v = 0;
        for (int i = w * BITS; i < (w + 1) * BITS; i++)
            v = v << 1 | (all[i / 8] >> (7 - i % 8) & 1);
        if (w)
            buf_putc(out, ' ');
        buf_puts(out, word_at(v));
    }
    OPENSSL_cleanse(all, sizeof all);
}

/**
 * Find a word: the whole of it, or its first four letters, which no other one has.
 * @param s (Str) in any case
 * @return (int) -1 when there is none
 */
static int word_find(Str s) {
    for (int i = 0; i < LIST; i++) {
        Str w = word_at(i);
        if (str_ieq(s, w) || (s.n >= 4 && w.n >= s.n && str_ieq(s, str_sub(w, 0, s.n))))
            return i;
    }
    return -1;
}

/**
 * Read a root out of its words, with anything but letters between them.
 * @param text (Str)
 * @param root (u8[SYNC_ROOT])
 * @return (int) 0: done; from 1 on: the word that is not in the list; -1: these are not twelve; -2:
 * they do not belong together
 */
int sync_words_read(Str text, u8 root[SYNC_ROOT]) {
    u8 all[SYNC_ROOT + 1] = {0}, right[SYNC_ROOT + 1];
    int n                 = 0;
    for (size_t i = 0; i < text.n;) {
        size_t end = i;
        while (end < text.n && ch_alpha(text.p[end]))
            end++;
        if (end == i) {
            i++;
            continue;
        }
        const int v = n < WORDS ? word_find(str_sub(text, i, end)) : 0;
        if (v < 0)
            return n + 1;
        for (int b = 0; n < WORDS && b < BITS; b++)
            if (v >> (BITS - 1 - b) & 1)
                all[(n * BITS + b) / 8] |= (u8)(0x80 >> (n * BITS + b) % 8);
        n++;
        i = end;
    }
    if (n != WORDS)
        return -1;
    check_bits(all, right);
    if (all[SYNC_ROOT] != right[SYNC_ROOT])
        return -2;
    memcpy(root, all, SYNC_ROOT);
    OPENSSL_cleanse(all, sizeof all);
    OPENSSL_cleanse(right, sizeof right);
    return 0;
}
