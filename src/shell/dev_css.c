#include "dev.h"
#include "layout.h"

/**
 * Append the declarations of a text, and those of short forms in it one by one.
 * @param d (const Decls*)
 * @param text (Str)
 * @param s (const DevSheet*) that the text is in, or NULL
 * @param from (u32) where it begins there
 * @param out (Buf*)
 * @return (void)
 */
static void put_decls(const Decls* d, Str text, const DevSheet* s, u32 from, Buf* out) {
    Buf value = {0};
    Str left  = text;
    Map there = {0};
    int n     = 0;
    for (DevDecl k; dev_decl(&left, &k);) {
        const bool vital = str_ends(k.value, S("!important"));
        const Str worth  = vital ? str_trim(str_sub(k.value, 0, k.value.n - 10)) : k.value;
        value.n          = 0;
        if (!k.off)
            map_set(&there, k.name, out);
        if (d && !k.off)
            decls_get(d, k.name, &value);
        dev_put(out,
                "%r{'name':%s,'value':%s,'important':%b,'implicit':false,'disabled':%b,"
                "'parsedOk':%b,'text':%s",
                n++ ? S(",") : S(""), k.name, worth, vital, k.off, !d || k.off || value.n > 0,
                k.all);
        if (s) {
            const u32 at = from + (u32)(k.all.p - text.p);
            buf_puts(out, S(",\"range\":"));
            dev_put_range(s, at, at + (u32)k.all.n, out);
        }
        buf_putc(out, '}');
    }
    for (int i = 0; s && d && i < decls_count(d); i++) {
        const Str name = decls_name(d, i);
        if (map_has(&there, name))
            continue;
        value.n = 0;
        decls_get(d, name, &value);
        dev_put(out, "%r{'name':%s,'value':%s,'important':%b,'implicit':true}",
                n++ ? S(",") : S(""), name, buf_str(&value), decls_important(d, name));
    }
    map_free(&there);
    buf_free(&value);
}

/**
 * Append a CSSStyle.
 * @param d (const Decls*)
 * @param text (Str) its declarations
 * @param s (const DevSheet*) that the text is in, or NULL
 * @param from (u32) where it begins there
 * @param out (Buf*)
 * @return (void)
 */
static void put_style(const Decls* d, Str text, const DevSheet* s, u32 from, Buf* out) {
    buf_puts(out, S("{\"cssProperties\":["));
    put_decls(d, text, s, from, out);
    dev_put(out, "],'shorthandEntries':[],'cssText':%s", text);
    if (s) {
        buf_puts(out, S(",\"range\":"));
        dev_put_range(s, from, from + (u32)text.n, out);
    }
    buf_putc(out, '}');
}

/**
 * Append the CSSStyle of a rule.
 * @param d (const Decls*)
 * @param out (Buf*)
 * @return (void)
 */
void dev_put_style(const Decls* d, Buf* out) {
    DevSheet* s       = NULL;
    const DevBlock* k = dev_block(d, &s);
    if (k) {
        put_style(d, str_sub(buf_str(&s->text), k->from, k->to), s, k->from, out);
        out->n--;
        dev_put(out, ",'styleSheetId':'%d'}", s->id);
        return;
    }
    Buf text = {0};
    decls_text(d, &text);
    put_style(d, buf_str(&text), NULL, 0, out);
    buf_free(&text);
}

/**
 * Append the CSSStyle of a style attribute: its sheet is the letter i with the number of the node.
 * @param e (Element*)
 * @param out (Buf*)
 * @return (void)
 */
void dev_put_inline(Element* e, Buf* out) {
    const Str text = el_get(e, A_style);
    Decls* d       = decls_parse(text, e->n.doc->base_url);
    DevSheet s     = {0};
    buf_puts(&s.text, text);
    vec_push(&s.lines, 0);
    for (size_t i = 0; i < text.n; i++)
        if (text.p[i] == '\n')
            vec_push(&s.lines, (u32)i + 1);
    put_style(d, buf_str(&s.text), &s, 0, out);
    out->n--;
    dev_put(out, ",'styleSheetId':'i%d'}", dev_node_id(&e->n));
    vec_free(&s.lines);
    buf_free(&s.text);
    decls_free(d);
}

/**
 * Append the SelectorList of the rule that a block of declarations is in.
 * @param d (const Decls*)
 * @param out (Buf*)
 * @return (void)
 */
