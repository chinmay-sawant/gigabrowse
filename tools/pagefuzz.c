#include "../tests/shrink.h"
#include "css_props.h"
#include "engine.h"
#include "media.h"
#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static u64 rs = 1;
static bool mixed;

/**
 * Return a random number below n (xorshift64*), 0 when n is 0.
 * @param n (u32)
 * @return (u32)
 */
static u32 rnd(u32 n) {
    rs ^= rs << 13;
    rs ^= rs >> 7;
    rs ^= rs << 17;
    return n ? (u32)((rs * 0x2545F4914F6CDD1Dull) >> 33) % n : 0;
}

#define PICK(a) ((a)[rnd(ARRAY_LEN(a))])

/**
 * Return true once in n calls on average.
 * @param n (u32)
 * @return (bool)
 */
static bool one_in(u32 n) { return rnd(n) == 0; }

#define X(id, name, f, d, kind, fields, grammar, ...) {name, grammar},

static const struct {
    const char *name, *grammar;
} longhands[] = {CSS_LONGHANDS(X)};

#undef X
#define X(id, name, ...) name,
static const char* const shorthands[] = {CSS_SHORTHANDS(X)};
static const char* const logicals[]   = {CSS_LOGICALS(X)};
#undef X
static const char* const names[] = {"a", "b", "c", "main", "x1"};

/**
 * Append a random number, often an extreme one; negative ones only unless positive.
 * @param o (Buf*)
 * @param positive (bool)
 * @return (void)
 */
static void number(Buf* o, bool positive) {
    static const char* const odd[] = {"0",      "1",    "2",   "3",    "0.5",
                                      "10",     "100",  "1e9", "1e38", "99999999999",
                                      "0.0001", "33.3", "7",   "20",   "50"};
    if (!positive && one_in(5))
        buf_putc(o, '-');
    buf_puts(
        o,
        str_c(
            odd[one_in(4) ? rnd(ARRAY_LEN(odd)) : (u32[]){0, 1, 2, 3, 5, 11, 12, 13, 14}[rnd(9)]]));
}

/**
 * Append a random length, sometimes calc() or another function, or a percentage.
 * @param o (Buf*)
 * @param positive (bool)
 * @param percent (bool)
 * @return (void)
 */
static void length(Buf* o, bool positive, bool percent) {
    static const char* const units[] = {"px", "px", "px",  "em",  "rem", "vw",   "vh", "ch",
                                        "ex", "lh", "cqw", "cqi", "in",  "vmin", "dvh"};
    if (one_in(14)) {
        buf_puts(o, S("calc("));
        length(o, false, percent);
        buf_puts(o, one_in(2) ? S(" + ") : S(" - "));
        length(o, false, percent);
        buf_putc(o, ')');
        return;
    }
    if (one_in(40)) {
        static const char* const fn[] = {
            "min(10px, 5%)", "max(1em, 2px)",        "clamp(1px, 10vw, 3em)",
            "calc(1px / 0)", "calc(infinity * 1px)", "calc(NaN * 1px)",
            "var(--v)",      "var(--w, 3px)",        "env(safe-area-inset-top, 2px)"};
        buf_puts(o, str_c(PICK(fn)));
        return;
    }
    number(o, positive);
    buf_puts(o, percent && one_in(4) ? S("%") : str_c(PICK(units)));
}

/**
 * Append a random entry of the fixed list for a type; false when t has none.
 * @param t (Str)
 * @param o (Buf*)
 * @return (bool)
 */
static bool sample_value(Str t, Buf* o) {
    static const char* const colors[] = {"red",
                                         "transparent",
                                         "#0008",
                                         "currentcolor",
                                         "rgb(1 2 3 / .5)",
                                         "hsl(20deg 50% 50%)",
                                         "color-mix(in oklch, red, blue 30%)",
                                         "canvas",
                                         "light-dark(red, green)",
                                         "lab(50% 20 20)",
                                         "color(display-p3 1 0 0)"};
    static const char* const images[] = {
        "linear-gradient(red, blue)",
        "radial-gradient(circle at 10% 10%, red 0, blue 1e9px)",
        "conic-gradient(from 1turn, red, blue)",
        "repeating-linear-gradient(red 0, blue 0)",
        "url(data:image/gif;base64,R0lGODlhAQABAAAAACw=)",
        ("url(\"data:image/svg+xml,<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 9 9'><path "
         "d='M0 0L9 9H3z'/></svg>\")"),
        "image-set(linear-gradient(red, red) 1x)",
        "repeating-radial-gradient(1px at 0 0, red, blue 1px)",
        "cross-fade(red, blue)"};
    static const char* const fns[] = {
        "rotate(30deg)",         "scale(0)",
        "scale(1e20)",           "translate(50%, -1e9px)",
        "matrix(1,2,3,4,5,6)",   "perspective(1px)",
        "rotate3d(1,1,1,45deg)", "skewX(90deg)",
        "translateZ(100px)",     "matrix3d(0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0)"};
    static const char* const filters[] = {
        "blur(3px)",     "blur(1000px)", "drop-shadow(1px 1px 2px red)",
        "brightness(2)", "url(#f)",      "hue-rotate(1turn)",
        "opacity(.5)",   "contrast(1e9)"};
    static const char* const shapes[] = {
        "circle(50%)",  "inset(10px round 5px)", "polygon(0 0, 100% 0, 50% 1e9px)",
        "ellipse(0 0)", "path('M0 0L10 10H1z')", "xywh(0 0 1px 1px)",
        "url(#c)"};
    static const char* const tracks[] = {"1fr",
                                         "auto",
                                         "minmax(0, 1fr)",
                                         "min-content",
                                         "fit-content(10%)",
                                         "repeat(3, 1fr)",
                                         "repeat(auto-fill, 20px)",
                                         "repeat(auto-fit, minmax(10px, 1fr))",
                                         "[a] 10px [b]",
                                         "repeat(2, [a] 5px)",
                                         "subgrid"};
    static const char* const eases[]  = {"ease", "steps(3, jump-none)", "cubic-bezier(0, 9, 1, -9)",
                                         "linear(0, 2 50%, 1)", "step-end"};
    static const char* const lines[]  = {"1", "-1",  "span 2", "auto", "span 9999",
                                         "a", "b 2", "-7",     "3"};
    static const char *const urls[] = {"url(#c)", "url(data:,x)"}, *const times[] = {"10ms", "1s"},
                             *const angles[] = {"45deg", "-3turn"};
    static const char* const strings[]       = {"\"x\"", "\"\"", "\"\\5d0 long text \""};
    static const char* const counters[]      = {
        "\"x\"", "\"\"", "\"\\5d0 long text \"", "counter(a)", "counters(a, '.')", "attr(id)"};
#define LIST(name, list)                                                                           \
    {                                                                                              \
        name, list, ARRAY_LEN(list)                                                                \
    }

    static const struct {
        const char* type;
        const char* const* list;
        u32 n;
    } samples[] = {
        LIST("color", colors),      LIST("image", images),       LIST("transform-fn", fns),
        LIST("filter-fn", filters), LIST("basic-shape", shapes), LIST("grid-template", tracks),
        LIST("track-size", tracks), LIST("easing", eases),       LIST("grid-line", lines),
        LIST("string", strings),    LIST("counter", counters),   LIST("url", urls),
        LIST("time", times),        LIST("angle", angles)};

#undef LIST
    for (size_t i = 0; i < ARRAY_LEN(samples); i++)
        if (str_eq(t, str_c(samples[i].type))) {
            buf_puts(o, str_c(samples[i].list[rnd(samples[i].n)]));
            return true;
        }
    return false;
}

/**
 * Append a random length, or a sizing keyword for "size"; false when t is no type of lengths.
 * @param t (Str)
 * @param pos (bool)
 * @param o (Buf*)
 * @return (bool)
 */
