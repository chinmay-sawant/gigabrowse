#include "engine.h"

/**
 * Call fn for all declarations that match an element, the weakest first.
 * @param se (StyleEngine*)
 * @param e (Element*)
 * @param pseudo (int) PSEUDO_, or -1 for the element itself
 * @param fn (void (*)(void* ud, const Decls* d, Origin o, bool inline_)) inline_: they are its
 * style attribute
 * @param ud (void*)
 * @return (void)
 */
void style_matches(StyleEngine* se, Element* e, int pseudo,
                   void (*fn)(void* ud, const Decls* d, Origin o, bool inline_), void* ud) {
    style_of(se, e);
    engine_match(se, e, pseudo < 0 ? SPE_NONE : (u8)(pseudo + SPE_BEFORE), false, NULL);
    VEC(Match) list = {0};
    for (size_t i = 0; i < se->m.n; i++)
        vec_push(&list, se->m.p[i]);
    for (size_t i = 0; i < list.n; i++) {
        const Match* m = &list.p[i];
        int level      = (int)(m->k1 >> 55 & 3);
        if (level == LV_HINTS)
            continue;
        fn(ud, m->d,
           level == LV_AUTHOR ? ORIGIN_AUTHOR
           : level == LV_USER ? ORIGIN_USER
                              : ORIGIN_UA,
           m->k1 >> 46 & 1);
    }
    vec_free(&list);
}

/**
 * Return the rule that a block of declarations belongs to.
 * @param d (const Decls*)
 * @return (Rule*) NULL for a style attribute
 */
Rule* decls_rule(const Decls* d) { return d->rule; }

/**
 * Return a number that is another one after every change of a sheet.
 * @param s (const Sheet*)
 * @return (u32)
 */
u32 sheet_version(const Sheet* s) { return s->version; }

/**
 * Return the text that a sheet was parsed from last.
 * @param s (const Sheet*)
 * @return (Str) empty for one of C tables
 */
Str sheet_source(const Sheet* s) { return s->source; }

/**
 * Return the selector of a style rule where it is written.
 * @param r (const Rule*)
 * @return (Str) in sheet_source, unless a script or a tool added the rule later
 */
Str rule_source(const Rule* r) { return r->prelude; }

/**
 * Append a rule and those in it, one in each line.
 * @param r (Rule*)
 * @param depth (int)
 * @param out (Buf*)
 * @param block (void (*)(void* ud, Decls* d, Buf* out)) appends the declarations
 * @param ud (void*)
 * @return (void)
 */
static void print_rule(Rule* r, int depth, Buf* out, void (*block)(void* ud, Decls* d, Buf* out),
                       void* ud) {
    const bool own = r->type == RULE_STYLE, bare = r->type == RULE_NESTED_DECLS;
    const bool group = r->kids.n && r->type != RULE_KEYFRAMES && r->type != RULE_PAGE;
    for (int i = 0; i < depth; i++)
        buf_puts(out, S("  "));
    if (!own && !bare && !group) {
        rule_text(r, out);
        buf_putc(out, '\n');
        return;
    }
    if (own)
        rule_prelude(r, out);
    else if (!bare)
        rule_head(r, out);
    if (!bare)
        buf_puts(out, S(" { "));
    if (own || bare)
        block(ud, r->decls, out);
    if (r->kids.n) {
        buf_putc(out, '\n');
        for (size_t i = 0; i < r->kids.n; i++)
            print_rule(r->kids.p[i], depth + 1, out, block, ud);
        for (int i = 0; i < depth; i++)
            buf_puts(out, S("  "));
    }
    buf_puts(out, bare ? S("\n") : r->kids.n ? S("}\n") : S(" }\n"));
}

/**
 * Append the text of a sheet as it was understood, each rule on a line of its own.
 * @param s (Sheet*)
 * @param out (Buf*)
 * @param block (void (*)(void* ud, Decls* d, Buf* out)) appends the declarations of a style rule
 * @param ud (void*)
 * @return (void)
 */
void sheet_print(Sheet* s, Buf* out, void (*block)(void* ud, Decls* d, Buf* out), void* ud) {
    for (int i = 0; i < sheet_nrules(s); i++)
        print_rule(sheet_rule(s, i), 0, out, block, ud);
}
