#include "dev.h"
#include <stdio.h>
#include <stdlib.h>

enum { SHEETS_MAX = 400, EDITS_MAX = 100 };

static VEC(DevSheet*) sheets;
static int made;

/**
 * Return where a comment ends that begins at a place.
 * @param s (Str)
 * @param at (size_t)
 * @return (size_t) at itself: there is no comment, or it has no end
 */
static size_t after_comment(Str s, size_t at) {
    if (at + 1 >= s.n || s.p[at] != '/' || s.p[at + 1] != '*')
        return at;
    const ptrdiff_t end = str_find(str_sub(s, at + 2, s.n), S("*/"));
    return end < 0 ? at : at + 2 + (size_t)end + 2;
}

/**
 * Return where a declaration ends, and where its colon is.
 * @param s (Str) begins with it
 * @param colon (ptrdiff_t*) -1: it has none
 * @return (size_t) of its semicolon, or of the end
 */
static size_t decl_end(Str s, ptrdiff_t* colon) {
    size_t end = 0;
    char quote = 0;
    int depth  = 0;
    *colon     = -1;
    for (; end < s.n && (quote || depth || s.p[end] != ';'); end++) {
        const char c = s.p[end];
        if (!quote && after_comment(s, end) > end)
            end = after_comment(s, end) - 1;
        else if (quote && c == '\\' && end + 1 < s.n)
            end++;
        else if (quote)
            quote = c == quote ? 0 : quote;
        else if (c == '"' || c == '\'')
            quote = c;
        else if (c == '(' || c == '{' || c == '[')
            depth++;
        else if ((c == ')' || c == '}' || c == ']') && depth)
            depth--;
        else if (c == ':' && *colon < 0)
            *colon = (ptrdiff_t)end;
    }
    return end;
}

/**
 * Take the next declaration from a text like "color: red; margin: 0px". One in a comment is one
 * that a tool has switched off.
 * @param text (Str*) what is left of it
 * @param out (DevDecl*)
 * @return (bool) false at the end
 */
bool dev_decl(Str* text, DevDecl* out) {
    while (text->n) {
        Str s            = str_trim(*text), one;
        const size_t off = after_comment(s, 0);
        ptrdiff_t colon;
        size_t end = off;
        if (off) {
            one = str_trim(str_sub(s, 2, off - 2));
            if (str_ends(one, S(";")))
                one = str_sub(one, 0, one.n - 1);
        } else {
            end = decl_end(s, &colon);
            one = str_trim(str_sub(s, 0, end));
            end += end < s.n;
        }
        *text = str_sub(s, end, s.n);
        if (decl_end(one, &colon) != one.n || colon <= 0)
            continue;
        *out = (DevDecl){.name  = str_trim(str_sub(one, 0, (size_t)colon)),
                         .value = str_trim(str_sub(one, (size_t)colon + 1, one.n)),
                         .all   = str_sub(s, 0, end),
                         .off   = off > 0};
        return true;
    }
    return false;
}

typedef struct Found {
    Sheet* p[SHEETS_MAX];
    int n;
} Found;

/**
 * Add a sheet and those that it imports.
 * @param f (Found*)
 * @param s (Sheet*)
 * @param depth (int)
 * @return (void)
 */
static void find(Found* f, Sheet* s, int depth) {
    if (f->n >= SHEETS_MAX)
        return;
    f->p[f->n++] = s;
    for (int i = 0; depth < 8 && i < sheet_nrules(s); i++) {
        Rule* r = sheet_rule(s, i);
        if (rule_type(r) == RULE_IMPORT && rule_import(r))
            find(f, rule_import(r), depth + 1);
        else if (rule_type(r) != RULE_IMPORT && rule_type(r) != RULE_LAYER_STATEMENT)
            break;
    }
}

/**
 * Add the sheets of a document or a shadow tree.
 * @param f (Found*)
 * @param p (Page*)
 * @param scope (Node*)
 * @return (void)
 */