static bool length_value(Str t, bool pos, Buf* o) {
    static const char* const sizes[] = {"auto", "min-content", "max-content", "fit-content",
                                        "stretch"};
    bool size                        = str_eq(t, S("size"));
    if (size || str_eq(t, S("lp")) || str_eq(t, S("svg-lp")) || str_eq(t, S("max-size"))) {
        if (size && one_in(4))
            buf_puts(o, str_c(PICK(sizes)));
        else
            length(o, pos || t.n > 4 || size, true);
        return true;
    }
    bool width = str_eq(t, S("line-width"));
    if (!width && !str_eq(t, S("length")) && !str_eq(t, S("hanging")))
        return false;
    length(o, pos || width, false);
    return true;
}

/**
 * Append a random value for a grammar's <type>; an unknown type gives an identifier.
 * @param t (Str)
 * @param o (Buf*)
 * @return (void)
 */
static void type_value(Str t, Buf* o) {
    bool pos = str_ends(t, S("+"));
    if (pos)
        t.n--;
    if (sample_value(t, o) || length_value(t, pos, o))
        return;
#define IS(z) str_eq(t, S(z))
    if (IS("num") || IS("alpha") || IS("numpct") || IS("weight"))
        number(o, pos || !IS("num"));
    else if (IS("int") || IS("int0") || IS("int1") || IS("ratio"))
        buf_printf(o, "%s%u", IS("int") && one_in(4) ? "-" : "",
                   one_in(12) ? 1000000000u : rnd(9) + IS("int1"));
    else if (IS("pct")) {
        number(o, pos);
        buf_putc(o, '%');
    } else if (IS("position") || IS("pos2")) {
        length(o, false, true);
        buf_putc(o, ' ');
        length(o, false, true);
    } else if (IS("family"))
        buf_puts(o, one_in(3) ? S("F") : S("serif"));
    else
        buf_puts(o, str_c(PICK(names)));
#undef IS
}

/**
 * Find the end of the operand that starts at i, on the level of | (3), || (2), && (1) or
 * juxtaposition (0).
 * @param g (Str)
 * @param i (size_t)
 * @param level (int)
 * @return (size_t)
 */
static size_t operand(Str g, size_t i, int level) {
    for (int depth = 0; i < g.n; i++) {
        char c = g.p[i];
        if (c == '<') {
            while (i < g.n && g.p[i] != '>')
                i++;
            continue;
        }
        if (c == '[' || c == '(')
            depth++;
        else if (c == ']' || c == ')')
            depth--;
        else if (depth <= 0) {
            bool two = i + 1 < g.n && g.p[i + 1] == c;
            if (c == '|' && !two && level == 3)
                return i;
            if (c == '|' && two) {
                if (level == 2)
                    return i;
                i++;
            }
            if (c == '&' && level == 1)
                return i;
            if (c == ' ' && level == 0)
                return i;
        }
    }
    return g.n;
}

/**
 * Return the end of the term at the start of g, before its multipliers.
 * @param g (Str)
 * @return (size_t)
 */
static size_t term_end(Str g) {
    if (g.p[0] == '<')
        return (size_t)MAX(str_find_ch(g, '>'), 0) + 1;
    size_t end = 0;
    if (g.p[0] != '[') {
        while (end < g.n && !strchr("?*+#{", g.p[end]))
            end++;
        return end;
    }
    for (int d = 0; end < g.n; end++)
        if (g.p[end] == '[')
            d++;
        else if (g.p[end] == ']' && --d == 0)
            return end + 1;
    return end;
}

/**
 * Read the multipliers m of a term: the least and most repeats; true for a comma between them.
 * @param m (Str)
 * @param lo (u32*)
 * @param hi (u32*)
 * @return (bool)
 */
static bool multipliers(Str m, u32* lo, u32* hi) {
    bool comma = false;
    *lo = *hi = 1;
    for (size_t i = 0; i < m.n; i++) {
        if (m.p[i] == '?')
            *lo = 0;
        else if (m.p[i] == '*') {
            *lo = 0;
            *hi = 4;
        } else if (m.p[i] == '+')
            *hi = 4;
        else if (m.p[i] == '#') {
            comma = true;
            *hi   = 3;
        } else if (m.p[i] == '{') {
            *lo           = (u32)atoi(m.p + i + 1);
            const char* c = memchr(m.p + i, ',', m.n - i);
            *hi           = c ? (u32)atoi(c + 1) : *lo;
            if (*hi < *lo)
                *hi = *lo + 1;
            break;
        }
    }
    return comma;
}

static void expand(Str g, int level, Buf* o, int depth);

/**
 * Append a random number of values for one term with its multipliers.
 * @param g (Str)
 * @param o (Buf*)
 * @param depth (int)
 * @return (void)
 */
static void expand_term(Str g, Buf* o, int depth) {
    size_t end = term_end(g);
    Str core   = str_sub(g, 0, end);
    u32 lo, hi;
    bool comma = multipliers(str_sub(g, end, g.n), &lo, &hi);
    for (u32 n = lo + rnd(hi - lo + 1), i = 0; i < n; i++) {
        if (i)
            buf_puts(o, comma ? S(", ") : S(" "));
        if (core.p[0] == '[')
            expand(str_sub(core, 1, core.n - 1), 3, o, depth + 1);
        else if (core.p[0] == '<')
            type_value(str_sub(core, 1, core.n - 1), o);
        else
            buf_puts(o, core);
    }
}

/**
 * Append a random value for a grammar; level is the operator to split at, -1 for a term.
 * @param g (Str)
 * @param level (int)
 * @param o (Buf*)
 * @param depth (int)
 * @return (void)
 */
static void expand(Str g, int level, Buf* o, int depth) {
    g = str_trim(g);
    if (!g.n || depth > 40)
        return;
    if (level < 0) {
        expand_term(g, o, depth);
        return;
    }
    Str part[64];
    u32 n = 0;
    for (size_t i = 0; i < g.n && n < 64;) {
        while (i < g.n && g.p[i] == ' ')
            i++;
        size_t e = operand(g, i, level);
        if (e > i)
            part[n++] = str_sub(g, i, e);
        i = e + (level == 1 || level == 2 ? 2 : 1);
    }
    if (!n)
        return;
    if (level == 3) {
        expand(part[rnd(n)], 2, o, depth + 1);
        return;
    }
    if (level)
        for (u32 i = n; i > 1; i--) {
            u32 k       = rnd(i);
            Str t       = part[k];
            part[k]     = part[i - 1];
            part[i - 1] = t;
        }
    if (level == 2)
        n = 1 + rnd(n);
    for (u32 i = 0; i < n; i++) {
        if (i)
            buf_putc(o, ' ');
        expand(part[i], level - 1, o, depth + 1);
    }
}

/**
 * Append a random value for a property's grammar, sometimes a CSS-wide keyword.
 * @param grammar (const char*)
 * @param o (Buf*)
 * @return (void)
 */
static void value_for(const char* grammar, Buf* o) {
    static const char* const wide[] = {"inherit", "initial",  "unset",
                                       "revert",  "var(--v)", "revert-layer"};
    if (one_in(25) || !grammar[0])
        buf_puts(o, str_c(PICK(wide)));
    else
        expand(str_c(grammar), 3, o, 0);
}

/**
 * Append a random declaration with its semicolon.
 * @param o (Buf*)
 * @return (void)
 */
