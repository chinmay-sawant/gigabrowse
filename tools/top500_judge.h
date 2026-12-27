#ifndef TOP500_JUDGE_H
#define TOP500_JUDGE_H
#include "gfx.h"
#include <stdio.h>

typedef enum {
    SITE_OK,
    SITE_BROKEN,
    SITE_BLANK,
    SITE_CRASHED,
    SITE_HUNG,
    SITE_STATUS,
    SITE_UNREACHED,
    SITE_REFUSED,
    SITE__N
} SiteVerdict;

static const char* const site_verdicts[] = {"ok",   "broken", "blank",       "crashed",
                                            "hung", "status", "unreachable", "refused"};

typedef struct SiteResult {
    char host[80], reason[120], error[160];
    SiteVerdict verdict;
    int status, text, elements, images, broken_images, errors;
    int load_ms, secs10, cpu_ms, mb;
} SiteResult;

typedef struct SiteFacts {
    bool there;
    int status, text, elements, images, broken_images;
    Str url, title, start;
} SiteFacts;

static const char site_facts[] =
    "(()=>{const n=performance.getEntriesByType('navigation')[0]||{},b=document.body;"
    "let t=b?b.innerText.trim():'',i=[...document.images],k=0;"
    "const look=r=>{for(const e of r.querySelectorAll('*')){k++;const s=e.shadowRoot;if(s){"
    "for(const c of s.children)if(c.checkVisibility())t+=' '+(c.innerText||'').trim();"
    "i.push(...s.querySelectorAll('img'));look(s)}}};look(document);"
    "t=t.trim();i=i.filter(x=>x.currentSrc&&x.complete);"
    "return ['facts',n.responseStatus||0,t.length,k,"
    "i.length,i.filter(x=>!x.naturalWidth).length,location.href,document.title,t.slice(0,400)]"
    ".map(x=>String(x).replace(/\\s+/g,' ')).join('\\t')})()";

/**
 * Take the text before the next separator off the front of s.
 * @param s (Str*)
 * @param sep (char)
 * @return (Str)
 */
static Str site_take(Str* s, char sep) {
    const ptrdiff_t at = str_find_ch(*s, sep);
    const Str out      = str_sub(*s, 0, at < 0 ? s->n : (size_t)at);
    *s                 = str_sub(*s, at < 0 ? s->n : (size_t)at + 1, s->n);
    return out;
}

/**
 * Take a number and the separator after it off the front of s; 0 where there is none.
 * @param s (Str*)
 * @return (int)
 */
static int site_number(Str* s) {
    char z[16];
    const Str cell = site_take(s, '\t');
    snprintf(z, sizeof z, STR_FMT, STR_ARG(cell));
    return atoi(z);
}

/**
 * Tell whether the pattern of a rule in robots.txt matches the start page, "/".
 * @param p (Str)
 * @return (bool)
 */
static bool robots_matches(Str p) {
    bool slash = false;
    for (size_t i = 0; i < p.n; i++) {
        if (p.p[i] == '*')
            continue;
        if (p.p[i] == '$' && i + 1 == p.n)
            return slash || (i && p.p[i - 1] == '*');
        if (p.p[i] != '/' || slash)
            return false;
        slash = true;
    }
    return p.n > 0;
}

/**
 * Tell whether a robots.txt lets every program see the start page (RFC 9309: the rules for "*", the
 * longest that matches counts, and of two as long the one that allows).
 * @param text (Str)
 * @return (bool)
 */
static bool robots_allow(Str text) {
    bool ours = false, naming = false, allowed = true;
    size_t longest = 0;
    while (text.n) {
        Str line   = site_take(&text, '\n');
        line       = site_take(&line, '#');
        Str value  = line;
        Str key    = str_trim(site_take(&value, ':'));
        value      = str_trim(value);
        bool allow = str_ieq(key, S("allow"));
        if (str_ieq(key, S("user-agent"))) {
            ours   = (naming && ours) || str_eq(value, S("*"));
            naming = true;
            continue;
        }
        if (!allow && !str_ieq(key, S("disallow")))
            continue;
        naming = false;
        if (!ours || !robots_matches(value) || value.n < longest)
            continue;
        allowed = allow || (value.n == longest && allowed);
        longest = value.n;
    }
    return allowed;
}