static void find_in(Found* f, Page* p, Node* scope) {
    Sheet* s[SHEETS_MAX];
    int n = MIN(page_sheets(p, scope, s, SHEETS_MAX), SHEETS_MAX);
    for (int i = 0; i < n; i++)
        find(f, s[i], 0);
    n = MIN(page_adopted_sheets(p, scope, s, SHEETS_MAX), SHEETS_MAX);
    for (int i = 0; i < n; i++)
        find(f, s[i], 0);
}

/**
 * Forget a sheet.
 * @param i (size_t)
 * @param say (bool) tell tools
 * @return (void)
 */
static void drop(size_t i, bool say) {
    DevSheet* s = sheets.p[i];
    vec_remove(&sheets, i);
    if (say) {
        Buf b = {0};
        dev_put(&b, "{'styleSheetId':'%d'}", s->id);
        dev_emit(s->tab, DEV_CSS, "CSS.styleSheetRemoved", buf_str(&b));
        buf_free(&b);
    }
    for (size_t k = 0; k < s->typed.n; k++) {
        free(s->typed.p[k].text);
        free(s->typed.p[k].meant);
    }
    vec_free(&s->typed);
    vec_free(&s->blocks);
    vec_free(&s->lines);
    buf_free(&s->text);
    sheet_unref(s->s);
    free(s);
    if (!sheets.n)
        vec_free(&sheets);
}

/**
 * Append the event that tells of a sheet.
 * @param p (Page*) whose it is
 * @param s (const DevSheet*)
 * @param out (Buf*)
 * @return (void)
 */
static void put_added(Page* p, const DevSheet* s, Buf* out) {
    Sheet* top = s->s;
    while (sheet_owner_rule(top))
        top = rule_sheet(sheet_owner_rule(top));
    Element* owner = page_sheet_owner(p, top);
    Buf frame = {0}, url = {0};
    dev_frame_id(p, &frame);
    dev_url(p, &url);
    const Str href    = owner && top == s->s ? el_get(owner, A_href) : S("");
    const bool linked = top != s->s || href.n;
    Arena a           = {0};
    Str full          = href.n        ? url_resolve(&a, buf_str(&url), href)
                        : top != s->s ? sheet_href(s->s)
                                      : buf_str(&url);
    dev_put(out,
            "{'header':{'styleSheetId':'%d','frameId':%s,'sourceURL':%s,'origin':%z,'title':'',"
            "'disabled':%b,'isInline':%b,'isMutable':true,'isConstructed':%b,'startLine':0,"
            "'startColumn':0,'length':0,'endLine':0,'endColumn':0",
            s->id, buf_str(&frame), full.p ? full : S(""), s->ours ? "inspector" : "regular",
            sheet_disabled(s->s), !linked, !owner && !s->ours);
    if (owner)
        dev_put(out, ",'ownerNode':%d", dev_node_id(&owner->n));
    buf_puts(out, S("}}"));
    arena_free(&a);
    buf_free(&frame);
    buf_free(&url);
}

/**
 * Compare what is known of the sheets of a page with those it has, and tell tools of the others.
 * @param p (Page*)
 * @return (void)
 */
void dev_sheets_look(Page* p) {
    Document* d        = page_document(p);
    const DevDoc* here = d ? dev_doc(p) : NULL;
    if (!here)
        return;
    const DevDoc doc = *here;
    Found* f         = xcalloc(1, sizeof *f);
    find_in(f, p, &d->n);
    for (Node* n = &d->n; n && f->n < SHEETS_MAX; n = node_next(n, &d->n))
        if (is_el(n) && ((Element*)n)->shadow)
            find_in(f, p, ((Element*)n)->shadow);
    for (size_t i = sheets.n; i-- > 0;) {
        const DevSheet* s = sheets.p[i];
        int at            = 0;
        if (s->page != doc.page || s->doc != doc.doc)
            continue;
        while (at < f->n && f->p[at] != s->s)
            at++;
        if (at < f->n)
            f->p[at] = f->p[--f->n];
        else
            drop(i, true);
    }
    for (int i = 0; i < f->n; i++) {
        DevSheet* s = xcalloc(1, sizeof *s);
        *s          = (DevSheet){
                     .id = ++made, .page = doc.page, .doc = doc.doc, .tab = doc.tab, .s = f->p[i]};
        sheet_ref(s->s);
        vec_push(&sheets, s);
        Buf b = {0};
        put_added(p, s, &b);
        dev_emit(doc.tab, DEV_CSS, "CSS.styleSheetAdded", buf_str(&b));
        buf_free(&b);
    }
    free(f);
}