static void declaration(Buf* o) {
    static const struct {
        const char *name, *grammar;
    } often[] = {{"display",
                  "none|block|inline|inline-block|flex|inline-flex|grid|inline-grid|table|inline-"
                  "table|table-row|table-cell|table-row-group|table-caption|table-column|list-"
                  "item|contents|flow-root|ruby|ruby-text|run-in"},
                 {"position", "static|relative|absolute|fixed|sticky"},
                 {"float", "left|right|none"},
                 {"width", "<size>"},
                 {"height", "<size>"},
                 {"overflow", "visible|hidden|scroll|auto|clip"},
                 {"columns", "<int1>"},
                 {"margin", "<lp>{1,4}"},
                 {"padding", "<lp+>{1,4}"},
                 {"writing-mode", "vertical-rl|vertical-lr|horizontal-tb"},
                 {"direction", "rtl|ltr"},
                 {"contain", "none|strict|content|size|layout paint"},
                 {"white-space", "normal|pre|nowrap|pre-wrap|break-spaces"},
                 {"container-type", "size|inline-size|normal"},
                 {"content", "<counter>|none|<image>"},
                 {"will-change", "transform|opacity"},
                 {"border", "<line-width> [solid|dotted|double|groove] <color>"},
                 {"font", "<length+> <family>"},
                 {"counter-increment", "a <int>"},
                 {"grid-template-areas", "\"a b\" \"a c\""},
                 {"flex", "<num+> <num+> <size>"},
                 {"inset", "<lp>{1,4}"},
                 {"transition", "all 20ms"},
                 {"animation", "k <time+> infinite"},
                 {"-webkit-line-clamp", "<int1>"},
                 {"--v", "<lp>|<color>|var(--w)"},
                 {"--w", "<lp>|var(--v)|a b c"},
                 {"content-visibility", "auto|hidden|visible"},
                 {"zoom", "<num+>"},
                 {"all", "unset|initial"},
                 {"background", "<image>, <color>"}};

    u32 k = rnd(10);
    if (k < 4) {
        u32 i = rnd(ARRAY_LEN(often));
        buf_printf(o, "%s: ", often[i].name);
        value_for(often[i].grammar, o);
    } else if (k < 9) {
        u32 i = rnd(ARRAY_LEN(longhands));
        buf_printf(o, "%s: ", longhands[i].name);
        value_for(longhands[i].grammar, o);
    } else {
        buf_printf(o, "%s: ", one_in(3) ? PICK(shorthands) : PICK(logicals));
        for (u32 n = 1 + rnd(2); n--;) {
            length(o, true, true);
            buf_putc(o, ' ');
        }
    }
    if (one_in(20))
        buf_puts(o, S(" !important"));
    buf_puts(o, S("; "));
}

typedef enum { U_CSS, U_HTML, U_JS, U_KINDS } UnitKind;

typedef struct Unit {
    UnitKind kind;
    Str s;
} Unit;

typedef struct Doc {
    VEC(Unit) u;
    bool quirks;
} Doc;

static const char* const tags[] = {
    "div",      "div",    "div",      "span",   "span",     "p",       "a",        "b",
    "i",        "table",  "tr",       "td",     "tbody",    "caption", "col",      "colgroup",
    "ul",       "ol",     "li",       "input",  "textarea", "select",  "option",   "optgroup",
    "button",   "form",   "fieldset", "legend", "details",  "summary", "dialog",   "iframe",
    "img",      "canvas", "video",    "svg",    "template", "slot",    "label",    "meter",
    "progress", "output", "object",   "embed",  "ruby",     "rt",      "rp",       "br",
    "hr",       "wbr",    "pre",      "math",   "h1",       "marquee", "center",   "font",
    "map",      "area",   "style",    "link",   "picture",  "source",  "datalist", "x-a",
    "x-b",      "bdi",    "bdo",      "sub",    "sup",      "q",       "frameset", "frame",
    "nobr",     "dl",     "dt",       "dd"};
static const char* const svgs[]     = {"g",
                                       "rect",
                                       "circle",
                                       "path",
                                       "text",
                                       "tspan",
                                       "use",
                                       "defs",
                                       "clipPath",
                                       "mask",
                                       "pattern",
                                       "linearGradient",
                                       "stop",
                                       "filter",
                                       "feGaussianBlur",
                                       "feTurbulence",
                                       "feMerge",
                                       "foreignObject",
                                       "symbol",
                                       "marker",
                                       "image",
                                       "svg",
                                       "animate",
                                       "polygon",
                                       "textPath",
                                       "switch",
                                       "a"};
static const char* const attrs[][2] = {
    {"id", "a"},
    {"id", "f"},
    {"id", "c"},
    {"class", "a"},
    {"class", "a b"},
    {"class", "c"},
    {"hidden", ""},
    {"dir", "rtl"},
    {"dir", "auto"},
    {"contenteditable", ""},
    {"tabindex", "0"},
    {"popover", ""},
    {"colspan", "3"},
    {"rowspan", "0"},
    {"rowspan", "65534"},
    {"colspan", "1000"},
    {"width", "50%"},
    {"width", "100"},
    {"height", "20"},
    {"width", "99999"},
    {"border", "3"},
    {"cellpadding", "5"},
    {"type", "checkbox"},
    {"type", "radio"},
    {"type", "file"},
    {"type", "range"},
    {"type", "number"},
    {"type", "date"},
    {"type", "color"},
    {"type", "image"},
    {"value", "7"},
    {"multiple", ""},
    {"size", "3"},
    {"open", ""},
    {"src", "data:text/html,<p>x<script>parent.postMessage(1,'*')</script>"},
    {"src", "about:blank"},
    {"srcdoc", "<b>in</b><script>try{parent.op&&parent.op(99)}catch(e){}</script>"},
    {"src", "data:image/gif;base64,R0lGODlhAQABAAAAACw="},
    {"href", "#a"},
    {"href", "javascript:op(5)"},
    {"slot", "s"},
    {"name", "a"},
    {"name", "n1"},
    {"form", "a"},
    {"usemap", "#a"},
    {"shape", "circle"},
    {"coords", "1,1,50"},
    {"sizes", "100vw"},
    {"srcset", "data:image/gif;base64,R0lGODlhAQABAAAAACw= 2x"},
    {"loading", "lazy"},
    {"draggable", "true"},
    {"inert", ""},
    {"autofocus", ""},
    {"disabled", ""},
    {"checked", ""},
    {"shadowrootmode", "open"},
    {"start", "-5"},
    {"reversed", ""},
    {"span", "1000"},
    {"onfocus", "op(3)"},
    {"onload", "op(4)"},
    {"onerror", "op(6)"},
    {"onscroll", "op(7)"},
    {"ontoggle", "op(8)"},
    {"onclick", "op(9)"},
    {"rows", "1000000"},
    {"maxlength", "2"},
    {"list", "a"},
    {"for", "a"},
    {"target", "n1"},
    {"placeholder", "ph"},
    {"is", "x-c"},
    {"sandbox", "allow-scripts"},
    {"valign", "middle"},
    {"align", "right"},
    {"d", "M0 0L50 50A10 10 0 1 0 5 5zC1 2 3 4 1e9 6"},
    {"viewBox", "0 0 100 100"},
    {"viewBox", "0 0 0 0"},
    {"xlink:href", "#a"},
    {"href", "#c"},
    {"href", "#f"},
    {"fill", "url(#a)"},
    {"clip-path", "url(#a)"},
    {"mask", "url(#c)"},
    {"filter", "url(#f)"},
    {"transform", "scale(0)"},
    {"transform", "rotate(45)"},
    {"points", "0,0 50,50 1e9,3"},
    {"r", "10"},
    {"x", "5"},
    {"patternUnits", "userSpaceOnUse"},
    {"marker-end", "url(#a)"},
    {"stdDeviation", "3"},
    {"baseFrequency", "0.1"},
    {"numOctaves", "1000000"},
    {"dur", "1s"},
    {"attributeName", "x"},
    {"from", "0"},
    {"to", "9"},
    {"repeatCount", "indefinite"}};