/**
 * Read the facts out of what the browser printed.
 * @param out (Str)
 * @return (SiteFacts) with slices of out
 */
static SiteFacts facts_read(Str out) {
    SiteFacts f = {0};
    while (out.n && !f.there) {
        Str line = site_take(&out, '\n');
        if (!str_starts(line, S("facts\t")))
            continue;
        site_take(&line, '\t');
        f.there         = true;
        f.status        = site_number(&line);
        f.text          = site_number(&line);
        f.elements      = site_number(&line);
        f.images        = site_number(&line);
        f.broken_images = site_number(&line);
        f.url           = site_take(&line, '\t');
        f.title         = site_take(&line, '\t');
        f.start         = line;
    }
    return f;
}

/**
 * Find the first of some words in a text, whatever their case.
 * @param text (Str)
 * @param words (const char* const*)
 * @param n (size_t)
 * @return (const char*) the word, or NULL
 */
static const char* site_says(Str text, const char* const* words, size_t n) {
    for (size_t k = 0; k < n; k++) {
        const Str w = str_c(words[k]);
        for (size_t i = 0; i + w.n <= text.n; i++)
            if (str_ieq(str_sub(text, i, i + w.n), w))
                return words[k];
    }
    return NULL;
}

/**
 * Tell which sign of a check against robots a page shows. We do not try to get past it.
 * @param f (const SiteFacts*)
 * @return (const char*) or NULL
 */
static const char* site_robot_check(const SiteFacts* f) {
    static const char* const title[] = {"just a moment",
                                        "attention required",
                                        "access denied",
                                        "pardon our interruption",
                                        "robot or human",
                                        "are you a robot",
                                        "captcha",
                                        "bot verification",
                                        "security check",
                                        "ddos-guard",
                                        "human verification",
                                        "un instant",
                                        "verify you are human"};
    static const char* const text[]  = {"verify you are human",
                                        "verify that you are human",
                                        "checking your browser",
                                        "are you a robot",
                                        "not a robot",
                                        "unusual traffic",
                                        "press & hold",
                                        "enable javascript and cookies to continue",
                                        "performing security verification",
                                        "automated access",
                                        "confirm you are human",
                                        "continue shopping"};
    if (f->status == 403 || f->status == 429 || f->status == 401)
        return f->status == 429 ? "answer 429" : f->status == 403 ? "answer 403" : "answer 401";
    if (!f->text && !str_trim(f->title).n && !f->images && f->elements < 40)
        return f->status == 202 ? "answer 202 and only a script" : "only a script, no title";
    const char* sign = site_says(f->title, title, ARRAY_LEN(title));
    return sign || f->text > 1500 ? sign : site_says(f->start, text, ARRAY_LEN(text));
}

/**
 * Measure how much of a picture has the colour that most of it has.
 * @param s (const Surface*)
 * @return (f64) 0 to 1
 */
static f64 site_uniform(const Surface* s) {
    u32 common   = 0;
    size_t votes = 0, same = 0;
    const size_t all = (size_t)s->w * (size_t)s->h;
    for (int pass = 0; pass < 2; pass++)
        for (int y = 0; y < s->h; y++)
            for (int x = 0; x < s->w; x++) {
                const u32 px = s->px[(size_t)y * (size_t)s->stride + (size_t)x];
                if (pass)
                    same += px == common;
                else if (!votes) {
                    common = px;
                    votes  = 1;
                } else
                    votes += px == common ? 1 : (size_t)-1;
            }
    return all ? (f64)same / (f64)all : 1;
}

/**
 * Judge a page that came, by its facts and its picture.
 * @param f (const SiteFacts*)
 * @param uniform (f64) of site_uniform
 * @param r (SiteResult*) gets verdict and reason
 * @return (void)
 */