/**
 * Tell a session of all sheets of its tab.
 * @param c (DevCall*)
 * @return (void)
 */
void dev_sheets_say(DevCall* c) {
    c->s->on &= ~(u32)DEV_CSS;
    dev_sheets_all(c->t);
    c->s->on |= DEV_CSS;
    for (size_t i = 0; i < sheets.n; i++) {
        Page* p = browser_page(dev_side->browser(c->t), sheets.p[i]->page);
        if (sheets.p[i]->tab != c->t->id || !p)
            continue;
        Buf b = {0};
        put_added(p, sheets.p[i], &b);
        dev_emit_to(c->s, "CSS.styleSheetAdded", buf_str(&b));
        buf_free(&b);
    }
}

/**
 * Look at the sheets of all documents of a tab.
 * @param t (Tab*)
 * @return (void)
 */
void dev_sheets_all(Tab* t) {
    for (size_t i = 0; i < dev.docs.n; i++) {
        Page* p = dev.docs.p[i].tab == t->id
                      ? browser_page(dev_side->browser(t), dev.docs.p[i].page)
                      : NULL;
        if (p && page_document_id(p) == dev.docs.p[i].doc)
            dev_sheets_look(p);
    }
}

/**
 * Forget the sheets of a document that has ended, or all of a tab because it shows another one.
 * @param page (u32) 0: any
 * @param doc (u32)
 * @param tab (int) 0: any
 * @return (void)
 */
void dev_sheets_drop(u32 page, u32 doc, int tab) {
    for (size_t i = sheets.n; i-- > 0;)
        if (tab ? sheets.p[i]->tab == tab : sheets.p[i]->page == page && sheets.p[i]->doc == doc)
            drop(i, !tab);
}

/**
 * Append a block of declarations and note where it is.
 * @param ud (void*) DevSheet
 * @param d (Decls*)
 * @param out (Buf*)
 * @return (void)
 */
static void print_block(void* ud, Decls* d, Buf* out) {
    DevSheet* s = ud;
    DevBlock k  = {.d = d, .from = (u32)out->n, .sel_to = (u32)MAX(3, out->n) - 3};
    Buf plain   = {0};
    k.sel       = k.sel_to;
    while (k.sel && out->p[k.sel - 1] != '\n')
        k.sel--;
    while (k.sel < k.sel_to && out->p[k.sel] == ' ')
        k.sel++;
    decls_text(d, &plain);
    k.ver          = decls_version(d);
    const char* as = NULL;
    for (size_t i = 0; i < s->typed.n; i++)
        if (s->typed.p[i].d == d && str_eq(str_c(s->typed.p[i].meant), buf_str(&plain)))
            as = s->typed.p[i].text;
    buf_puts(out, as ? str_c(as) : buf_str(&plain));
    buf_free(&plain);
    k.to = (u32)out->n;
    vec_push(&s->blocks, k);
}

/**
 * Put what scripts have changed in the declarations of a sheet into the text it was parsed from.
 * @param s (DevSheet*)
 * @param fresh (bool) the text has just been read, and nothing was put into it yet
 * @return (void)
 */
static void follow_scripts(DevSheet* s, bool fresh) {
    Buf b = {0};
    for (size_t i = 0; i < s->blocks.n; i++) {
        DevBlock* k   = &s->blocks.p[i];
        const u32 now = decls_version(k->d);
        if (now == (fresh ? 0 : k->ver))
            continue;
        b.n = 0;
        decls_text(k->d, &b);
        dev_source_splice(s, k->from, k->to, buf_str(&b));
        k->ver = now;
    }
    buf_free(&b);
}