void dev_put_selector(const Decls* d, Buf* out) {
    DevSheet* s       = NULL;
    const DevBlock* k = dev_block(d, &s);
    Rule* r           = decls_rule(d);
    Buf sel           = {0};
    const bool own    = r && rule_type(r) == RULE_STYLE;
    while (r && rule_type(r) == RULE_NESTED_DECLS)
        r = rule_parent(r);
    if (r)
        rule_prelude(r, &sel);
    const Str text = sel.n ? buf_str(&sel) : S("user agent stylesheet");
    dev_put(out, "{'text':%s,'selectors':[{'text':%s", text, text);
    if (k && own) {
        buf_puts(out, S(",\"range\":"));
        dev_put_range(s, k->sel, k->sel_to, out);
    }
    buf_puts(out, S("}]}"));
    buf_free(&sel);
}

/**
 * Append a CSSRule.
 * @param d (const Decls*)
 * @param o (Origin)
 * @param out (Buf*)
 * @return (void)
 */
void dev_put_rule(const Decls* d, Origin o, Buf* out) {
    DevSheet* s = NULL;
    Buf media   = {0};
    int n       = 0;
    buf_putc(out, '{');
    if (dev_block(d, &s))
        dev_put(out, "'styleSheetId':'%d',", s->id);
    dev_put(out, "'origin':%z,'selectorList':",
            s && s->ours         ? "inspector"
            : o == ORIGIN_AUTHOR ? "regular"
            : o == ORIGIN_USER   ? "injected"
                                 : "user-agent");
    dev_put_selector(d, out);
    buf_puts(out, S(",\"media\":["));
    for (Rule* up = decls_rule(d); up; up = rule_parent(up))
        if (rule_type(up) == RULE_MEDIA) {
            media.n = 0;
            rule_prelude(up, &media);
            dev_put(out, "%r{'text':%s,'source':'mediaRule'}", n++ ? S(",") : S(""),
                    buf_str(&media));
        }
    buf_puts(out, S("],\"style\":"));
    dev_put_style(d, out);
    buf_putc(out, '}');
    buf_free(&media);
}

typedef struct Matched {
    VEC(char*) rules;
    bool own;
} Matched;

/**
 * Note a block of declarations that matches as a RuleMatch.
 * @param ud (void*) Matched
 * @param d (const Decls*)
 * @param o (Origin)
 * @param inline_ (bool)
 * @return (void)
 */
static void add_match(void* ud, const Decls* d, Origin o, bool inline_) {
    Matched* m = ud;
    if (inline_ || (!decls_rule(d) && o != ORIGIN_UA))
        return;
    m->own |= o != ORIGIN_UA;
    Buf b = {0};
    dev_put(&b, "{'matchingSelectors':[0],'rule':");
    dev_put_rule(d, o, &b);
    buf_putc(&b, '}');
    vec_push(&m->rules, str_dupz(buf_str(&b)));
    buf_free(&b);
}

/**
 * Append the rules that match an element or one of its pseudo-elements.
 * @param p (Page*)
 * @param e (Element*)
 * @param pseudo (int)
 * @param out (Buf*)
 * @return (int) how many there are; 0 too when all are of the browser itself
 */
static int put_matches(Page* p, Element* e, int pseudo, Buf* out) {
    Matched m = {0};
    if (page_style(p))
        style_matches(page_style(p), e, pseudo, add_match, &m);
    buf_putc(out, '[');
    int n = (int)m.rules.n;
    for (int i = 0; i < n; i++) {
        dev_put(out, "%r%r", i ? S(",") : S(""), str_c(m.rules.p[i]));
        free(m.rules.p[i]);
    }
    buf_putc(out, ']');
    vec_free(&m.rules);
    return m.own ? n : 0;
}

/**
 * Return the page of the element that a call is about.
 * @param c (DevCall*) fails when there is none
 * @param e (Element**)
 * @return (Page*) or NULL
 */
static Page* styled(DevCall* c, Element** e) {
    Node* n = dev_node_of(c);
    if (n && !is_el(n))
        dev_fail(c, "Node is not an Element");
    *e = as_el(n);
    if (!*e)
        return NULL;
    Page* p = dev_page_with(c->t, n->doc);
    if (!p) {
        dev_fail(c, "Node is not in a document that is shown");
        return NULL;
    }
    dev_sheets_look(p);
    DEV_PG(page_update_style(p));
    return p;
}

/**
 * CSS.getMatchedStylesForNode.
 * @param c (DevCall*)
 * @return (void)
 */