static const char* const words[] = {
    "text",
    "word word word",
    "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D",
    "\xE4\xBD\xA0\xE5\xA5\xBD\xE5\x90\x97",
    "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7",
    "a\xCC\x81\xCC\x81",
    "averyveryveryveryverylongword\xC2\xAD"
    "broken",
    "\n\n",
    "&nbsp;",
    "\xE2\x80\xAE"
    "rtl\xE2\x80\xAC",
    "  ",
    "1",
    "\t tab"};

/**
 * Append a random selector.
 * @param o (Buf*)
 * @return (void)
 */
static void selector(Buf* o) {
    static const char* const parts[] = {".a",
                                        ".b",
                                        ".c",
                                        "#a",
                                        "div",
                                        "span",
                                        "*",
                                        "td",
                                        "p",
                                        ":first-child",
                                        ":nth-child(2n+1 of .a)",
                                        ":has(.a)",
                                        ":has(> .b + span)",
                                        ":not(.a)",
                                        ":is(.b, #a)",
                                        "::before",
                                        "::after",
                                        "::first-line",
                                        "::first-letter",
                                        "::marker",
                                        ":hover",
                                        ":focus-within",
                                        "::selection",
                                        "::placeholder",
                                        ":empty",
                                        ":root",
                                        "x-a",
                                        "::slotted(*)",
                                        ":host",
                                        "::part(p)",
                                        "svg *",
                                        ":nth-last-of-type(2)",
                                        ":checked",
                                        ":dir(rtl)",
                                        ":target",
                                        "::backdrop",
                                        ":where(div) *"};
    static const char* const joins[] = {" ", " > ", " + ", " ~ ", ", ", ""};
    buf_puts(o, str_c(PICK(parts)));
    if (one_in(3)) {
        buf_puts(o, str_c(PICK(joins)));
        buf_puts(o, str_c(PICK(parts)));
    }
}

/**
 * Append a random style rule, at-rule or @keyframes.
 * @param o (Buf*)
 * @return (void)
 */
static void rule(Buf* o) {
    static const char* const wraps[] = {"@media (min-width: 100px)",
                                        "@container (min-width: 50px)",
                                        "@supports (display: grid)",
                                        "@layer l1",
                                        "@media (prefers-color-scheme: dark)",
                                        "@container a (height > 1px)",
                                        "@scope (.a) to (.b)",
                                        "@starting-style"};
    if (one_in(12)) {
        buf_puts(o, S("@keyframes k { from { "));
        declaration(o);
        buf_puts(o, S("} 50% { "));
        declaration(o);
        buf_puts(o, S("} to { "));
        declaration(o);
        buf_puts(o, S("} }"));
        return;
    }
    if (one_in(25)) {
        static const char* const at[] = {
            "@property --v { syntax: '<length>'; inherits: true; initial-value: 0px }",
            "@counter-style a { system: additive; additive-symbols: 1 'x' }",
            "@font-face { font-family: F; src: local(Helvetica) }",
            "@layer l2, l1;",
            "@import 'data:text/css,.a{float:left}';",
            "@namespace svg 'http://www.w3.org/2000/svg';"};
        buf_puts(o, str_c(PICK(at)));
        return;
    }
    bool wrap = one_in(6);
    if (wrap) {
        buf_puts(o, str_c(PICK(wraps)));
        buf_puts(o, S(" { "));
    }
    selector(o);
    buf_puts(o, S(" { "));
    for (u32 n = 1 + rnd(5); n--;)
        declaration(o);
    if (one_in(15)) {
        buf_puts(o, S("& "));
        selector(o);
        buf_puts(o, S(" { "));
        declaration(o);
        buf_puts(o, S("}"));
    }
    buf_puts(o, wrap ? S("} }") : S("}"));
}

/**
 * Append a start tag with random attributes and perhaps inline style.
 * @param o (Buf*)
 * @param tag (const char*)
 * @return (void)
 */
static void open_tag(Buf* o, const char* tag) {
    buf_printf(o, "<%s", tag);
    for (u32 n = rnd(4); n--;) {
        u32 i = rnd(ARRAY_LEN(attrs));
        buf_printf(o, " %s=\"%s\"", attrs[i][0], attrs[i][1]);
    }
    if (one_in(4)) {
        buf_puts(o, S(" style='"));
        Buf d = {0};
        declaration(&d);
        if (one_in(2))
            declaration(&d);
        for (size_t i = 0; i < d.n; i++)
            if (d.p[i] == '\'')
                d.p[i] = '"';
        buf_puts(o, buf_str(&d));
        buf_free(&d);
        buf_putc(o, '\'');
    }
    buf_putc(o, '>');
}