/**
 * Note where the lines of a sheet begin.
 * @param s (DevSheet*)
 * @return (void)
 */
static void find_lines(DevSheet* s) {
    s->lines.n = 0;
    vec_push(&s->lines, 0);
    for (size_t i = 0; i < s->text.n; i++)
        if (s->text.p[i] == '\n')
            vec_push(&s->lines, (u32)i + 1);
}

/**
 * Return the text of a sheet: that which it was parsed from, unless scripts have added or removed
 * rules. Then it is written from its rules.
 * @param s (DevSheet*)
 * @return (Str) valid until it changes
 */
Str dev_sheet_text(DevSheet* s) {
    if (s->read && s->version == sheet_version(s->s))
        return buf_str(&s->text);
    const bool fresh = !s->read && !s->printed;
    s->version       = sheet_version(s->s);
    s->whole         = fresh ? dev_source_read(s) : s->whole && dev_source_same(s);
    s->printed       = !s->whole;
    s->read          = true;
    if (s->whole)
        follow_scripts(s, fresh);
    else {
        s->text.n = s->blocks.n = 0;
        sheet_print(s->s, &s->text, print_block, s);
    }
    find_lines(s);
    return buf_str(&s->text);
}

/**
 * Append the line and the column of a place, as "NAMELine":1,"NAMEColumn":2.
 * @param s (const DevSheet*) its text is up to date
 * @param at (u32)
 * @param name (const char*) "start" or "end"
 * @param out (Buf*)
 * @return (void)
 */
static void put_place(const DevSheet* s, u32 at, const char* name, Buf* out) {
    size_t lo = 0, hi = s->lines.n;
    while (hi - lo > 1) {
        const size_t mid = (lo + hi) / 2;
        if (s->lines.p[mid] <= at)
            lo = mid;
        else
            hi = mid;
    }
    const size_t col = utf8_to_utf16_len(str_sub(buf_str(&s->text), s->lines.p[lo], at));
    buf_printf(out, "\"%sLine\":%d,\"%sColumn\":%d", name, (int)lo, name, (int)col);
}

/**
 * Append a SourceRange.
 * @param s (const DevSheet*)
 * @param from (u32)
 * @param to (u32)
 * @param out (Buf*)
 * @return (void)
 */
void dev_put_range(const DevSheet* s, u32 from, u32 to, Buf* out) {
    buf_putc(out, '{');
    put_place(s, from, "start", out);
    buf_putc(out, ',');
    put_place(s, to, "end", out);
    buf_putc(out, '}');
}

/**
 * Find the place of a block of declarations.
 * @param d (const Decls*)
 * @param sheet (DevSheet**) whose text is up to date then
 * @return (const DevBlock*) or NULL: tools do not know its sheet
 */
const DevBlock* dev_block(const Decls* d, DevSheet** sheet) {
    Rule* r = decls_rule(d);
    for (size_t i = 0; r && i < sheets.n; i++)
        if (sheets.p[i]->s == rule_sheet(r)) {
            DevSheet* s = *sheet = sheets.p[i];
            dev_sheet_text(s);
            for (size_t k = 0; k < s->blocks.n; k++)
                if (s->blocks.p[k].d == d)
                    return &s->blocks.p[k];
        }
    return NULL;
}

/**
 * Return the sheet that a call is about.
 * @param c (DevCall*) fails when there is none
 * @param o (const Json*) has its styleSheetId
 * @return (DevSheet*) or NULL
 */
DevSheet* dev_sheet_of(DevCall* c, const Json* o) {
    char id[16];
    snprintf(id, sizeof id, STR_FMT, STR_ARG(str_cut(json_text(o, "styleSheetId"), 12)));
    for (size_t i = 0; i < sheets.n; i++)
        if (sheets.p[i]->id == atoi(id) && sheets.p[i]->tab == c->t->id)
            return sheets.p[i];
    dev_fail(c, "No style sheet with given id found");
    return NULL;
}

