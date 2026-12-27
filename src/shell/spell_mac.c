#include "spell.h"
#include "objc.h"
#include <dispatch/dispatch.h>
#include <stdlib.h>

#define JOBS_MAX 64
#define WORD_MAX 200
#define BAD_MAX 2000

typedef struct Job {
    long number;
    u32 ticket;
    Str text;
} Job;

typedef struct Found {
    long number;
    size_t n;
    NSRange_ at[];
} Found;

static VEC(Job) jobs;
static long tag;

/**
 * Return the spell checker the application shares, set up on first use.
 * @return (id)
 */
static id checker(void) {
    id c = MSG(id, CLS("NSSpellChecker"), "sharedSpellChecker");
    if (!tag) {
        tag = MSG(long, CLS("NSSpellChecker"), "uniqueSpellDocumentTag");
        MSG(void, c, "setAutomaticallyIdentifiesLanguages:", (BOOL)YES);
    }
    return c;
}

/**
 * Return an autoreleased NSString.
 * @param s (Str)
 * @return (id) NULL when s is not UTF-8
 */
static id string(Str s) {
    id o = MSG(id, MSG(id, CLS("NSString"), "alloc"),
               "initWithBytes:length:encoding:", (const void*)s.p, (unsigned long)s.n, 4UL);
    return o ? MSG(id, o, "autorelease") : NULL;
}

/**
 * Return the byte that is some UTF-16 units after another one.
 * @param s (Str)
 * @param at (size_t)
 * @param units (unsigned long)
 * @return (size_t)
 */
static size_t past(Str s, size_t at, unsigned long units) {
    const char *p = s.p + at, *end = s.p + s.n;
    while (p < end && units) {
        const unsigned long wide = utf8_next(&p, end) > 0xFFFF ? 2 : 1;
        units -= MIN(units, wide);
    }
    return (size_t)(p - s.p);
}

/**
 * On the main thread: turn the ranges into bytes and answer.
 * @param ud (void*) Found, freed here
 * @return (void)
 */
static void deliver(void* ud) {
    Found* f = ud;
    for (size_t i = 0; i < jobs.n; i++) {
        if (jobs.p[i].number != f->number)
            continue;
        const Job j    = jobs.p[i];
        SpellSpan* bad = xcalloc(f->n + 1, sizeof *bad);
        size_t n = 0, byte = 0;
        unsigned long unit = 0;
        jobs.p[i]          = jobs.p[--jobs.n];
        for (size_t k = 0; k < f->n; k++) {
            if (f->at[k].location < unit)
                continue;
            const size_t a = past(j.text, byte, f->at[k].location - unit);
            byte           = past(j.text, a, f->at[k].length);
            unit           = f->at[k].location + f->at[k].length;
            bad[n++]       = (SpellSpan){(u32)a, (u32)byte};
        }
        spell_answer(j.ticket, bad, n);
        free(bad);
        free((char*)j.text.p);
        break;
    }
    free(f);
}

typedef struct Block {
    void* isa;
    int flags, reserved;
    void (*invoke)(struct Block*, long, id, id, long);

    const struct BlockDesc {
        unsigned long reserved, size;
    }* desc;
} Block;

extern void* _NSConcreteGlobalBlock[32];

/**
 * Completion block, on any thread: copy what was found and take it to the main thread.
 * @param b (Block*)
 * @param number (long)
 * @param results (id) NSArray of NSTextCheckingResult
 * @param orthography (id)
 * @param words (long)
 * @return (void)
 */
static void checked(Block* b, long number, id results, id orthography, long words) {
    const unsigned long n = MIN(MSG(unsigned long, results, "count"), (unsigned long)BAD_MAX);
    Found* f              = xcalloc(1, sizeof *f + n * sizeof *f->at);
    f->number             = number;
    f->n                  = n;
    for (unsigned long i = 0; i < n; i++)
        f->at[i] = MSG(NSRange_, MSG(id, results, "objectAtIndex:", i), "range");
    dispatch_async_f(dispatch_get_main_queue(), f, deliver);
}

static const struct BlockDesc block_desc = {0, sizeof(Block)};
static Block block = {_NSConcreteGlobalBlock, 1 << 28, 0, checked, &block_desc};

/**
 * SpellSource.check.
 * @param ticket (u32)
 * @param text (Str)
 * @return (bool)
 */
static bool check(u32 ticket, Str text) {
    typedef long (*Request)(id, SEL, id, NSRange_, u64, id, long, void*);

    enum { SPELLING = 1 << 1 };

    void* pool = objc_autoreleasePoolPush();
    id s = string(text), c = s ? checker() : NULL;
    if (c) {
        if (jobs.n >= JOBS_MAX) {
            free((char*)jobs.p[0].text.p);
            vec_remove(&jobs, 0);
        }
        const NSRange_ all = {0, MSG(unsigned long, s, "length")};
        const char* name   = "requestCheckingOfString:range:types:options:inSpellDocumentWithTag:"
                             "completionHandler:";
        const long number  = ((Request)objc_msgSend)(c, sel_registerName(name), s, all,
                                                    (u64)SPELLING, NULL, tag, &block);
        vec_push(&jobs, (Job){number, ticket, {str_dupz(text), text.n}});
    }
    objc_autoreleasePoolPop(pool);
    return c != NULL;
}

/**
 * SpellSource.guess.
 * @param word (Str)
 * @param out (char[][SPELL_WORD])
 * @param max (int)
 * @return (int)
 */
static int guess(Str word, char out[][SPELL_WORD], int max) {
    int n      = 0;
    void* pool = objc_autoreleasePoolPush();
    id s       = word.n <= WORD_MAX ? string(word) : NULL;
    if (s) {
        typedef id (*Guesses)(id, SEL, NSRange_, id, id, long);

        const NSRange_ all = {0, MSG(unsigned long, s, "length")};
        id c               = checker();
        id list            = ((Guesses)objc_msgSend)(
            c, sel_registerName("guessesForWordRange:inString:language:inSpellDocumentWithTag:"),
            all, s, NULL, tag);
        for (unsigned long i = 0, k = MSG(unsigned long, list, "count"); i < k && n < max; i++) {
            const char* z = MSG(const char*, MSG(id, list, "objectAtIndex:", i), "UTF8String");
            if (z && *z && strlen(z) < SPELL_WORD)
                memcpy(out[n++], z, strlen(z) + 1);
        }
    }
    objc_autoreleasePoolPop(pool);
    return n;
}

/**
 * SpellSource.learn: the word goes into the user's dictionary, which all applications share.
 * @param word (Str)
 * @return (void)
 */
static void learn(Str word) {
    void* pool = objc_autoreleasePoolPush();
    id s       = string(word);
    if (s)
        MSG(void, checker(), "learnWord:", s);
    objc_autoreleasePoolPop(pool);
}

/**
 * SpellSource.ignore.
 * @param word (Str)
 * @return (void)
 */
static void ignore(Str word) {
    void* pool = objc_autoreleasePoolPush();
    id s = string(word), c = checker();
    if (s)
        MSG(void, c, "ignoreWord:inSpellDocumentWithTag:", s, tag);
    objc_autoreleasePoolPop(pool);
}

const SpellSource spell_macos = {check, guess, learn, ignore};