static const char prelude[] =
    "<script>{let depth = 0, objs = [window, document, navigator, history, location, performance, "
    "screen, getSelection()], total = 0;"
    "window.onerror = () => true; addEventListener('unhandledrejection', e => e.preventDefault());"
    "const gen = s => () => (s = Math.imul(s ^ s >>> 15, 0x2c1b3c6d) + 0x9e3779b9 | 0, (s ^ s >>> "
    "13) >>> 0);"
    "const all = () => document.querySelectorAll('*');"
    "window.e = i => { const l = all(); return l[i % l.length] || document.documentElement || "
    "document.createElement('div') };"
    "window.any = i => objs[i % objs.length];"
    "const keep = v => { if (v && (typeof v == 'object' || typeof v == 'function') && objs.length "
    "< 400) objs.push(v); return v };"
    "const evs = 'click focus blur scroll input change load DOMNodeRemoved slotchange toggle "
    "resize animationstart transitionend submit select mouseover keydown beforeinput message error "
    "close'.split(' ');"
    "const tagl = 'div span p table tr td ul li input select option textarea iframe img svg "
    "details dialog template slot x-a x-b x-c style button form canvas ruby video object fieldset "
    "legend button script'.split(' ');"
    "const strs = ['', 'a', 'x', '0', '-1', '1e9', 'none', 'block', 'flex', 'true', 'about:blank', "
    "'data:text/html,<b>x', '#a', 'afterbegin', 'beforeend', 'beforebegin', 'text', '<div "
    "id=a><p>x</p></div>', '<table><td>1', '\\ud800', 'open', 'http://www.w3.org/2000/svg', "
    "'width: 10px', 'click', '2d', '\\u05d0 b', 'smooth', 'div', '.a', '* + *', 'k', 'auto', "
    "'class', 'javascript:op(11)', 'a'.repeat(3000), 'character', 'word', 'forward', 'extend', "
    "'UTF-8', 'image/png'];"
    "const nums = [0, 1, 2, 3, -1, 5, 10, 100, 65535, 65536, 2147483647, -2147483648, 4294967295, "
    "1e10, NaN, Infinity, -Infinity, 0.5, 1e308, -0];"
    "const evil = r => ({valueOf() { op(r()); return r() % 9 }, toString() { op(r()); return "
    "strs[r() % strs.length] }, get length() { op(r()); return 3 }, get 0() { op(r()); return "
    "e(r()) }, get behavior() { op(r()); return 'auto' }, get childList() { return true }, get "
    "bubbles() { op(r()); return true }, get node() { return e(r()) }, get x() { op(r()); return 1 "
    "}});"
    "const val = r => { switch (r() % 14) { case 0: case 1: case 2: return e(r()); case 3: case 4: "
    "return strs[r() % strs.length]; case 5: case 6: return nums[r() % nums.length]; case 7: "
    "return any(r()); case 8: { const k = r(); return () => op(k) } case 9: return evil(r);"
    " case 10: return document.createElement(tagl[r() % tagl.length]); case 11: return [val(r), "
    "val(r)]; case 12: return {bubbles: true, childList: true, subtree: true, attributes: true, "
    "characterData: true, mode: 'open', composed: true, duration: 50, once: true, behavior: "
    "'smooth', cancelable: true}; default: return [null, undefined, true, false, {}, new "
    "Uint8Array(8), new ArrayBuffer(16), document.createTextNode('t'), "
    "document.createDocumentFragment(), document.createRange()][r() % 10] } };"
    "const never = "
    "/^(alert|confirm|prompt|print|constructor|debugger|onerror|onunhandledrejection)$/;"
    "const members = new Map, namesOf = o => { const p = Object.getPrototypeOf(o); if "
    "(members.has(p)) return members.get(p); const l = []; for (let q = o == window ? o : p; q && "
    "q != Object.prototype && q != Function.prototype; q = Object.getPrototypeOf(q)) for (const n "
    "of Reflect.ownKeys(q)) if (typeof n == 'string' && !never.test(n) && !/^on/.test(n) && !(o == "
    "window && /^(op|e|any|gc|objs)$|^[A-Z]/.test(n))) l.push(n); members.set(p, l); return l };"
    "const wild = (o, r) => { const l = namesOf(o); if (!l.length) return; const n = l[r() % "
    "l.length], v = o[n];"
    " if (typeof v == 'function') { const a = []; for (let i = r() % 4; i--;) a.push(val(r)); if "
    "(/^(assign|replace|reload|open|go|back|forward|close|write|writeln)$/.test(n) && r() % 12) "
    "return; if (/^(fill|repeat|pad|createImageData)/.test(n)) return; keep(v.apply(o, a)) } else "
    "{ keep(v); if (r() % 2) { if "
    "(/^(location|href|host|hostname|port|protocol|pathname|search|hash|domain)$/.test(n) && r() % "
    "12) return; o[n] = val(r) } } };"
    "const mk = r => { const t = tagl[r() % tagl.length], n = document.createElement(t); if (r() % "
    "2) n.className = 'abc'[r() % 3]; if (r() % 4 == 0) n.id = 'afc'[r() % 3]; if (r() % 2) "
    "n.append('t' + r() % 9, document.createElement(tagl[r() % tagl.length])); if (t == 'iframe' "
    "&& r() % 2) n.srcdoc = '<p>f<script>parent.op(' + r() % 1000 + ')<\\/script>'; if (t == "
    "'script') n.textContent = 'op(' + r() % 1000 + ')'; return n };"
    "window.op = k => { if (depth > 3 || ++total > 4000) return; depth++; const r = gen(k * 7919 + "
    "13); try { const a = e(r()), b = e(r()); switch (r() % 38) {"
    "case 0: case 1: a.appendChild(b); break; case 2: a.insertBefore(mk(r), a.childNodes[r() % 3] "
    "|| null); break; case 3: a == document.documentElement || a.remove(); break; case 4: "
    "a.replaceWith(b, mk(r)); break;"
    "case 5: a.innerHTML = strs[r() % strs.length]; break; case 6: a.className = ['a', 'b', 'c', "
    "'a b', ''][r() % 5]; break;"
    "case 7: a.style.cssText = ['display:none', 'display:contents', 'display:grid', "
    "'display:inline', 'position:absolute', 'float:left', 'display:table-cell', "
    "'columns:3;height:20px', 'overflow:scroll;height:9px', 'content-visibility:hidden', "
    "'display:flex', 'position:fixed;transform:scale(2)', 'display:block;contain:strict', ''][r() "
    "% 14]; break;"
    "case 8: { const k2 = r(); a.addEventListener(evs[r() % evs.length], () => op(k2), {capture: "
    "r() % 2 == 0, once: r() % 2 == 0}); break } case 9: a.dispatchEvent(new Event(evs[r() % "
    "evs.length], {bubbles: true, composed: true})); break;"
    "case 10: { const s = a.attachShadow({mode: 'open'}); s.innerHTML = "
    "'<style>:host{display:block}::slotted(*){float:left}</style><slot "
    "name=s></slot><slot></slot><b part=p>s</b>'; keep(s); break } case 11: a.focus(); break; case "
    "12: a.offsetWidth; a.getBoundingClientRect(); break; case 13: getComputedStyle(a, r() % 3 ? "
    "null : '::before').width; break;"
    "case 14: { const k2 = r(); setTimeout(() => op(k2), r() % 20); break } case 15: { const k2 = "
    "r(); requestAnimationFrame(() => op(k2)); break } case 16: { const k2 = r(); "
    "queueMicrotask(() => op(k2)); break }"
    "case 17: { const k2 = r(); const o = [MutationObserver, ResizeObserver, "
    "IntersectionObserver][r() % 3], n = keep(new o(() => op(k2))); n.observe(a, {childList: true, "
    "subtree: true, attributes: true}); break }"
    "case 18: { const g = keep(document.createRange()); g.setStart(a, r() % (a.childNodes.length + "
    "1)); g.setEnd(b, r() % (b.childNodes.length + 1)); if (r() % 2) { "
    "getSelection().removeAllRanges(); getSelection().addRange(g) } else if (r() % 2) "
    "g.surroundContents(mk(r)); else keep(g.extractContents()); break }"
    "case 19: a.animate([{opacity: 0, transform: 'scale(0)'}, {opacity: 1}], {duration: 30, "
    "iterations: 3}).onfinish = () => op(r()); break; case 20: (a.showModal || a.showPopover || "
    "a.click).call(a); break; case 21: a.click(); break;"
    "case 22: document.execCommand(['bold', 'insertHTML', 'delete', 'insertParagraph', 'undo', "
    "'selectAll', 'formatBlock'][r() % 7], false, 'p'); break; case 23: a.scrollTop = r() % 200; "
    "a.scrollIntoView(); break; case 24: a.toggleAttribute(['hidden', 'open', 'contenteditable', "
    "'disabled', 'popover', 'multiple', 'inert'][r() % 7]); break;"
    "case 25: { const f = document.querySelector('iframe'); if (f) { const d = f.contentDocument; "
    "if (d) { r() % 2 ? d.documentElement.appendChild(a) : "
    "a.appendChild(d.adoptNode(d.body.firstChild || d.createElement('p'))) } keep(f.contentWindow) "
    "} break }"
    "case 26: { const s = document.styleSheets[r() % 3]; if (s) { if (r() % 2) s.deleteRule(0); "
    "else s.insertRule('.a { display: ' + ['flex', 'none', 'table'][r() % 3] + ' }', 0) } break } "
    "case 27: a.moveBefore && a.moveBefore(b, a.firstChild); break; case 28: a.normalize(); if "
    "(a.firstChild && a.firstChild.splitText) a.firstChild.splitText(1); break;"
    "case 29: a.before(...b.childNodes); break; case 30: a.type = ['text', 'checkbox', 'file', "
    "'range', 'button', 'color', 'module'][r() % 7]; break;"
    "case 31: case 32: { const c = ctors[r() % ctors.length], o = window[c]; if (r() % 4 == 0) { "
    "wild(o, r); break } const l = []; for (let i = r() % 4; i--;) l.push(val(r)); keep(new "
    "o(...l)); break }"
    "case 33: { const c = document.createElement('canvas'); c.width = nums[r() % 9]; "
    "keep(c.getContext(['2d', '2d', 'bitmaprenderer', 'webgl'][r() % 4])); if (r() % 2) "
    "a.append(c); break }"
    "case 34: { const f = document.createElement('iframe'); if (r() % 2) f.srcdoc = '<p "
    "id=a>f<b>g</b><script>parent.op(' + r() % 1000 + ')<\\/script>'; a.append(f); const w = "
    "f.contentWindow; if (w) { keep(w.document.body); keep(w.getSelection()); keep(w); "
    "keep(w.document); keep(w.history) } if (r() % 2) f.remove(); break }"
    "default: wild(r() % 3 ? a : any(r()), r) } } catch (x) {} depth-- };"
    "const ctors = Object.getOwnPropertyNames(window).filter(n => /^[A-Z]/.test(n) && typeof "
    "window[n] == 'function' && !/^(Shared)?Worker$/.test(n));"
    "const ce = (n, base, opt) => { try { customElements.define(n, class extends base { static "
    "observedAttributes = ['class', 'id', 'style', 'hidden']; constructor() { super(); keep(this) "
    "} connectedCallback() { op(total + 101) } disconnectedCallback() { op(total + 202) } "
    "attributeChangedCallback() { op(total + 303) } adoptedCallback() { op(total + 404) } "
    "connectedMoveCallback() { op(total + 1) } }, opt) } catch (x) {} };"
    "window.ce = () => { ce('x-a', HTMLElement); ce('x-c', HTMLDivElement, {extends: 'div'}) }; "
    "}</script>";