/**
 * Find the block of declarations, or the selector, that begins where a range does.
 * @param s (DevSheet*)
 * @param range (const Json*)
 * @param selector (bool)
 * @return (Decls*) or NULL
 */
static Decls* block_at(DevSheet* s, const Json* range, bool selector) {
    const f64 line = json_num(range, "startLine", -1), col = json_num(range, "startColumn", -1);
    dev_sheet_text(s);
    if (!(line >= 0 && line < (f64)s->lines.n && col >= 0))
        return NULL;
    const u32 from = s->lines.p[(size_t)line];
    for (size_t i = 0; i < s->blocks.n; i++) {
        const u32 at = selector ? s->blocks.p[i].sel : s->blocks.p[i].from;
        if (at >= from && !memchr(s->text.p + from, '\n', at - from) &&
            (f64)utf8_to_utf16_len(str_sub(buf_str(&s->text), from, at)) == col)
            return s->blocks.p[i].d;
    }
    return NULL;
}

/**
 * Tell whether a block of declarations is still in its sheet, and the sheet in the page: a script
 * of the page may have run since they were found.
 * @param s (const DevSheet*)
 * @param d (const Decls*)
 * @return (bool)
 */
static bool still_there(const DevSheet* s, const Decls* d) {
    for (size_t i = 0; i < sheets.n; i++) {
        if (sheets.p[i] != s)
            continue;
        dev_sheet_text(sheets.p[i]);
        for (size_t k = 0; k < s->blocks.n; k++)
            if (s->blocks.p[k].d == d)
                return true;
    }
    return false;
}

/**
 * Return the element whose style attribute is meant by the id of a sheet, "i" and its number.
 * @param id (Str)
 * @return (Node*) or NULL
 */
static Node* inline_of(Str id) {
    char n[16];
    snprintf(n, sizeof n, STR_FMT, STR_ARG(str_cut(id, 12)));
    Node* e = n[0] == 'i' && atoi(n + 1) > 0 ? dev_node(atoi(n + 1)) : NULL;
    return is_el(e) ? e : NULL;
}

/**
 * Bring a change of a sheet to the page and the tools.
 * @param c (DevCall*)
 * @param s (const DevSheet*)
 * @return (void)
 */
static void has_changed(DevCall* c, const DevSheet* s) {
    Page* p = browser_page(dev_side->browser(c->t), s->page);
    Buf b   = {0};
    if (p)
        DEV_PG(page_sheets_changed(p, NULL));
    dev_put(&b, "{'styleSheetId':'%d'}", s->id);
    dev_emit(s->tab, DEV_CSS, "CSS.styleSheetChanged", buf_str(&b));
    buf_free(&b);
}

/**
 * Give a block other declarations. What is switched off or wrong in the text stays in what tools
 * see.
 * @param s (DevSheet*)
 * @param d (Decls*)
 * @param text (Str)
 * @return (void)
 */
static void set_block(DevSheet* s, Decls* d, Str text) {
    Buf meant = {0};
    for (size_t i = s->typed.n; i-- > 0;)
        if (s->typed.p[i].d == d) {
            free(s->typed.p[i].text);
            free(s->typed.p[i].meant);
            vec_remove(&s->typed, i);
        }
    decls_set_text(d, text);
    decls_text(d, &meant);
    const bool plain = str_find_ch(text, '{') < 0 && str_find_ch(text, '}') < 0;
    for (size_t i = 0; s->whole && i < s->blocks.n; i++)
        if (s->blocks.p[i].d == d) {
            const DevBlock k   = s->blocks.p[i];
            s->blocks.p[i].ver = decls_version(d);
            dev_source_splice(s, k.from, k.to, plain ? text : buf_str(&meant));
            find_lines(s);
            s->version = sheet_version(s->s);
            buf_free(&meant);
            return;
        }
    s->read = false;
    if (plain) {
        const DevTyped t = {
            .d = d, .text = str_dupz(str_trim(text)), .meant = str_dupz(buf_str(&meant))};
        vec_push(&s->typed, t);
    }
    buf_free(&meant);
}