static void site_judge(const SiteFacts* f, f64 uniform, SiteResult* r) {
    static const char* const failing[] = {"application error: a client-side exception",
                                          "something went wrong",
                                          "browser is not supported",
                                          "browser isn't supported",
                                          "browser is no longer supported",
                                          "unsupported browser",
                                          "update your browser",
                                          "upgrade your browser",
                                          "outdated browser",
                                          "enable javascript",
                                          "javascript is disabled",
                                          "javascript is required",
                                          "an unexpected error"};
    const char* sign                   = site_robot_check(f);
    r->verdict                         = SITE_OK;
    if (sign) {
        r->verdict = SITE_REFUSED;
        snprintf(r->reason, sizeof r->reason, "%s", sign);
    } else if (f->status >= 400) {
        r->verdict = SITE_STATUS;
        snprintf(r->reason, sizeof r->reason, "answer %d", f->status);
    } else if (uniform > .997) {
        r->verdict = SITE_BLANK;
        snprintf(r->reason, sizeof r->reason, "%.1f %% of one colour", uniform * 100);
    } else if ((sign = site_says(f->start, failing, ARRAY_LEN(failing)))) {
        r->verdict = SITE_BROKEN;
        snprintf(r->reason, sizeof r->reason, "says \"%s\"", sign);
    } else if (f->text < 100 && f->images < 2 && f->elements < 200) {
        r->verdict = SITE_BROKEN;
        snprintf(r->reason, sizeof r->reason, "%d characters, %d pictures", f->text, f->images);
    }
}

/**
 * Take the next error that no script caught out of what the browser wrote to stderr.
 * @param log (Str*) what is left to read
 * @param out (char*) the message without the place where it happened
 * @param cap (size_t)
 * @return (bool) false at the end
 */
static bool site_next_error(Str* log, char* out, size_t cap) {
    const Str head = S("console: Uncaught "), promise = S("(in promise) ");
    while (log->n) {
        Str line = site_take(log, '\n');
        if (!str_starts(line, head))
            continue;
        line = str_sub(line, head.n, line.n);
        if (str_starts(line, promise))
            line = str_sub(line, promise.n, line.n);
        const ptrdiff_t place = str_find(line, S(" (http"));
        line     = str_trim(str_cut(str_sub(line, 0, place < 0 ? line.n : (size_t)place), cap - 1));
        size_t n = 0;
        for (size_t i = 0; i < line.n; i++)
            out[n++] = (u8)line.p[i] < ' ' ? ' ' : line.p[i];
        out[n] = 0;
        return true;
    }
    return false;
}

/**
 * Append a result as a line of results.tsv.
 * @param r (const SiteResult*)
 * @param out (Buf*)
 * @return (void)
 */
static void result_write(const SiteResult* r, Buf* out) {
    buf_printf(out, "%s\t%s\t%s\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%s\n", r->host,
               site_verdicts[r->verdict], r->reason, r->status, r->text, r->elements, r->images,
               r->broken_images, r->errors, r->load_ms, r->secs10, r->cpu_ms, r->mb, r->error);
}

/**
 * Read a line of results.tsv.
 * @param line (Str)
 * @param r (SiteResult*)
 * @return (bool) false when it is none, such as one that was cut short
 */
static bool result_read(Str line, SiteResult* r) {
    *r             = (SiteResult){0};
    const Str host = site_take(&line, '\t'), verdict = site_take(&line, '\t'),
              reason = site_take(&line, '\t');
    while (r->verdict < SITE__N && !str_eq(verdict, str_c(site_verdicts[r->verdict])))
        r->verdict++;
    if (r->verdict == SITE__N || !host.n || host.n >= sizeof r->host)
        return false;
    snprintf(r->host, sizeof r->host, STR_FMT, STR_ARG(host));
    snprintf(r->reason, sizeof r->reason, STR_FMT, STR_ARG(reason));
    int* const numbers[] = {&r->status, &r->text,    &r->elements, &r->images, &r->broken_images,
                            &r->errors, &r->load_ms, &r->secs10,   &r->cpu_ms, &r->mb};
    for (size_t i = 0; i < ARRAY_LEN(numbers); i++)
        *numbers[i] = site_number(&line);
    snprintf(r->error, sizeof r->error, STR_FMT, STR_ARG(line));
    return true;
}
#endif