/**
 * Append a unit with a copy of the text in b, and empty b.
 * @param d (Doc*)
 * @param k (UnitKind)
 * @param b (Buf*)
 * @return (void)
 */
static void add(Doc* d, UnitKind k, Buf* b) {
    char* z = str_dupz(buf_str(b));
    vec_push(&d->u, (Unit){k, str_n(z, b->n)});
    b->n = 0;
}

/**
 * Make the random page of a seed; the same seed gives the same page.
 * @param d (Doc*)
 * @param seed (u64)
 * @return (void)
 */
static void make(Doc* d, u64 seed) {
    rs = seed * 0x9E3779B97F4A7C15ull | 1;
    for (int i = 0; i < 8; i++)
        rnd(1);
    Buf b     = {0};
    d->quirks = one_in(4);
    for (u32 n = rnd(14); n--;) {
        rule(&b);
        add(d, U_CSS, &b);
    }
    const char* stack[24];
    u32 sp     = 0;
    bool svg   = false;
    u32 svg_at = 0;
    for (u32 n = 4 + rnd(40); n--;) {
        u32 k = rnd(10);
        if (k < 6 && sp < 24) {
            const char* t = svg ? PICK(svgs) : PICK(tags);
            open_tag(&b, t);
            add(d, U_HTML, &b);
            stack[sp++] = t;
            if (!strcmp(t, "svg") && !svg) {
                svg    = true;
                svg_at = sp;
            }
        } else if (k < 8) {
            buf_puts(&b, str_c(PICK(words)));
            add(d, U_HTML, &b);
        } else if (sp) {
            sp--;
            buf_printf(&b, "</%s>", stack[sp]);
            add(d, U_HTML, &b);
            if (svg && sp < svg_at)
                svg = false;
        }
    }
    while (sp) {
        sp--;
        buf_printf(&b, "</%s>", stack[sp]);
        add(d, U_HTML, &b);
    }
    if (one_in(2)) {
        buf_puts(&b, S("ce()"));
        add(d, U_JS, &b);
    }
    for (u32 n = rnd(40); n--;) {
        buf_printf(&b, mixed && !one_in(3) ? "mx(%u)" : "op(%u)", rnd(1000000));
        add(d, U_JS, &b);
    }
    buf_free(&b);
}

static Str mix_text(void);

/**
 * Append the page as HTML, without the units marked in drop when that is not NULL.
 * @param d (const Doc*)
 * @param drop (const bool*)
 * @param o (Buf*)
 * @return (void)
 */
static void page_text(const Doc* d, const bool* drop, Buf* o) {
    if (!d->quirks)
        buf_puts(o, S("<!DOCTYPE html>\n"));
    bool js = false;
    for (size_t i = 0; i < d->u.n; i++)
        js |= d->u.p[i].kind == U_JS && !(drop && drop[i]);
    if (js) {
        buf_puts(o, str_c(prelude));
        if (mixed)
            buf_puts(o, mix_text());
        buf_putc(o, '\n');
    }
    static const char *const from[] = {"<style>\n", "", "<script>\n"}, *const to[] = {
                                                                           "</style>\n", "",
                                                                           "</script>\n"};
    for (int k = 0; k < U_KINDS; k++) {
        bool any = false;
        for (size_t i = 0; i < d->u.n; i++)
            if ((int)d->u.p[i].kind == k && !(drop && drop[i])) {
                if (!any)
                    buf_puts(o, str_c(from[k]));
                any = true;
                buf_puts(o, d->u.p[i].s);
                buf_putc(o, '\n');
            }
        if (any)
            buf_puts(o, str_c(to[k]));
    }
}

static f64 limit_s = 20;
static const char* out_dir;

/**
 * Refuse to open a tab, as page host.
 * @param ud (void*)
 * @param url (Str)
 * @param target (Str)
 * @param fg (bool)
 * @return (Page*)
 */
static Page* no_tab(void* ud, Str url, Str target, bool fg) {
    UNUSED(ud);
    UNUSED(url);
    UNUSED(target);
    UNUSED(fg);
    return NULL;
}

static bool verbose;

/**
 * Print a console message to stderr with --verbose.
 * @param ud (void*)
 * @param level (int)
 * @param text (Str)
 * @param file (Str)
 * @param line (int)
 * @return (void)
 */
static void h_console(void* ud, int level, Str text, Str file, int line) {
    UNUSED(ud);
    UNUSED(file);
    if (verbose)
        fprintf(stderr, "console %d: " STR_FMT " (%d)\n", level, STR_ARG(text), line);
}

/**
 * MediaFrame.release of a picture of a moving part.
 * @param f (MediaFrame*)
 * @return (void)
 */
static void part_release(MediaFrame* f) {
    surface_free(f->s);
    free(f);
}

/**
 * PartHost.make: there is not always room for one.
 * @param w (int)
 * @param h (int)
 * @return (MediaFrame*)
 */
static MediaFrame* part_make(int w, int h) {
    Surface* s = one_in(20) ? NULL : surface_new(w, h);
    if (!s)
        return NULL;
    MediaFrame* f = xcalloc(1, sizeof *f);
    *f            = (MediaFrame){.refs = 1, .s = s, .w = w, .h = h, .release = part_release};
    return f;
}

/**
 * PartHost.done.
 * @param f (MediaFrame*)
 * @return (void)
 */
static void part_done(MediaFrame* f) {}

static const PartHost part_host = {.make = part_make, .done = part_done};

/**
 * Show some frames as a window does that has layers for what moves, while a script moves things
 * and scrolls.
 * @param p (Page*)
 * @return (void)
 */
static void show_moving(Page* p) {
    static const char* const how[] = {"translate(%dpx,3px)", "rotate(%ddeg)", "scale(%d)",
                                      "translate(-%de7px,0)", "scale(.%d,2) skew(20deg)"};

    enum { W = 800, H = 600 };

    Surface* s[2]      = {surface_new(W, H), surface_new(W, H)};
    CanvasSum shown[2] = {0};
    int cur = 0, which = (int)rnd(40), n;
    const char* const move = PICK(how);
    for (int i = 0; i < 6; i++) {
        Buf js = {0}, out = {0};
        buf_printf(&js,
                   "for (let k = 0; k < 4; k++) document.querySelectorAll('*')[%d + 3 * k]"
                   "?.style.setProperty('transform', '",
                   which);
        buf_printf(&js, move, i + 1);
        buf_printf(&js, "', 'important'); scrollBy(0, %d)", one_in(3) ? 40 : 0);
        page_eval(p, buf_str(&js), &out);
        buf_free(&js);
        buf_free(&out);
        page_update_rendering(p);
        const CanvasSum* now = page_sum(p, W, H);
        if (!now || !canvas_sum_eq(&shown[cur], now)) {
            cur = !cur;
            if (!page_paint_moved(p, s[cur], &shown[cur], s[!cur], &shown[!cur]))
                page_paint_over(p, s[cur], &shown[cur]);
        }
        const PagePart* v = page_parts(p, &n);
        for (int k = 0; k < n; k++)
            if (!v[k].f->s->frozen || v[k].f->refs < 1)
                abort();
        if (one_in(8))
            page_show(p, one_in(2));
    }
    page_show(p, true);
    for (int i = 0; i < 2; i++) {
        surface_free(s[i]);
        canvas_sum_free(&shown[i]);
    }
}