/**
 * Return the text of a block of declarations.
 * @param s (const DevSheet*) its text is up to date
 * @param d (const Decls*)
 * @return (Str) valid until it changes
 */
static Str block_text(const DevSheet* s, const Decls* d) {
    for (size_t i = 0; i < s->blocks.n; i++)
        if (s->blocks.p[i].d == d)
            return str_sub(buf_str(&s->text), s->blocks.p[i].from, s->blocks.p[i].to);
    return S("");
}

/**
 * Put back what a block of declarations was before.
 * @param c (DevCall*) fails when it is gone
 * @param sheet (int) DevSheet.id
 * @param d (Decls*)
 * @param text (Str)
 * @return (char*) what it was now, to be freed
 */
char* dev_style_swap(DevCall* c, int sheet, Decls* d, Str text) {
    for (size_t i = 0; i < sheets.n; i++) {
        DevSheet* s = sheets.p[i];
        if (s->id != sheet || !still_there(s, d))
            continue;
        char* const was = str_dupz(block_text(s, d));
        set_block(s, d, text);
        has_changed(c, s);
        return was;
    }
    dev_fail(c, "The rule is not in the page any more");
    return NULL;
}

/**
 * CSS.setStyleTexts.
 * @param c (DevCall*)
 * @return (void)
 */
void dev_set_styles(DevCall* c) {
    struct {
        DevSheet* s;
        Decls* d;
        Node* n;
    } to[EDITS_MAX];

    const Json* list = json_get(c->p, "edits");
    int n            = 0;

    for (const Json* e = list ? list->child : NULL; e && n < EDITS_MAX; e = e->next, n++) {
        const Str id = json_text(e, "styleSheetId");
        to[n].s      = NULL;
        to[n].n      = inline_of(id);
        if (to[n].n)
            continue;
        to[n].s = dev_sheet_of(c, e);
        to[n].d = to[n].s ? block_at(to[n].s, json_get(e, "range"), false) : NULL;
        if (to[n].s && !to[n].d)
            dev_fail(c, "Source range didn't match existing style source range");
        if (!to[n].d)
            return;
    }
    const Json* e = list ? list->child : NULL;
    for (int i = 0; i < n; i++, e = e->next)
        if (to[i].n) {
            dev_set_attribute(c, inline_of(json_text(e, "styleSheetId")), S("style"),
                              json_text(e, "text"));
        } else if (still_there(to[i].s, to[i].d)) {
            if (!json_true(c->p, "again"))
                dev_undo_style(c, to[i].s->id, to[i].d, block_text(to[i].s, to[i].d));
            set_block(to[i].s, to[i].d, json_text(e, "text"));
            has_changed(c, to[i].s);
        }
    if (c->err.n)
        return;
    e = list ? list->child : NULL;
    buf_puts(&c->out, S("{\"styles\":["));
    for (int i = 0; i < n; i++, e = e->next) {
        Node* el = to[i].s ? NULL : inline_of(json_text(e, "styleSheetId"));
        buf_puts(&c->out, i ? S(",") : S(""));
        if (el)
            dev_put_inline((Element*)el, &c->out);
        else if (to[i].s && still_there(to[i].s, to[i].d))
            dev_put_style(to[i].d, &c->out);
        else
            dev_put(&c->out, "{'cssProperties':[],'shorthandEntries':[]}");
    }
    buf_puts(&c->out, S("]}"));
}

/**
 * CSS.setRuleSelector.
 * @param c (DevCall*)
 * @return (void)
 */
void dev_set_selector(DevCall* c) {
    DevSheet* s = dev_sheet_of(c, c->p);
    Decls* d    = s ? block_at(s, json_get(c->p, "range"), true) : NULL;
    if (s && !d)
        dev_fail(c, "Source range didn't match existing source range");
    else if (d && !rule_set_prelude(decls_rule(d), json_text(c->p, "selector")))
        dev_fail(c, "Selector or media text is not valid.");
    if (!d || c->err.n)
        return;
    for (size_t i = 0; s->whole && i < s->blocks.n; i++)
        if (s->blocks.p[i].d == d) {
            const DevBlock k = s->blocks.p[i];
            dev_source_splice(s, k.sel, k.sel_to, str_trim(json_text(c->p, "selector")));
            find_lines(s);
            break;
        }
    has_changed(c, s);
    buf_puts(&c->out, S("{\"selectorList\":"));
    dev_put_selector(d, &c->out);
    buf_putc(&c->out, '}');
}