static void matched(DevCall* c) {
    static const struct {
        const char* name;
        int pseudo;
    } pseudos[] = {{"before", PSEUDO_BEFORE},
                   {"after", PSEUDO_AFTER},
                   {"marker", PSEUDO_MARKER},
                   {"placeholder", PSEUDO_PLACEHOLDER},
                   {"selection", PSEUDO_SELECTION},
                   {"first-line", PSEUDO_FIRST_LINE},
                   {"first-letter", PSEUDO_FIRST_LETTER}};

    Element* e;
    Page* p = styled(c, &e);
    if (!p)
        return;
    buf_putc(&c->out, '{');
    buf_puts(&c->out, S("\"inlineStyle\":"));
    dev_put_inline(e, &c->out);
    buf_puts(&c->out, S(",\"matchedCSSRules\":"));
    put_matches(p, e, -1, &c->out);
    buf_puts(&c->out, S(",\"pseudoElements\":["));
    int n = 0;
    for (size_t i = 0; i < ARRAY_LEN(pseudos); i++) {
        Buf b = {0};
        if (put_matches(p, e, pseudos[i].pseudo, &b))
            dev_put(&c->out, "%r{'pseudoType':%z,'matches':%r}", n++ ? S(",") : S(""),
                    pseudos[i].name, buf_str(&b));
        buf_free(&b);
    }
    buf_puts(&c->out, S("],\"inherited\":["));
    n = 0;
    for (Node* up = flat_parent(&e->n); up; up = flat_parent(up))
        if (is_el(up)) {
            dev_put(&c->out, "%r{'inlineStyle':", n++ ? S(",") : S(""));
            dev_put_inline((Element*)up, &c->out);
            buf_puts(&c->out, S(",\"matchedCSSRules\":"));
            put_matches(p, (Element*)up, -1, &c->out);
            buf_putc(&c->out, '}');
        }
    buf_puts(&c->out, S("],\"cssKeyframesRules\":[]}"));
}

/**
 * CSS.getInlineStylesForNode.
 * @param c (DevCall*)
 * @return (void)
 */
static void inline_style(DevCall* c) {
    Element* e;
    Page* p = styled(c, &e);
    if (!p)
        return;
    buf_puts(&c->out, S("{\"inlineStyle\":"));
    dev_put_inline(e, &c->out);
    buf_putc(&c->out, '}');
}

/**
 * CSS.getComputedStyleForNode.
 * @param c (DevCall*)
 * @return (void)
 */
static void computed(DevCall* c) {
    Element* e;
    Page* p = styled(c, &e);
    if (!p)
        return;
    p = dev_laid_out(c->t, &e->n);
    if (!p) {
        dev_fail(c, "Node is not in a document that is shown");
        return;
    }
    Arena a           = {0};
    UsedValues used   = {0};
    ComputedStyle* cs = style_of(page_style(p), e);
    if (page_layout(p))
        layout_used_values(page_layout(p), e, &used, &a);
    buf_puts(&c->out, S("{\"computedStyle\":["));
    int n   = 0;
    Buf val = {0};
    for (int i = 0; i < css_prop_count(); i++) {
        val.n = 0;
        if (css_prop_id(css_prop_name(i)) != i ||
            !style_serialize(page_style(p), cs, css_prop_name(i), &used, &val) || !val.n)
            continue;
        dev_put(&c->out, "%r{'name':%s,'value':%s}", n++ ? S(",") : S(""), css_prop_name(i),
                buf_str(&val));
    }
    buf_puts(&c->out, S("]}"));
    buf_free(&val);
    arena_free(&a);
}

/**
 * CSS.disable.
 * @param c (DevCall*)
 * @return (void)
 */
static void disable(DevCall* c) { c->s->on &= ~(u32)DEV_CSS; }

/**
 * CSS.getStyleSheetText: its rules as they were understood.
 * @param c (DevCall*)
 * @return (void)
 */
static void sheet_text(DevCall* c) {
    DevSheet* s = dev_sheet_of(c, c->p);
    if (s)
        dev_put(&c->out, "{'text':%s}", dev_sheet_text(s));
}

/**
 * CSS.getPlatformFontsForNode: not known.
 * @param c (DevCall*)
 * @return (void)
 */
static void fonts(DevCall* c) { buf_puts(&c->out, S("{\"fonts\":[]}")); }

const DevMethod dev_css_methods[] = {{"CSS.enable", dev_sheets_say},
                                     {"CSS.disable", disable},
                                     {"CSS.getMatchedStylesForNode", matched},
                                     {"CSS.getInlineStylesForNode", inline_style},
                                     {"CSS.getComputedStyleForNode", computed},
                                     {"CSS.getStyleSheetText", sheet_text},
                                     {"CSS.getPlatformFontsForNode", fonts},
                                     {"CSS.setStyleTexts", dev_set_styles},
                                     {"CSS.setRuleSelector", dev_set_selector},
                                     {"CSS.setStyleSheetText", dev_set_sheet},
                                     {"CSS.createStyleSheet", dev_new_sheet},
                                     {"CSS.addRule", dev_add_rule},
                                     {0}};