/**
 * Load a page and act on it: layout, paint, input, collections, zoom, history, leaving.
 * @param html (Str)
 * @param seed (u32)
 * @return (void)
 */
static void visit(Str html, u32 seed) {
    static const int stress[]       = {0, 0, 0, 0, 5000, 300};
    static const char* const cmds[] = {
        "moveRight",      "moveDown",      "moveToEndOfDocumentAndModifySelection",
        "deleteBackward", "insertNewline", "insertTab",
        "undo",           "selectAll",     "cut",
        "paste",          "bold",          "moveWordRightAndModifySelection",
        "scrollPageDown"};
    rs = seed * 77777ull + 5;
    rnd(1);
    char n[16];
    snprintf(n, sizeof n, "%d", PICK(stress));
    if (!getenv("JS_GC_STRESS"))
        setenv("JS_GC_STRESS", n, 1);
    Browser* b = browser_new(&(BrowserConfig){.get_only = true});
    browser_parts(b, &part_host);
    Page* p    = page_new(b, &(PageHost){.open = no_tab, .console = h_console}, 800, 600, 1);
    Surface* s = surface_new(800, 600);
    page_load_html(p, html, S("http://127.0.0.1:9/dir/page.html"));
    page_focus(p, true);
    for (int i = 0; i < 4; i++) {
        page_step(p, 5);
        if (page_needs_paint(p))
            page_paint(p, s);
    }
    js_gc(browser_runtime(b));
    page_run(p, 400);
    page_paint(p, s);
    show_moving(p);
    for (int i = 0; i < 12; i++) {
        MouseInfo m = {
            .x = (f32)rnd(800), .y = (f32)rnd(rnd(2) ? 600 : 120), .detail = 1 + (int)rnd(2)};
        switch (rnd(6)) {
        case 0:
            page_mouse_move(p, &m);
            break;
        case 1:
        case 2:
            page_mouse_move(p, &m);
            page_mouse_button(p, &m, true);
            if (one_in(3)) {
                page_paint(p, s);
                m.x += 30;
                page_mouse_move(p, &m);
            }
            page_mouse_button(p, &m, false);
            break;
        case 3:
            m.wheel_y = 90;
            page_wheel(p, &m);
            break;
        case 4:
            page_edit_command(p, PICK(cmds));
            break;
        case 5:
            page_key(p, &(KeyInfo){.key = S("x"), .code = S("KeyX"), .keycode = 88}, true);
            page_insert_text(p, S("x"), one_in(4));
            break;
        }
        page_step(p, 5);
        if (one_in(3))
            js_gc(browser_runtime(b));
    }
    page_resize(p, 200 + (int)rnd(400), 300, 1);
    page_run(p, 60);
    page_paint(p, s);
    if (one_in(3)) {
        page_set_zoom(p, one_in(2) ? 3 : 0.3f);
        page_set_dark(p, true);
        page_run(p, 60);
        page_paint(p, s);
    }
    int idx;
    if (one_in(3)) {
        page_find(p, S("t"), true, false, &idx);
        page_paint(p, s);
        page_find_clear(p);
    }
    if (one_in(4)) {
        page_load_html(p, S("<p>next"), S("http://127.0.0.1:9/next.html"));
        page_run(p, 60);
        page_go(p, -1);
        page_run(p, 60);
        page_paint(p, s);
    }
    js_gc(browser_runtime(b));
    page_free(p);
    surface_free(s);
    browser_free(b);
}

#include "pagefuzz_mix.h"

typedef struct Job {
    pid_t pid;
    f64 t;
    u32 seed;
    char log[256];
} Job;

/**
 * Fork a process that visits the page, with its stderr in the job's log file.
 * @param j (Job*)
 * @param html (Str)
 * @param seed (u32)
 * @return (void)
 */
static void start(Job* j, Str html, u32 seed) {
    static int serial;
    snprintf(j->log, sizeof j->log, "%s/run.%d.%d", out_dir, (int)getpid(), serial++);
    j->seed = seed;
    j->t    = now_ms();
    fflush(stdout);
    fflush(stderr);
    j->pid = fork();
    if (j->pid)
        return;
    if (!verbose && !freopen(j->log, "w", stderr))
        _exit(4);
    signal(SIGALRM, SIG_DFL);
    alarm((unsigned)limit_s);
    (mixed ? visit_mix : visit)(html, seed);
    _exit(0);
}

/**
 * Name a death: the kind of error and the first places in this program. Empty when the
 * page did no harm.
 * @param j (const Job*)
 * @param st (int)
 * @param key (Buf*)
 * @param report (Buf*)
 * @return (void)
 */
static void verdict(const Job* j, int st, Buf* key, Buf* report) {
    Buf l = {0};
    file_read(j->log, &l);
    unlink(j->log);
    shrink_key(buf_str(&l), st, S("pagefuzz"), key);
    if (!key->n) {
        buf_free(&l);
        return;
    }
    if (report) {
        report->n = 0;
        buf_puts(report, buf_str(&l));
    }
    buf_free(&l);
}

/**
 * Tell whether a page dies with the same verdict when it is run again.
 * @param html (Str)
 * @param seed (u32)
 * @param key (Str)
 * @return (bool)
 */
static bool same_death(Str html, u32 seed, Str key) {
    Job j;
    start(&j, html, seed);
    int st;
    while (waitpid(j.pid, &st, 0) < 0 && errno == EINTR) {
    }
    Buf k = {0};
    verdict(&j, st, &k, NULL);
    bool same = str_eq(buf_str(&k), key);
    buf_free(&k);
    return same;
}

typedef struct Smaller {
    const Doc* d;
    u32 seed;
    Str key;
    bool* drop;
    Buf* out;
} Smaller;

/**
 * Tell whether a page still dies at the same place without the units that are dropped.
 * @param ud (void*) Smaller
 * @return (bool)
 */
static bool still_dies(void* ud) {
    Smaller* s = ud;
    s->out->n  = 0;
    page_text(s->d, s->drop, s->out);
    return same_death(buf_str(s->out), s->seed, s->key);
}

/**
 * Remove units while the page dies at the same place.
 * @param d (const Doc*)
 * @param seed (u32)
 * @param key (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void minimise(const Doc* d, u32 seed, Str key, Buf* out) {
    Smaller s = {d, seed, key, xcalloc(d->u.n + 1, 1), out};
    shrink_units(s.drop, d->u.n, still_dies, &s, now_ms() + 90000);
    out->n = 0;
    page_text(d, s.drop, out);
    free(s.drop);
}

/**
 * Cut a file written by this program up at its lines again. The prelude is one line and is put
 * back when a statement needs it.
 * @param s (Str)
 * @param d (Doc*)
 * @return (void)
 */
static void read_doc(Str s, Doc* d) {
    UnitKind k = U_HTML;
    d->quirks  = true;
    for (size_t i = 0; i < s.n;) {
        const char* e = memchr(s.p + i, '\n', s.n - i);
        Str line      = str_n(s.p + i, e ? (size_t)(e - s.p) - i : s.n - i);
        i += line.n + 1;
        if (str_starts(line, S("<!DOCTYPE")))
            d->quirks = false;
        else if (str_starts(line, S("<script>{let depth")) || !line.n)
            continue;
        else if (str_eq(line, S("<style>")))
            k = U_CSS;
        else if (str_eq(line, S("<script>")))
            k = U_JS;
        else if ((k == U_CSS && str_eq(line, S("</style>"))) ||
                 (k == U_JS && str_eq(line, S("</script>"))))
            k = U_HTML;
        else {
            Buf b = {0};
            buf_puts(&b, line);
            add(d, k, &b);
            buf_free(&b);
        }
    }
}