/**
 * CSS.setStyleSheetText.
 * @param c (DevCall*)
 * @return (void)
 */
void dev_set_sheet(DevCall* c) {
    DevSheet* s = dev_sheet_of(c, c->p);
    if (!s)
        return;
    sheet_replace(s->s, json_text(c->p, "text"));
    s->read = s->printed = false;
    has_changed(c, s);
}

/**
 * CSS.createStyleSheet: a sheet for the rules that a tool adds, after those of the page. With a
 * nodeId, which is ours alone, it is one for the tree that the node is in.
 * @param c (DevCall*)
 * @return (void)
 */
void dev_new_sheet(DevCall* c) {
    Node* e = json_get(c->p, "nodeId") ? dev_node_of(c) : NULL;
    Page* p = e ? dev_page_with(c->t, e->doc) : dev_frame(c->t, json_text(c->p, "frameId"));
    Sheet* l[SHEETS_MAX];
    if (!p || !page_document(p)) {
        dev_fail(c, "Frame not found");
        return;
    }
    Node* top     = e && e->in_document ? node_root(e) : &page_document(p)->n;
    const int n   = page_adopted_sheets(p, top, l, SHEETS_MAX - 1);
    const u32 doc = page_document_id(p);
    for (size_t i = 0; i < sheets.n && !json_true(c->p, "force"); i++)
        for (int k = 0; sheets.p[i]->ours && k < MIN(n, SHEETS_MAX - 1); k++)
            if (l[k] == sheets.p[i]->s) {
                dev_put(&c->out, "{'styleSheetId':'%d'}", sheets.p[i]->id);
                return;
            }
    if (n >= SHEETS_MAX - 1) {
        dev_fail(c, "There are too many style sheets");
        return;
    }
    dev_sheets_look(p);
    Buf url = {0}, b = {0};
    dev_url(p, &url);
    DevSheet* s = xcalloc(1, sizeof *s);
    *s          = (DevSheet){.id   = ++made,
                             .page = page_serial(p),
                             .doc  = doc,
                             .tab  = c->t->id,
                             .ours = true,
                             .s    = sheet_parse(S(""), buf_str(&url), ORIGIN_AUTHOR)};
    l[n]        = s->s;
    DEV_PG(page_set_adopted_sheets(p, top, l, n + 1));
    vec_push(&sheets, s);
    put_added(p, s, &b);
    dev_emit(c->t->id, DEV_CSS, "CSS.styleSheetAdded", buf_str(&b));
    dev_put(&c->out, "{'styleSheetId':'%d'}", s->id);
    buf_free(&url);
    buf_free(&b);
}

/**
 * CSS.addRule: at the end of a sheet, wherever the tool wants it.
 * @param c (DevCall*)
 * @return (void)
 */
void dev_add_rule(DevCall* c) {
    DevSheet* s     = dev_sheet_of(c, c->p);
    const char* why = NULL;
    if (!s)
        return;
    const int at = sheet_nrules(s->s);
    if (sheet_insert_rule(s->s, json_text(c->p, "ruleText"), at, &why) < 0 ||
        rule_type(sheet_rule(s->s, at)) != RULE_STYLE) {
        if (sheet_nrules(s->s) > at)
            sheet_delete_rule(s->s, at, &why);
        dev_fail(c, "Rule text is not valid.");
        return;
    }
    has_changed(c, s);
    buf_puts(&c->out, S("{\"rule\":"));
    dev_put_rule(rule_decls(sheet_rule(s->s, at)), ORIGIN_AUTHOR, &c->out);
    buf_putc(&c->out, '}');
}