/**
 * Free a page.
 * @param d (Doc*)
 * @return (void)
 */
static void doc_drop(Doc* d) {
    for (size_t i = 0; i < d->u.n; i++)
        free((char*)d->u.p[i].s.p);
    vec_free(&d->u);
}

typedef struct Cli {
    u32 seed;
    f64 secs;
    int jobs;
    bool shrink, print, min_files;
    VEC(const char*) files;
} Cli;

/**
 * Read the command line; false for an option that does not exist, with a message on stderr.
 * @param c (Cli*)
 * @param argc (int)
 * @param argv (char**)
 * @return (bool)
 */
static bool parse_args(Cli* c, int argc, char** argv) {
    for (int i = 1; i < argc; i++) {
        const char* a = argv[i];
        if (!strncmp(a, "--seed=", 7))
            c->seed = (u32)strtoul(a + 7, NULL, 10);
        else if (!strncmp(a, "--time=", 7))
            c->secs = atof(a + 7);
        else if (!strncmp(a, "--limit=", 8))
            limit_s = MAX(atof(a + 8), 1);
        else if (!strncmp(a, "--out=", 6))
            out_dir = a + 6;
        else if (!strncmp(a, "-j", 2))
            c->jobs = CLAMP(atoi(a + 2), 1, 8);
        else if (!strcmp(a, "--no-min"))
            c->shrink = false;
        else if (!strcmp(a, "--min"))
            c->min_files = true;
        else if (!strcmp(a, "--mix"))
            mixed = true;
        else if (!strcmp(a, "--print"))
            c->print = true;
        else if (!strcmp(a, "--verbose"))
            verbose = true;
        else if (a[0] == '-') {
            fprintf(stderr, "pagefuzz: unknown option %s; see the top of tools/pagefuzz.c\n", a);
            return false;
        } else
            vec_push(&c->files, a);
    }
    return true;
}

/**
 * Cut down the page f that dies with key and write the rest to stdout and to min-SEED.html.
 * @param f (Str)
 * @param seed (u32)
 * @param key (Str)
 * @return (void)
 */
static void cut_file(Str f, u32 seed, Str key) {
    Doc d = {0};
    Buf o = {0};
    read_doc(f, &d);
    minimise(&d, seed, key, &o);
    printf("---- cut down:\n%.*s", (int)o.n, o.p);
    char path[512];
    snprintf(path, sizeof path, "%s/min-%u.html", out_dir, seed);
    file_write(path, buf_str(&o));
    buf_free(&o);
    doc_drop(&d);
}

/**
 * Visit the files of the command line one by one and report those that die; the exit code.
 * @param c (const Cli*)
 * @return (int)
 */
static int run_files(const Cli* c) {
    int bad = 0;
    for (size_t i = 0; i < c->files.n; i++) {
        const char* path = c->files.p[i];
        Buf f = {0}, key = {0}, rep = {0};
        if (!file_read(path, &f)) {
            fprintf(stderr, "pagefuzz: cannot read %s\n", path);
            return 2;
        }
        const char* dash = strrchr(path, '-');
        u32 s            = dash && ch_digit(dash[1]) ? (u32)strtoul(dash + 1, NULL, 10) : c->seed;
        Job j;
        start(&j, buf_str(&f), s);
        int st;
        while (waitpid(j.pid, &st, 0) < 0 && errno == EINTR) {
        }
        verdict(&j, st, &key, &rep);
        if (key.n) {
            bad++;
            printf("%s: " STR_FMT "\n%.*s\n", path, STR_ARG(buf_str(&key)), (int)MIN(rep.n, 6000),
                   rep.p);
            if (c->min_files)
                cut_file(buf_str(&f), s, buf_str(&key));
        }
        buf_free(&f);
        buf_free(&key);
        buf_free(&rep);
    }
    printf("%zu pages, %d died\n", c->files.n, bad);
    return bad ? 1 : 0;
}

/**
 * Write the report and the page, cut down on request, of the first death in one place.
 * @param seed (u32)
 * @param key (Str)
 * @param report (Str)
 * @param shrink (bool)
 * @return (void)
 */
static void save_case(u32 seed, Str key, Str report, bool shrink) {
    Doc d = {0};
    Buf o = {0};
    make(&d, seed);
    char path[512];
    snprintf(path, sizeof path, "%s/log.%u", out_dir, seed);
    file_write(path, report);
    if (shrink)
        minimise(&d, seed, key, &o);
    else
        page_text(&d, NULL, &o);
    snprintf(path, sizeof path, "%s/case-%u.html", out_dir, seed);
    file_write(path, buf_str(&o));
    printf("seed %u: " STR_FMT " -> %s\n", seed, STR_ARG(key), path);
    fflush(stdout);
    buf_free(&o);
    doc_drop(&d);
}

/**
 * Judge a finished visit and count its death in seen, by place; false when it went well.
 * @param j (const Job*)
 * @param st (int)
 * @param seen (Map*)
 * @param shrink (bool)
 * @return (bool)
 */
static bool finish(const Job* j, int st, Map* seen, bool shrink) {
    Buf key = {0}, rep = {0};
    verdict(j, st, &key, &rep);
    bool died = key.n;
    if (died) {
        uintptr_t n = (uintptr_t)map_get(seen, buf_str(&key)) + 1;
        map_set(seen, buf_str(&key), (void*)n);
        if (n == 1)
            save_case(j->seed, buf_str(&key), buf_str(&rep), shrink);
    }
    buf_free(&key);
    buf_free(&rep);
    return died;
}

/**
 * Visit random pages until the time is over, then list the places of the deaths; the exit code.
 * @param c (const Cli*)
 * @return (int)
 */
static int run_random(const Cli* c) {
    Job job[8]  = {0};
    int running = 0;
    u32 seed = c->seed, ran = 0, died = 0;
    Map seen = {0};
    for (f64 end = now_ms() + c->secs * 1000;;) {
        while (running < c->jobs && now_ms() < end) {
            int k = 0;
            while (job[k].pid)
                k++;
            Doc d = {0};
            Buf o = {0};
            make(&d, seed);
            page_text(&d, NULL, &o);
            start(&job[k], buf_str(&o), seed++);
            running++;
            ran++;
            buf_free(&o);
            doc_drop(&d);
        }
        if (!running)
            break;
        int st;
        pid_t pid = waitpid(-1, &st, 0);
        for (int k = 0; k < c->jobs; k++)
            if (pid > 0 && job[k].pid == pid) {
                Job j      = job[k];
                job[k].pid = 0;
                running--;
                died += finish(&j, st, &seen, c->shrink);
            }
    }
    printf("%u pages, %u died in %zu places; next seed %u\n", ran, died, seen.n, seed);
    for (size_t i = 0; i < seen.cap; i++)
        if (seen.ents[i].used)
            printf("%6zu x " STR_FMT "\n", (size_t)(uintptr_t)seen.ents[i].val,
                   STR_ARG(seen.ents[i].key));
    return died ? 1 : 0;
}

/**
 * Run random pages, or the given files, and report and cut down those that crash or hang.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    Cli c   = {.seed = 1, .secs = 60, .jobs = 2, .shrink = true};
    out_dir = "build/pagefuzz";
    if (!parse_args(&c, argc, argv))
        return 2;
    mkdir(out_dir, 0755);
    setrlimit(RLIMIT_CORE, &(struct rlimit){0, 0});
    signal(SIGPIPE, SIG_IGN);
    if (c.print) {
        Doc d = {0};
        Buf o = {0};
        make(&d, c.seed);
        page_text(&d, NULL, &o);
        fwrite(o.p, 1, o.n, stdout);
        return 0;
    }
    return c.files.n ? run_files(&c) : run_random(&c);
}
