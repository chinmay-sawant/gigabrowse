#include "cssom.h"

typedef struct RuleSlot {
    Rule* r;
    JSValue v;
} RuleSlot;

typedef struct SheetObj {
    WebObj o;
    Sheet* sheet;
    JSValue owner_node, owner_rule;
    JSValue doc;
    bool constructed, busy;
    RuleSlot* rules;
    u32 nrules, crules;
} SheetObj;

typedef struct RuleObj {
    WebObj o;
    JSValue sheet;
    Rule* rule;
} RuleObj;

typedef struct RuleList {
    WebObj o;
    JSValue owner;
} RuleList;

#define SHEET ((SheetObj*)w->self)
#define RULE (((RuleObj*)w->self)->rule)

/**
 * Tell the page of a realm that its style sheets have changed.
 * @param w (Web*)
 * @param s (Sheet*)
 * @return (void)
 */
void web_sheet_touched(Web* w, Sheet* s) {
    if (!w->dead && w->page)
        page_sheets_changed(w->page, NULL);
}

/**
 * Mark the owner, the document and all rule objects made so far.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void sheet_trace(JSTracer* t, void* p) {
    SheetObj* s = p;
    js_trace(t, s->owner_node);
    js_trace(t, s->owner_rule);
    js_trace(t, s->doc);
    for (u32 i = 0; i < s->crules; i++)
        if (s->rules[i].r)
            js_trace(t, s->rules[i].v);
}

/**
 * Free the rule table and drop the reference to the sheet.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void sheet_finalize(JSRuntime* rt, void* p) {
    SheetObj* s = p;
    free(s->rules);
    sheet_unref(s->sheet);
}

WEB_CLASS(StyleSheet, .trace = NULL);
WEB_CLASS(CSSStyleSheet, .trace = sheet_trace, .finalize = sheet_finalize);

/**
 * Create a CSSStyleSheet object for s, taking a reference; owners are 0 when there is none.
 * @param w (Web*)
 * @param s (Sheet*)
 * @param owner_node (JSValue)
 * @param owner_rule (JSValue)
 * @return (JSValue)
 */
JSValue web_sheet_js(Web* w, Sheet* s, JSValue owner_node, JSValue owner_rule) {
    SheetObj* o = web_obj_new(w, WI_CSSStyleSheet, sizeof *o);
    o->sheet    = s;
    sheet_ref(s);
    o->owner_node = owner_node;
    o->owner_rule = owner_rule;
    return o->o.self;
}

/**
 * A <style> of a document that is not shown (createHTMLDocument, DOMParser): sanitizers read rules
 * that way. Parsed again when its text is another one.
 * @param w (Web*)
 * @param e (Element*)
 * @return (JSValue)
 */
static JSValue loose_sheet(Web* w, Element* e) {
    static const char key, hash;
    Buf b = {0};
    for (Node* n = e->n.first; n; n = n->next)
        if (is_text(n))
            buf_puts(&b, buf_str(&as_text(n)->data));
    JSValue h  = js_number((f64)(str_hash(buf_str(&b)) >> 12)),
            at = *web_same(w, e, WI_Element, &key);
    if (!at || *web_same(w, e, WI_Element, &hash) != h) {
        Sheet* s = sheet_parse(buf_str(&b), e->n.doc->base_url, ORIGIN_AUTHOR);
        at       = web_sheet_js(w, s, web_wrap_node(w, &e->n), 0);
        sheet_unref(s);
        *web_same(w, e, WI_Element, &key)  = at;
        *web_same(w, e, WI_Element, &hash) = h;
    }
    buf_free(&b);
    return at;
}

/**
 * Return element.sheet, always the same object for one Sheet, or null.
 * @param e (Element*)
 * @return (JSValue)
 */
static JSValue sheet_of_owner(Element* e) {
    static const char key;
    Web* w = web_of_node(&e->n);
    if (w && !w->dead && w->doc != e->n.doc && e->n.in_document && el_is(&e->n, T_style) &&
        (!el_get(e, A_type).n || str_ieq(el_get(e, A_type), S("text/css"))))
        return loose_sheet(w, e);
    Sheet* s = w && !w->dead && w->page && w->doc == e->n.doc && e->n.in_document
                   ? page_sheet_of(w->page, e)
                   : NULL;
    if (!s)
        return JS_NULL;
    JSValue at  = *web_same(w, e, WI_Element, &key);
    SheetObj* o = at ? web_unwrap(at, WI_CSSStyleSheet) : NULL;
    if (o && o->sheet == s)
        return at;
    at                                       = web_sheet_js(w, s, web_wrap_node(w, &e->n), 0);
    return *web_same(w, e, WI_Element, &key) = at;
}

/**
 * Its element still shows this very sheet.
 * @param s (SheetObj*)
 * @return (Element*)
 */
static Element* owner_now(SheetObj* s) {
    Node* n = s->owner_node ? web_unwrap_node(s->owner_node) : NULL;
    Web* w  = n ? web_of_node(n) : NULL;
    return n && w && w->page && !w->dead && w->doc == n->doc && n->in_document &&
                   page_sheet_of(w->page, (Element*)n) == s->sheet
               ? (Element*)n
               : NULL;
}

/**
 * Rules of a sheet from another origin that was not fetched with CORS stay secret.
 * @param w (WCall*)
 * @param s (SheetObj*)
 * @return (bool)
 */
static bool readable(WCall* w, SheetObj* s) {
    if (!s->constructed && sheet_foreign(s->sheet)) {
        web_fail(w, "SecurityError", "Cannot access rules");
        return false;
    }
    return true;
}

WEB_GET(StyleSheet, type) { return web_str(w->w, S("text/css")); }

WEB_GET(StyleSheet, href) {
    Element* e = owner_now(SHEET);
    return SHEET->owner_rule || (e && el_is(&e->n, T_link))
               ? web_str(w->w, sheet_href(SHEET->sheet))
               : JS_NULL;
}

WEB_GET(StyleSheet, ownerNode) {
    Element* e = owner_now(SHEET);
    return e ? SHEET->owner_node : JS_NULL;
}

WEB_GET(StyleSheet, parentStyleSheet) {
    RuleObj* r = SHEET->owner_rule ? web_unwrap(SHEET->owner_rule, WI_CSSRule) : NULL;
    return r ? r->sheet : JS_NULL;
}

WEB_GET(StyleSheet, title) {
    Node* n = SHEET->owner_node ? web_unwrap_node(SHEET->owner_node) : NULL;
    Str t   = n && !n->in_shadow ? el_get((Element*)n, A_title) : (Str){0};
    return t.n ? web_str(w->w, t) : JS_NULL;
}

WEB_GET(StyleSheet, disabled) { return js_bool(sheet_disabled(SHEET->sheet)); }

WEB_SET(StyleSheet, disabled) {
    sheet_set_disabled(SHEET->sheet, w->a[0].b);
    web_sheet_touched(SHEET->o.w, SHEET->sheet);
    return JS_UNDEFINED;
}

WEB_GET(CSSStyleSheet, ownerRule) { return SHEET->owner_rule ? SHEET->owner_rule : JS_NULL; }

/**
 * Mark the owner of a rule, media or sheet list.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void owner_trace(JSTracer* t, void* p) { js_trace(t, ((RuleList*)p)->owner); }

/**
 * Mark the sheet object a rule object belongs to.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void rule_trace(JSTracer* t, void* p) { js_trace(t, ((RuleObj*)p)->sheet); }

WEB_CLASS(CSSRule, .trace = rule_trace);
WEB_EXPOSE(CSSStartingStyleRule)

/**
 * Return the interface for a type of rule.
 * @param t (RuleType)
 * @return (WebIfaceId)
 */
static WebIfaceId rule_iface(RuleType t) {
    switch (t) {
    case RULE_STYLE:
        return WI_CSSStyleRule;
    case RULE_IMPORT:
        return WI_CSSImportRule;
    case RULE_MEDIA:
        return WI_CSSMediaRule;
    case RULE_FONT_FACE:
        return WI_CSSFontFaceRule;
    case RULE_PAGE:
        return WI_CSSPageRule;
    case RULE_MARGIN:
        return WI_CSSMarginRule;
    case RULE_KEYFRAMES:
        return WI_CSSKeyframesRule;
    case RULE_KEYFRAME:
        return WI_CSSKeyframeRule;
    case RULE_NAMESPACE:
        return WI_CSSNamespaceRule;
    case RULE_COUNTER_STYLE:
        return WI_CSSCounterStyleRule;
    case RULE_FONT_PALETTE_VALUES:
        return WI_CSSFontPaletteValuesRule;
    case RULE_FONT_FEATURE_VALUES:
        return WI_CSSFontFeatureValuesRule;
    case RULE_VIEW_TRANSITION:
        return WI_CSSViewTransitionRule;
    case RULE_POSITION_TRY:
        return WI_CSSPositionTryRule;
    case RULE_SUPPORTS:
        return WI_CSSSupportsRule;
    case RULE_LAYER_BLOCK:
        return WI_CSSLayerBlockRule;
    case RULE_LAYER_STATEMENT:
        return WI_CSSLayerStatementRule;
    case RULE_CONTAINER:
        return WI_CSSContainerRule;
    case RULE_PROPERTY:
        return WI_CSSPropertyRule;
    case RULE_SCOPE:
        return WI_CSSScopeRule;
    case RULE_STARTING_STYLE:
        return WI_CSSStartingStyleRule;
    case RULE_NESTED_DECLS:
        return WI_CSSNestedDeclarations;
    }
    return WI_CSSRule;
}

/**
 * Find or add the entry of a rule in the open-addressing table of a sheet.
 * @param s (SheetObj*)
 * @param r (Rule*)
 * @return (RuleSlot*)
 */
static RuleSlot* rule_slot(SheetObj* s, Rule* r) {
    if ((s->nrules + 1) * 2 > s->crules) {
        u32 old     = s->crules;
        RuleSlot* o = s->rules;
        s->crules   = old ? old * 2 : 16;
        s->rules    = xcalloc(s->crules, sizeof *s->rules);
        s->nrules   = 0;
        for (u32 i = 0; i < old; i++)
            if (o[i].r)
                *rule_slot(s, o[i].r) = o[i];
        free(o);
    }
    u32 h = (u32)((uintptr_t)r >> 4) * 2654435761u >> 8;
    while (s->rules[h & (s->crules - 1)].r && s->rules[h & (s->crules - 1)].r != r)
        h++;
    RuleSlot* at = &s->rules[h & (s->crules - 1)];
    if (!at->r) {
        at->r = r;
        s->nrules++;
    }
    return at;
}

/**
 * Return the object of a rule, the same one every time; null for NULL.
 * @param sheet (JSValue)
 * @param r (Rule*)
 * @return (JSValue)
 */
JSValue web_rule_js(JSValue sheet, Rule* r) {
    if (!r)
        return JS_NULL;
    SheetObj* s  = web_unwrap(sheet, WI_CSSStyleSheet);
    RuleSlot* at = rule_slot(s, r);
    if (at->v)
        return at->v;
    RuleObj* o                = web_obj_new(s->o.w, rule_iface(rule_type(r)), sizeof *o);
    o->sheet                  = sheet;
    o->rule                   = r;
    return rule_slot(s, r)->v = o->o.self;
}

/**
 * Return the object of a rule in the same sheet as `this`.
 * @param w (WCall*)
 * @param r (Rule*)
 * @return (JSValue)
 */
static JSValue rule_js(WCall* w, Rule* r) { return web_rule_js(((RuleObj*)w->self)->sheet, r); }

/**
 * Tell whether a rule is still in a sheet.
 * @param r (Rule*)
 * @return (bool)
 */
static bool attached(Rule* r) {
    while (rule_parent(r))
        r = rule_parent(r);
    return rule_sheet(r) != NULL;
}

/**
 * Turn b into a JS string and free it.
 * @param w (WCall*)
 * @param b (Buf*)
 * @return (JSValue)
 */
static JSValue text_of(WCall* w, Buf* b) {
    JSValue v = web_str(w->w, b->n ? buf_str(b) : S(""));
    buf_free(b);
    return v;
}

/**
 * Return a field of the rule as a string, or none when the rule has no such field.
 * @param w (WCall*)
 * @param f (RuleField)
 * @param none (JSValue)
 * @return (JSValue)
 */
static JSValue field(WCall* w, RuleField f, JSValue none) {
    Buf b = {0};
    if (!rule_field(RULE, f, &b)) {
        buf_free(&b);
        return none;
    }
    return text_of(w, &b);
}

/**
 * Tell the page that the rule behind `this` has changed.
 * @param w (WCall*)
 * @return (void)
 */
static void touched(WCall* w) { web_sheet_touched(((WebObj*)w->self)->w, NULL); }

/**
 * Throw the DOMException a failed insertion or deletion names.
 * @param w (WCall*)
 * @param exc (const char*)
 * @return (JSValue)
 */
static JSValue insert_error(WCall* w, const char* exc) {
    if (str_eq(str_c(exc), S("IndexSizeError")))
        return web_fail(w, exc, "The index provided is larger than the maximum index.");
    if (str_eq(str_c(exc), S("HierarchyRequestError")))
        return web_fail(w, exc, "Failed to insert the rule.");
    if (str_eq(str_c(exc), S("SyntaxError")))
        return web_fail(w, exc, "Failed to parse the rule '" STR_FMT "'.", STR_ARG(w->a[0].s));
    return web_fail(w, exc, "The rule cannot be inserted or deleted here.");
}

WEB_GET(CSSRule, cssText) {
    Buf b = {0};
    rule_text(RULE, &b);
    return text_of(w, &b);
}

WEB_SET(CSSRule, cssText) { return JS_UNDEFINED; }

WEB_GET(CSSRule, type) {
    int t = rule_type(RULE);
    return js_int(t <= RULE_FONT_FEATURE_VALUES ? t : 0);
}

WEB_GET(CSSRule, parentRule) {
    Rule* p = rule_parent(RULE);
    return p ? rule_js(w, p) : JS_NULL;
}

WEB_GET(CSSRule, parentStyleSheet) { return attached(RULE) ? ((RuleObj*)w->self)->sheet : JS_NULL; }

/**
 * Return the number of rules in a CSSRuleList.
 * @param w (Web*)
 * @param self (void*)
 * @return (u32)
 */
static u32 list_length(Web* w, void* self) {
    JSValue o   = ((RuleList*)self)->owner;
    SheetObj* s = web_unwrap(o, WI_CSSStyleSheet);
    return (u32)(s ? sheet_nrules(s->sheet)
                   : rule_nchildren(((RuleObj*)web_unwrap(o, WI_CSSRule))->rule));
}

/**
 * Return the object of the i-th rule, or JS_EMPTY past the end.
 * @param w (Web*)
 * @param self (void*)
 * @param i (u32)
 * @return (JSValue)
 */
static JSValue list_item(Web* w, void* self, u32 i) {
    JSValue o   = ((RuleList*)self)->owner;
    SheetObj* s = web_unwrap(o, WI_CSSStyleSheet);
    RuleObj* r  = s ? NULL : web_unwrap(o, WI_CSSRule);
    if (i > INT32_MAX)
        return JS_EMPTY;
    Rule* k = s ? sheet_rule(s->sheet, (int)i) : rule_child(r->rule, (int)i);
    return k ? web_rule_js(s ? o : r->sheet, k) : JS_EMPTY;
}

static const WebLegacy list_legacy = {.length = list_length, .item = list_item};
WEB_CLASS(CSSRuleList, .trace = owner_trace, .legacy = &list_legacy);

WEB_GET(CSSRuleList, length) { return js_number(list_length(w->w, w->self)); }

WEB_OP(CSSRuleList, item) {
    JSValue v = list_item(w->w, w->self, w->a[0].u);
    return v ? v : JS_NULL;
}

/**
 * Return the live CSSRuleList of a sheet or rule, the same object every time.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue rule_list(WCall* w) {
    static const char key;
    WebObj* o  = w->self;
    JSValue at = *web_same(w->w, o, o->iface, &key);
    if (at)
        return at;
    RuleList* l                               = web_obj_new(o->w, WI_CSSRuleList, sizeof *l);
    l->owner                                  = w->this_val;
    return *web_same(w->w, o, o->iface, &key) = l->o.self;
}

WEB_GET(CSSStyleSheet, cssRules) { return readable(w, SHEET) ? rule_list(w) : JS_EXCEPTION; }

WEB_GET(CSSStyleSheet, rules) { return readable(w, SHEET) ? rule_list(w) : JS_EXCEPTION; }

WEB_GET(CSSGroupingRule, cssRules) { return rule_list(w); }

/**
 * Tell whether script may change the rules of the sheet; throws otherwise.
 * @param w (WCall*)
 * @return (bool)
 */
static bool may_modify(WCall* w) {
    if (!readable(w, SHEET))
        return false;
    if (SHEET->busy) {
        web_fail(w, "NotAllowedError", "Can't modify stylesheets while replace() is in progress");
        return false;
    }
    return true;
}

/**
 * Insert a rule at an index and return the index; throws when it is not possible.
 * @param w (WCall*)
 * @param text (Str)
 * @param at (u32)
 * @return (JSValue)
 */
static JSValue sheet_insert(WCall* w, Str text, u32 at) {
    const char* exc = NULL;
    int n           = sheet_nrules(SHEET->sheet);
    if (at > (u32)n)
        return web_fail(w, "IndexSizeError",
                        "The index provided (%u) is larger than the maximum index (%d).", at, n);
    int r = sheet_insert_rule(SHEET->sheet, text, (int)at, &exc);
    if (r >= 0 && SHEET->constructed && rule_type(sheet_rule(SHEET->sheet, r)) == RULE_IMPORT) {
        const char* x;
        sheet_delete_rule(SHEET->sheet, r, &x);
        return web_fail(w, "SyntaxError",
                        "Can't insert @import rules into a constructed stylesheet.");
    }
    if (r < 0)
        return insert_error(w, exc);
    web_sheet_touched(SHEET->o.w, SHEET->sheet);
    return js_int(r);
}

/**
 * Delete the rule at an index; throws when there is none.
 * @param w (WCall*)
 * @param at (u32)
 * @return (JSValue)
 */
static JSValue sheet_delete(WCall* w, u32 at) {
    const char* exc = NULL;
    if (at > INT32_MAX || !sheet_delete_rule(SHEET->sheet, (int)at, &exc))
        return exc ? insert_error(w, exc)
                   : web_fail(w, "IndexSizeError",
                              "The index provided is larger than the maximum index.");
    web_sheet_touched(SHEET->o.w, SHEET->sheet);
    return JS_UNDEFINED;
}

WEB_OP(CSSStyleSheet, insertRule) {
    return may_modify(w) ? sheet_insert(w, w->a[0].s, w->a[1].u) : JS_EXCEPTION;
}

WEB_OP(CSSStyleSheet, deleteRule) {
    return may_modify(w) ? sheet_delete(w, w->a[0].u) : JS_EXCEPTION;
}

WEB_OP(CSSStyleSheet, removeRule) {
    return may_modify(w) ? sheet_delete(w, w->a[0].u) : JS_EXCEPTION;
}

WEB_OP(CSSStyleSheet, addRule) {
    if (!may_modify(w))
        return JS_EXCEPTION;
    Str text =
        arena_printf(&w->ar, STR_FMT " { " STR_FMT " }", STR_ARG(w->a[0].s), STR_ARG(w->a[1].s));
    return js_is_exception(
               sheet_insert(w, text, w->a[2].has ? w->a[2].u : (u32)sheet_nrules(SHEET->sheet)))
               ? JS_EXCEPTION
               : js_int(-1);
}

WEB_OP(CSSGroupingRule, insertRule) {
    const char* exc = NULL;
    int n           = rule_nchildren(RULE);
    if (w->a[1].u > (u32)n)
        return web_fail(w, "IndexSizeError",
                        "the index %u must be less than or equal to the length of the rule list.",
                        w->a[1].u);
    int r = rule_insert(RULE, w->a[0].s, (int)w->a[1].u, &exc);
    if (r < 0)
        return insert_error(w, exc);
    touched(w);
    return js_int(r);
}

WEB_OP(CSSGroupingRule, deleteRule) {
    const char* exc = NULL;
    if (w->a[0].u > INT32_MAX || !rule_remove(RULE, (int)w->a[0].u, &exc))
        return web_fail(w, exc ? exc : "IndexSizeError",
                        "the index %u is greater than the length of the rule list.", w->a[0].u);
    touched(w);
    return JS_UNDEFINED;
}

/**
 * Return the text of the rule between its at-keyword and block, such as the selector.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue prelude(WCall* w) {
    Buf b = {0};
    rule_prelude(RULE, &b);
    return text_of(w, &b);
}

#define STYLE(I, D)                                                                                \
    WEB_GET(I, style) { return web_rule_style(((WebObj*)w->self)->w, w->this_val, RULE, WI_##D); }
STYLE(CSSStyleRule, CSSStyleProperties)
STYLE(CSSKeyframeRule, CSSStyleProperties)
STYLE(CSSNestedDeclarations, CSSStyleProperties)
STYLE(CSSPageRule, CSSPageDescriptors)
STYLE(CSSFontFaceRule, CSSFontFaceDescriptors)
STYLE(CSSMarginRule, CSSStyleProperties)
STYLE(CSSPositionTryRule, CSSPositionTryDescriptors)

WEB_GET(CSSPositionTryRule, name) { return prelude(w); }

WEB_GET(CSSStyleRule, selectorText) { return prelude(w); }

WEB_SET(CSSStyleRule, selectorText) {
    if (rule_set_prelude(RULE, w->a[0].s))
        touched(w);
    return JS_UNDEFINED;
}

WEB_GET(CSSPageRule, selectorText) { return prelude(w); }

WEB_SET(CSSPageRule, selectorText) {
    if (rule_set_prelude(RULE, w->a[0].s))
        touched(w);
    return JS_UNDEFINED;
}

WEB_GET(CSSMarginRule, name) { return field(w, RF_NAME, JS_NULL); }

WEB_GET(CSSConditionRule, conditionText) { return prelude(w); }

/**
 * Tell script whether an attached rule's condition is true for the page now.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue matches(WCall* w) {
    MediaEnv env;
    return js_bool(attached(RULE) && web_media_env(((WebObj*)w->self)->w, &env) &&
                   rule_condition_true(RULE, &env));
}

WEB_GET(CSSMediaRule, matches) { return matches(w); }

WEB_GET(CSSSupportsRule, matches) { return matches(w); }

WEB_GET(CSSContainerRule, containerName) { return field(w, RF_NAME, JS_NULL); }

WEB_GET(CSSContainerRule, conditions) {
    static const char key;
    JSContext* cx = w->w->cx;
    JSValue a     = *web_same(w->w, w->self, WI_CSSContainerRule, &key);
    if (a)
        return a;
    a = js_array(cx, NULL, 0);
    for (int i = 0; i < rule_nconditions(RULE); i++) {
        Buf q          = {0};
        const Str name = rule_condition_at(RULE, i, &q);
        JSValue o      = js_object(cx);
        js_set(cx, o, S("name"), web_str(w->w, name.n ? name : S("")));
        js_set(cx, o, S("query"), web_str(w->w, q.n ? buf_str(&q) : S("")));
        buf_free(&q);
        js_array_push(cx, a, o);
    }
    js_call(cx, js_get(cx, js_get(cx, js_global(cx), S("Object")), S("freeze")), JS_UNDEFINED, 1,
            &a);
    return *web_same(w->w, w->self, WI_CSSContainerRule, &key) = a;
}

WEB_GET(CSSContainerRule, containerQuery) { return field(w, RF_QUERY, JS_NULL); }

WEB_GET(CSSKeyframesRule, name) { return prelude(w); }

WEB_SET(CSSKeyframesRule, name) {
    if (rule_set_prelude(RULE, w->a[0].s))
        touched(w);
    return JS_UNDEFINED;
}

WEB_GET(CSSKeyframesRule, cssRules) { return rule_list(w); }

WEB_GET(CSSKeyframesRule, length) { return js_int(rule_nchildren(RULE)); }

/**
 * Return the number of keyframes.
 * @param w (Web*)
 * @param self (void*)
 * @return (u32)
 */
static u32 frames_length(Web* w, void* self) { return (u32)rule_nchildren(((RuleObj*)self)->rule); }

/**
 * Return the object of the i-th keyframe, or JS_EMPTY past the end.
 * @param w (Web*)
 * @param self (void*)
 * @param i (u32)
 * @return (JSValue)
 */
static JSValue frames_item(Web* w, void* self, u32 i) {
    RuleObj* o = self;
    Rule* k    = i <= INT32_MAX ? rule_child(o->rule, (int)i) : NULL;
    return k ? web_rule_js(o->sheet, k) : JS_EMPTY;
}

static const WebLegacy frames_legacy = {.length = frames_length, .item = frames_item};
WEB_CLASS(CSSKeyframesRule, .trace = rule_trace, .legacy = &frames_legacy);

WEB_OP(CSSKeyframesRule, appendRule) {
    const char* exc;
    if (rule_insert(RULE, w->a[0].s, rule_nchildren(RULE), &exc) >= 0)
        touched(w);
    return JS_UNDEFINED;
}

WEB_OP(CSSKeyframesRule, deleteRule) {
    const char* exc;
    int i = rule_find_key(RULE, w->a[0].s);
    if (i >= 0 && rule_remove(RULE, i, &exc))
        touched(w);
    return JS_UNDEFINED;
}

WEB_OP(CSSKeyframesRule, findRule) {
    int i = rule_find_key(RULE, w->a[0].s);
    return i < 0 ? JS_NULL : rule_js(w, rule_child(RULE, i));
}

WEB_GET(CSSKeyframeRule, keyText) { return prelude(w); }

WEB_SET(CSSKeyframeRule, keyText) {
    if (!rule_set_prelude(RULE, w->a[0].s))
        return web_fail(w, "SyntaxError", "The key '" STR_FMT "' is invalid and cannot be parsed",
                        STR_ARG(w->a[0].s));
    touched(w);
    return JS_UNDEFINED;
}

WEB_GET(CSSNamespaceRule, namespaceURI) { return field(w, RF_URL, JS_NULL); }

WEB_GET(CSSNamespaceRule, prefix) { return field(w, RF_NAME, JS_NULL); }

WEB_GET(CSSLayerBlockRule, name) { return field(w, RF_NAME, JS_NULL); }

WEB_GET(CSSLayerStatementRule, nameList) {
    static const char key;
    JSValue at = *web_same(w->w, w->self, WI_CSSLayerStatementRule, &key);
    if (at)
        return at;
    JSValue a = js_array(w->cx, NULL, 0);
    for (int i = 0; rule_layer_name(RULE, i).p; i++)
        js_array_push(w->cx, a, web_str(w->w, rule_layer_name(RULE, i)));
    a                                                               = web_frozen(w->w, a);
    return *web_same(w->w, w->self, WI_CSSLayerStatementRule, &key) = a;
}

WEB_GET(CSSViewTransitionRule, navigation) {
    Buf b = {0};
    decls_get(rule_decls(RULE), S("navigation"), &b);
    return text_of(w, &b);
}

WEB_GET(CSSViewTransitionRule, types) {
    static const char key;
    JSValue at = *web_same(w->w, w->self, WI_CSSViewTransitionRule, &key);
    if (at)
        return at;
    JSValue a = js_array(w->cx, NULL, 0);
    Buf b     = {0};
    decls_get(rule_decls(RULE), S("types"), &b);
    size_t i = 0;
    for (Atom t; (t = css_next_ident(buf_str(&b), &i));)
        js_array_push(w->cx, a, web_str(w->w, atom_str(t)));
    buf_free(&b);
    a                                                               = web_frozen(w->w, a);
    return *web_same(w->w, w->self, WI_CSSViewTransitionRule, &key) = a;
}

WEB_GET(CSSPropertyRule, name) { return field(w, RF_NAME, JS_NULL); }

WEB_GET(CSSPropertyRule, syntax) { return field(w, RF_SYNTAX, web_str(w->w, S("*"))); }

WEB_GET(CSSPropertyRule, inherits) { return js_bool(rule_property_inherits(RULE)); }

WEB_GET(CSSPropertyRule, initialValue) { return field(w, RF_INITIAL, JS_NULL); }

WEB_GET(CSSScopeRule, start) { return field(w, RF_START, JS_NULL); }

WEB_GET(CSSScopeRule, end) { return field(w, RF_END, JS_NULL); }

WEB_GET(CSSImportRule, href) { return field(w, RF_URL, JS_NULL); }

WEB_GET(CSSImportRule, layerName) { return field(w, RF_LAYER, JS_NULL); }

WEB_GET(CSSImportRule, supportsText) { return field(w, RF_SUPPORTS, JS_NULL); }

WEB_GET(CSSImportRule, styleSheet) {
    static const char key;
    RuleObj* r = w->self;
    Sheet* s   = rule_import(r->rule);
    if (!s)
        return JS_NULL;
    JSValue at  = *web_same(w->w, r, WI_CSSImportRule, &key);
    SheetObj* o = at ? web_unwrap(at, WI_CSSStyleSheet) : NULL;
    if (o && o->sheet == s)
        return at;
    at                                                = web_sheet_js(r->o.w, s, 0, w->this_val);
    return *web_same(w->w, r, WI_CSSImportRule, &key) = at;
}

/**
 * Return a descriptor of the rule as a string, "" when it is not set.
 * @param w (WCall*)
 * @param d (const char*)
 * @return (JSValue)
 */
static JSValue desc_get(WCall* w, const char* d) {
    Buf b = {0};
    decls_get(rule_decls(RULE), str_c(d), &b);
    return text_of(w, &b);
}

/**
 * Set a descriptor of the rule; an empty or invalid value changes nothing.
 * @param w (WCall*)
 * @param d (const char*)
 * @return (JSValue)
 */
static JSValue desc_set(WCall* w, const char* d) {
    if (w->a[0].s.n && decls_set(rule_decls(RULE), str_c(d), w->a[0].s, false))
        touched(w);
    return JS_UNDEFINED;
}

#define COUNTER(attr, name)                                                                        \
    WEB_GET(CSSCounterStyleRule, attr) { return desc_get(w, name); }                               \
    WEB_SET(CSSCounterStyleRule, attr) { return desc_set(w, name); }
COUNTER(system, "system")
COUNTER(symbols, "symbols")
COUNTER(additiveSymbols, "additive-symbols")
COUNTER(negative, "negative")
COUNTER(prefix, "prefix")
COUNTER(suffix, "suffix")
COUNTER(range, "range")
COUNTER(pad, "pad")
COUNTER(speakAs, "speak-as")
COUNTER(fallback, "fallback")

WEB_GET(CSSFontPaletteValuesRule, name) { return prelude(w); }

WEB_GET(CSSFontPaletteValuesRule, fontFamily) { return desc_get(w, "font-family"); }

WEB_GET(CSSFontPaletteValuesRule, basePalette) { return desc_get(w, "base-palette"); }

WEB_GET(CSSFontPaletteValuesRule, overrideColors) { return desc_get(w, "override-colors"); }

WEB_GET(CSSFontFeatureValuesRule, fontFamily) { return prelude(w); }

WEB_SET(CSSFontFeatureValuesRule, fontFamily) {
    if (rule_set_prelude(RULE, w->a[0].s))
        touched(w);
    return JS_UNDEFINED;
}

typedef struct FeatureMap {
    WebObj o;
    JSValue rule, map;
    int block;
} FeatureMap;

#define FEATURES ((FeatureMap*)w->self)

/**
 * Return the @font-feature-values rule a map belongs to.
 * @param m (const FeatureMap*)
 * @return (Rule*)
 */
static Rule* map_rule(const FeatureMap* m) {
    return ((RuleObj*)web_unwrap(m->rule, WI_CSSRule))->rule;
}

/**
 * Call the method op of a JS Map.
 * @param w (Web*)
 * @param map (JSValue)
 * @param op (const char*)
 * @param n (int)
 * @param a (JSValue*)
 * @return (JSValue)
 */
static JSValue map_call(Web* w, JSValue map, const char* op, int n, JSValue* a) {
    return js_call(w->cx, js_get(w->cx, map, str_c(op)), map, n, a);
}

/**
 * Create a JS array of n numbers.
 * @param w (Web*)
 * @param v (const u32*)
 * @param n (int)
 * @return (JSValue)
 */
static JSValue numbers(Web* w, const u32* v, int n) {
    JSValue a = js_array(w->cx, NULL, 0);
    for (int i = 0; i < n; i++)
        js_array_push(w->cx, a, js_number(v[i]));
    return a;
}

/**
 * Made once: only this object changes the rule's features.
 * @param self (void*)
 * @return (JSValue*)
 */
static JSValue* features_backing(void* self) {
    FeatureMap* m = self;
    if (m->map)
        return &m->map;
    Web* w  = m->o.w;
    m->map  = js_map_new(w->cx, false);
    Rule* r = map_rule(m);
    for (int i = 0; i < rule_nfeatures(r); i++) {
        const u32* v;
        int block, n;
        const Str name = rule_feature(r, i, &block, &v, &n);
        if (block == m->block)
            js_map_put(w->cx, m->map, web_str(w, name), numbers(w, v, n));
    }
    return &m->map;
}

/**
 * After delete() or clear() on the map: remove the same features from the rule.
 * @param w (Web*)
 * @param self (void*)
 * @return (void)
 */
static void features_changed(Web* w, void* self) {
    FeatureMap* m = self;
    Rule* r       = map_rule(m);
    for (int i = rule_nfeatures(r) - 1; i >= 0; i--) {
        const u32* v;
        int block, n;
        const Str name = rule_feature(r, i, &block, &v, &n);
        if (block == m->block &&
            map_call(w, m->map, "has", 1, (JSValue[]){web_str(w, name)}) != JS_TRUE)
            rule_feature_set(r, block, name, NULL, 0);
    }
    web_sheet_touched(w, NULL);
}

/**
 * Mark the rule object and the backing Map.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void features_trace(JSTracer* t, void* p) {
    js_trace(t, ((FeatureMap*)p)->rule);
    js_trace(t, ((FeatureMap*)p)->map);
}

WEB_CLASS(CSSFontFeatureValuesMap, .trace = features_trace, .backing = features_backing,
          .backing_changed = features_changed);

WEB_OP(CSSFontFeatureValuesMap, set) {
    static const int most[] = {1, 1, 1, 1, 2, 64, 1};
    FeatureMap* m           = FEATURES;
    u32 one = w->a[1].u, *v = &one;
    int n = 1;
    if (w->a[1].kind == WT_SEQ) {
        n = (int)w->a[1].seq.n;
        v = arena_array(&w->ar, u32, n + 1);
        for (int i = 0; i < n; i++)
            v[i] = w->a[1].seq.v[i].u;
    }
    if (n < 1 || n > most[m->block])
        return web_fail(w, "InvalidAccessError", "%d values are not allowed here.", n);
    JSValue* map = features_backing(m);
    map_call(w->w, *map, "set", 2, (JSValue[]){web_str(w->w, w->a[0].s), numbers(w->w, v, n)});
    rule_feature_set(map_rule(m), m->block, w->a[0].s, v, n);
    web_sheet_touched(w->w, NULL);
    return JS_UNDEFINED;
}

/**
 * Return the map for one block of features, the same object every time.
 * @param w (WCall*)
 * @param block (int)
 * @return (JSValue)
 */
static JSValue features(WCall* w, int block) {
    static const char keys[7];
    JSValue at = *web_same(w->w, w->self, WI_CSSFontFeatureValuesRule, &keys[block]);
    if (at)
        return at;
    FeatureMap* m = web_obj_new(w->w, WI_CSSFontFeatureValuesMap, sizeof *m);
    m->rule       = w->this_val;
    m->block      = block;
    return *web_same(w->w, w->self, WI_CSSFontFeatureValuesRule, &keys[block]) = m->o.self;
}

WEB_GET(CSSFontFeatureValuesRule, swash) { return features(w, 0); }

WEB_GET(CSSFontFeatureValuesRule, stylistic) { return features(w, 1); }

WEB_GET(CSSFontFeatureValuesRule, ornaments) { return features(w, 2); }

WEB_GET(CSSFontFeatureValuesRule, annotation) { return features(w, 3); }

WEB_GET(CSSFontFeatureValuesRule, characterVariant) { return features(w, 4); }

WEB_GET(CSSFontFeatureValuesRule, styleset) { return features(w, 5); }

WEB_GET(CSSCounterStyleRule, name) { return prelude(w); }

WEB_SET(CSSCounterStyleRule, name) {
    if (rule_set_prelude(RULE, w->a[0].s))
        touched(w);
    return JS_UNDEFINED;
}

typedef struct MediaObj {
    WebObj o;
    JSValue owner;
} MediaObj;

/**
 * Append the serialized media queries of a sheet or rule object.
 * @param owner (JSValue)
 * @param out (Buf*)
 * @return (void)
 */
static void media_text(JSValue owner, Buf* out) {
    SheetObj* s = web_unwrap(owner, WI_CSSStyleSheet);
    if (s) {
        Str m = sheet_media(s->sheet);
        if (m.n)
            media_serialize(m, out);
        return;
    }
    Rule* r = ((RuleObj*)web_unwrap(owner, WI_CSSRule))->rule;
    if (rule_type(r) == RULE_IMPORT)
        rule_field(r, RF_MEDIA, out);
    else
        rule_prelude(r, out);
}

/**
 * Replace the media queries of a sheet or rule object.
 * @param owner (JSValue)
 * @param text (Str)
 * @return (void)
 */
static void media_set(JSValue owner, Str text) {
    WebObj* o = web_unwrap(owner, WI_CSSStyleSheet);
    if (o)
        sheet_set_media(((SheetObj*)o)->sheet, text);
    else {
        o       = web_unwrap(owner, WI_CSSRule);
        Rule* r = ((RuleObj*)o)->rule;
        if (rule_type(r) == RULE_IMPORT)
            rule_set_import_media(r, text);
        else
            rule_set_prelude(r, text);
    }
    web_sheet_touched(o->w, NULL);
}

/**
 * Split a serialized media list at its commas, all of which separate queries; stores up to cap.
 * @param s (Str)
 * @param out (Str*)
 * @param cap (u32)
 * @return (u32)
 */
static u32 split(Str s, Str* out, u32 cap) {
    u32 n = 0;
    while (s.n) {
        ptrdiff_t c = str_find_ch(s, ',');
        Str q       = str_trim(c < 0 ? s : str_sub(s, 0, (size_t)c));
        if (n < cap)
            out[n] = q;
        n++;
        if (c < 0)
            break;
        s = str_sub(s, (size_t)c + 1, s.n);
    }
    return n;
}

/**
 * Return the number of media queries.
 * @param w (Web*)
 * @param self (void*)
 * @return (u32)
 */
static u32 media_length(Web* w, void* self) {
    Buf b = {0};
    media_text(((MediaObj*)self)->owner, &b);
    u32 n = b.n ? split(buf_str(&b), NULL, 0) : 0;
    buf_free(&b);
    return n;
}

/**
 * Return the i-th media query as a string, or JS_EMPTY past the end.
 * @param w (Web*)
 * @param self (void*)
 * @param i (u32)
 * @return (JSValue)
 */
static JSValue media_item(Web* w, void* self, u32 i) {
    Buf b     = {0};
    JSValue v = JS_EMPTY;
    media_text(((MediaObj*)self)->owner, &b);
    u32 n = b.n ? split(buf_str(&b), NULL, 0) : 0;
    if (i < n) {
        Str* q = xcalloc(n, sizeof *q);
        split(buf_str(&b), q, n);
        v = web_str(w, q[i]);
        free(q);
    }
    buf_free(&b);
    return v;
}

static const WebLegacy media_legacy = {.length = media_length, .item = media_item};
WEB_CLASS(MediaList, .trace = owner_trace, .legacy = &media_legacy);
#define MEDIA (((MediaObj*)w->self)->owner)

/**
 * Create the MediaList of the sheet or rule in `this`.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue media_new(WCall* w) {
    MediaObj* m = web_obj_new(((WebObj*)w->self)->w, WI_MediaList, sizeof *m);
    m->owner    = w->this_val;
    return m->o.self;
}

WEB_GET(StyleSheet, media) {
    RuleObj* r = SHEET->owner_rule ? web_unwrap(SHEET->owner_rule, WI_CSSRule) : NULL;
    return r ? js_get(w->cx, r->o.self, S("media")) : media_new(w);
}

WEB_GET(CSSMediaRule, media) { return media_new(w); }

WEB_GET(CSSImportRule, media) { return media_new(w); }

WEB_GET(MediaList, mediaText) {
    Buf b = {0};
    media_text(MEDIA, &b);
    return text_of(w, &b);
}

WEB_SET(MediaList, mediaText) {
    media_set(MEDIA, w->a[0].s);
    return JS_UNDEFINED;
}

WEB_GET(MediaList, length) { return js_number(media_length(w->w, w->self)); }

WEB_OP(MediaList, item) {
    JSValue v = media_item(w->w, w->self, w->a[0].u);
    return v ? v : JS_NULL;
}

/**
 * Implement appendMedium and deleteMedium; deleting a query that is not there throws.
 * @param w (WCall*)
 * @param add (bool)
 * @return (JSValue)
 */
static JSValue media_edit(WCall* w, bool add) {
    Buf now = {0}, one = {0}, next = {0};
    media_text(MEDIA, &now);
    media_serialize(w->a[0].s, &one);
    JSValue r = JS_UNDEFINED;
    if (one.n && split(buf_str(&one), NULL, 0) == 1) {
        u32 n    = now.n ? split(buf_str(&now), NULL, 0) : 0;
        Str* q   = xcalloc(n + 1, sizeof *q);
        bool hit = false;
        if (n)
            split(buf_str(&now), q, n);
        for (u32 i = 0; i < n; i++) {
            if (str_eq(q[i], buf_str(&one))) {
                hit = true;
                if (!add)
                    continue;
            }
            if (next.n)
                buf_puts(&next, S(", "));
            buf_puts(&next, q[i]);
        }
        if (add && !hit) {
            if (next.n)
                buf_puts(&next, S(", "));
            buf_puts(&next, buf_str(&one));
        }
        if (add ? !hit : hit)
            media_set(MEDIA, next.n ? buf_str(&next) : S(""));
        else if (!add)
            r = web_fail(w, "NotFoundError", "Failed to delete '" STR_FMT "'.", STR_ARG(w->a[0].s));
        free(q);
    }
    buf_free(&now);
    buf_free(&one);
    buf_free(&next);
    return r;
}

WEB_OP(MediaList, appendMedium) { return media_edit(w, true); }

WEB_OP(MediaList, deleteMedium) { return media_edit(w, false); }

WEB_CTOR(CSSStyleSheet) {
    const WVal* d = w->a[0].dict;
    Document* doc = w->w->doc;
    if (!doc)
        return web_fail(w, "NotAllowedError", "Can't create a stylesheet here.");
    Buf base = {0}, media = {0};
    const WVal *u = &d[WD_CSSStyleSheetInit_baseURL], *m = &d[WD_CSSStyleSheetInit_media];
    if (u->kind == WT_STR || u->kind == WT_USV) {
        if (!web_resolve_url(doc, u->s, &base)) {
            buf_free(&base);
            return web_fail(w, "NotAllowedError",
                            "Constructed style sheets must have a valid base URL");
        }
    } else
        buf_puts(&base, doc->base_url);
    if (m->kind == WT_IFACE)
        media_text(((MediaObj*)m->p)->owner, &media);
    else if (m->has)
        buf_puts(&media, m->s);
    SheetObj* o = web_obj_new_ctor(w, sizeof *o);
    if (o) {
        o->sheet       = sheet_parse(S(""), buf_str(&base), ORIGIN_AUTHOR);
        o->constructed = true;
        o->doc         = web_wrap_node(w->w, &doc->n);
        if (media.n)
            sheet_set_media(o->sheet, buf_str(&media));
        if (d[WD_CSSStyleSheetInit_disabled].b)
            sheet_set_disabled(o->sheet, true);
    }
    buf_free(&base);
    buf_free(&media);
    return o ? o->o.self : JS_EXCEPTION;
}

/**
 * import ... with { type: "css" }: a constructed sheet.
 * @param w (Web*)
 * @param css (Str)
 * @param base (Str)
 * @return (JSValue)
 */
JSValue web_css_module(Web* w, Str css, Str base) {
    if (!w->doc) {
        js_throw_error(w->cx, JS_TYPE_ERROR, "\"css\" is not a valid module type here.");
        return JS_EXCEPTION;
    }
    SheetObj* o = web_obj_new(w, WI_CSSStyleSheet, sizeof *o);
    o->sheet    = sheet_parse(S(""), base, ORIGIN_AUTHOR);
    sheet_replace(o->sheet, css);
    o->constructed = true;
    o->doc         = web_wrap_node(w, &w->doc->n);
    return o->o.self;
}

/**
 * Tell whether replace() may run on the sheet now; throws otherwise.
 * @param w (WCall*)
 * @return (bool)
 */
static bool may_replace(WCall* w) {
    if (!SHEET->constructed) {
        web_fail(w, "NotAllowedError", "Can't call replace on non-constructed CSSStyleSheets.");
        return false;
    }
    if (SHEET->busy) {
        web_fail(w, "NotAllowedError", "Can't modify stylesheets while replace() is in progress");
        return false;
    }
    return true;
}

WEB_OP(CSSStyleSheet, replaceSync) {
    if (!may_replace(w))
        return JS_EXCEPTION;
    sheet_replace(SHEET->sheet, w->a[0].s);
    web_sheet_touched(SHEET->o.w, SHEET->sheet);
    return JS_UNDEFINED;
}

/**
 * Task of replace(): parse text d[1] into sheet d[0] and resolve promise d[2].
 * @param w (Web*)
 * @param data (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void replace_task(Web* w, JSValue data, void* ud) {
    JSValue self = js_get_index(w->cx, data, 0);
    SheetObj* s  = web_unwrap(self, WI_CSSStyleSheet);
    if (!s)
        return;
    sheet_replace(s->sheet, js_str_atomic(w->cx, js_get_index(w->cx, data, 1)));
    s->busy = false;
    web_sheet_touched(s->o.w, s->sheet);
    js_resolve(w->cx, js_get_index(w->cx, data, 2), self);
}

WEB_OP(CSSStyleSheet, replace) {
    if (!may_replace(w))
        return JS_EXCEPTION;
    SHEET->busy = true;
    JSValue p = js_promise_new(w->cx), data[3] = {w->this_val, web_str(w->w, w->a[0].s), p};
    web_post_task(w->w, replace_task, js_array(w->cx, data, 3), NULL, 0);
    return p;
}

typedef struct SheetList {
    WebObj o;
    JSValue owner;
} SheetList;

/**
 * Return the realm whose page shows the list's document or shadow root *scope, or NULL.
 * @param self (void*)
 * @param scope (Node**)
 * @return (Web*)
 */
static Web* list_page(void* self, Node** scope) {
    Node* n = web_unwrap_node(((SheetList*)self)->owner);
    Web* w  = n ? web_of_node(n) : NULL;
    *scope  = n;
    return w && !w->dead && w->page && w->doc == n->doc && n->in_document ? w : NULL;
}

/**
 * Return the number of sheets in the scope of the list.
 * @param w (Web*)
 * @param self (void*)
 * @return (u32)
 */
static u32 sheets_length(Web* w, void* self) {
    Node* n;
    Web* x = list_page(self, &n);
    return x ? (u32)page_sheets(x->page, n, NULL, 0) : 0;
}

/**
 * Return the object of the i-th sheet, or JS_EMPTY past the end.
 * @param w (Web*)
 * @param self (void*)
 * @param i (u32)
 * @return (JSValue)
 */
static JSValue sheets_item(Web* w, void* self, u32 i) {
    Node* n;
    Web* x = list_page(self, &n);
    int c  = x ? page_sheets(x->page, n, NULL, 0) : 0;
    if (i >= (u32)c)
        return JS_EMPTY;
    Sheet** s = xcalloc((size_t)c, sizeof *s);
    page_sheets(x->page, n, s, c);
    Element* e = page_sheet_owner(x->page, s[i]);
    free(s);
    return e ? sheet_of_owner(e) : JS_EMPTY;
}

static const WebLegacy sheets_legacy = {.length = sheets_length, .item = sheets_item};
WEB_CLASS(StyleSheetList, .trace = owner_trace, .legacy = &sheets_legacy);

WEB_GET(StyleSheetList, length) { return js_number(sheets_length(w->w, w->self)); }

WEB_OP(StyleSheetList, item) {
    JSValue v = sheets_item(w->w, w->self, w->a[0].u);
    return v ? v : JS_NULL;
}

WEB_GET(DocumentOrShadowRoot, styleSheets) {
    SheetList* l = web_obj_new(web_of_node(NODE), WI_StyleSheetList, sizeof *l);
    l->owner     = w->this_val;
    return l->o.self;
}

WEB_GET(LinkStyle, sheet) { return is_el(NODE) ? sheet_of_owner(ELEM) : JS_NULL; }

/**
 * Return the sheet object of the <style> a call is about, or NULL while it has none.
 * @param w (WCall*)
 * @return (SheetObj*)
 */
static SheetObj* style_sheet(WCall* w) {
    JSValue at = sheet_of_owner(ELEM);
    return at == JS_NULL ? NULL : web_unwrap(at, WI_CSSStyleSheet);
}

/**
 * Tell whether the sheet of a <style> is disabled; one without a sheet is not.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue style_disabled(WCall* w) {
    SheetObj* s = style_sheet(w);
    return js_bool(s && sheet_disabled(s->sheet));
}

/**
 * Turn the sheet of a <style> off or on; without a sheet nothing happens.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue style_disable(WCall* w) {
    SheetObj* s = style_sheet(w);
    if (s) {
        sheet_set_disabled(s->sheet, w->a[0].b);
        web_sheet_touched(s->o.w, s->sheet);
    }
    return JS_UNDEFINED;
}

WEB_GET(HTMLStyleElement, disabled) { return style_disabled(w); }

WEB_SET(HTMLStyleElement, disabled) { return style_disable(w); }

WEB_GET(SVGStyleElement, disabled) { return style_disabled(w); }

WEB_SET(SVGStyleElement, disabled) { return style_disable(w); }

static const char adopted_target, adopted_proxy;

/**
 * Tell whether v is a constructed sheet of root's document; throws otherwise.
 * @param cx (JSContext*)
 * @param root (Node*)
 * @param v (JSValue)
 * @param what (const char*)
 * @return (bool)
 */
static bool adoptable(JSContext* cx, Node* root, JSValue v, const char* what) {
    SheetObj* s = web_unwrap(v, WI_CSSStyleSheet);
    if (!s) {
        js_throw_error(cx, JS_TYPE_ERROR,
                       "Failed to %s: Failed to convert value to 'CSSStyleSheet'.", what);
        return false;
    }
    if (!s->constructed) {
        web_throw_dom(cx, "NotAllowedError", "Can't adopt non-constructed stylesheets.");
        return false;
    }
    if (web_unwrap_node(s->doc) != &root->doc->n) {
        web_throw_dom(cx, "NotAllowedError",
                      "Sharing constructed stylesheets in multiple documents is not allowed");
        return false;
    }
    return true;
}

/**
 * Hand the sheets in arr to the page as the adopted sheets of root.
 * @param root (Node*)
 * @param arr (JSValue)
 * @return (void)
 */
static void adopted_apply(Node* root, JSValue arr) {
    Web* w = web_of_node(root);
    if (!w || w->dead || !w->page || w->doc != root->doc)
        return;
    VEC(Sheet*) v = {0};
    for (i64 i = 0, n = js_length(w->cx, arr); i < n; i++) {
        SheetObj* s = web_unwrap(js_get_index(w->cx, arr, (u32)i), WI_CSSStyleSheet);
        if (s)
            vec_push(&v, s->sheet);
    }
    page_set_adopted_sheets(w->page, root, v.p, (int)v.n);
    vec_free(&v);
}

enum { TRAP_SET, TRAP_DELETE, TRAP_DEFINE };

/**
 * Read a property key as an array index; false for any other key.
 * @param cx (JSContext*)
 * @param key (JSValue)
 * @param i (u32*)
 * @return (bool)
 */
static bool array_index(JSContext* cx, JSValue key, u32* i) {
    if (js_is_int(key) && js_as_int(key) >= 0) {
        *i = (u32)js_as_int(key);
        return true;
    }
    if (!js_is_string(key))
        return false;
    Str s = js_str_atomic(cx, key);
    u64 n = 0;
    if (!s.n || s.n > 9 || (s.n > 1 && s.p[0] == '0'))
        return false;
    for (size_t k = 0; k < s.n; k++) {
        if (!ch_digit(s.p[k]))
            return false;
        n = n * 10 + (u64)(s.p[k] - '0');
    }
    *i = (u32)n;
    return true;
}

/**
 * Set the length of the array behind adoptedStyleSheets and tell the page.
 * @param cx (JSContext*)
 * @param root (Node*)
 * @param arr (JSValue)
 * @param n (u32)
 * @return (JSValue)
 */
static JSValue adopted_truncate(JSContext* cx, Node* root, JSValue arr, u32 n) {
    js_set(cx, arr, S("length"), js_number(n));
    adopted_apply(root, arr);
    return JS_TRUE;
}

/**
 * Delete a property of adoptedStyleSheets that is neither an index nor "length".
 * @param cx (JSContext*)
 * @param arr (JSValue)
 * @param key (JSValue)
 * @return (JSValue)
 */
static JSValue adopted_delete(JSContext* cx, JSValue arr, JSValue key) {
    Arena a = {0};
    Str k   = js_is_string(key) ? js_to_str(cx, key, &a) : (Str){0};
    bool ok = !k.p || js_delete(cx, arr, k);
    arena_free(&a);
    return js_bool(ok);
}

/**
 * Tell whether desc fits the attributes that an index, or "length", of adoptedStyleSheets has.
 * @param cx (JSContext*)
 * @param desc (JSValue)
 * @param length (bool)
 * @return (bool)
 */
static bool adopted_descriptor_ok(JSContext* cx, JSValue desc, bool length) {
    static const char* const flags[] = {"configurable", "enumerable", "writable"};
    if (js_has(cx, desc, S("get")) > 0 || js_has(cx, desc, S("set")) > 0)
        return false;
    for (int k = 0; k < 3; k++)
        if (js_has(cx, desc, str_c(flags[k])) > 0 &&
            js_to_bool(cx, js_get(cx, desc, str_c(flags[k]))) != !(length && k < 2))
            return false;
    return true;
}

/**
 * Proxy trap of adoptedStyleSheets for set, delete and define; magic is TRAP_*.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue adopted_trap(JSCall* c) {
    JSContext* cx = c->cx;
    JSValue arr = js_argn(c, 0), key = js_argn(c, 1), v = js_argn(c, 2);
    Node* root = web_unwrap_node(js_closure_get(c->callee, 0));
    if (!root)
        return JS_FALSE;
    i64 len = js_length(cx, arr);
    u32 i, n;
    bool index  = array_index(cx, key, &i),
         length = js_is_string(key) && str_eq(js_str_atomic(cx, key), S("length"));
    if (c->magic == TRAP_DELETE) {
        if (length)
            return JS_FALSE;
        if (!index)
            return adopted_delete(cx, arr, key);
        return i >= len ? JS_TRUE : i != len - 1 ? JS_FALSE : adopted_truncate(cx, root, arr, i);
    }
    if (c->magic == TRAP_DEFINE) {
        if (!index && !length) {
            JSValue args[3] = {arr, key, v}, reflect = js_get(cx, js_global(cx), S("Reflect"));
            return js_call(cx, js_get(cx, reflect, S("defineProperty")), reflect, 3, args);
        }
        if (!adopted_descriptor_ok(cx, v, length))
            return JS_FALSE;
        if (js_has(cx, v, S("value")) <= 0)
            return JS_TRUE;
        v = js_get(cx, v, S("value"));
        if (js_is_exception(v))
            return v;
    }
    if (length) {
        if (!js_to_u32(cx, v, &n))
            return JS_EXCEPTION;
        return n > len ? JS_FALSE : adopted_truncate(cx, root, arr, n);
    }
    if (!index)
        return js_bool(js_set_v(cx, arr, key, v));
    if (i > len)
        return JS_FALSE;
    if (!adoptable(cx, root, v, "set an indexed property [0] on 'ObservableArray'"))
        return JS_EXCEPTION;
    js_set_index(cx, arr, i, v);
    adopted_apply(root, arr);
    return JS_TRUE;
}

/**
 * Return the array behind root.adoptedStyleSheets, emptied when root changed document.
 * @param w (Web*)
 * @param root (Node*)
 * @return (JSValue)
 */
static JSValue adopted_target_of(Web* w, Node* root) {
    static const char owner_doc;
    JSValue doc = web_wrap_node(w, &root->doc->n),
            arr = *web_same(w, root, WI_Node, &adopted_target);
    if (!arr) {
        arr                                          = js_array(w->cx, NULL, 0);
        *web_same(w, root, WI_Node, &adopted_target) = arr;
        *web_same(w, root, WI_Node, &owner_doc)      = doc;
    } else if (*web_same(w, root, WI_Node, &owner_doc) != doc) {
        js_set(w->cx, arr, S("length"), js_int(0));
        *web_same(w, root, WI_Node, &owner_doc) = doc;
    }
    return arr;
}

/**
 * Bring the array of one world up to what the page and its other worlds have adopted.
 * @param w (Web*)
 * @param root (Node*)
 * @param arr (JSValue)
 * @return (void)
 */
static void adopted_sync(Web* w, Node* root, JSValue arr) {
    Web* home = w->home ? w->home : w;
    if (!home->worlds.n || home->dead || !home->page || home->doc != root->doc)
        return;
    Sheet* now[256];
    const int n = MIN(page_adopted_sheets(home->page, root, now, 256), 256);
    JSValue all = js_array(w->cx, NULL, 0);
    for (int i = 0; i < n; i++) {
        JSValue v = 0;
        for (i64 k = 0, len = js_length(w->cx, arr); k < len && !v; k++) {
            JSValue at        = js_get_index(w->cx, arr, (u32)k);
            const SheetObj* s = web_unwrap(at, WI_CSSStyleSheet);
            v                 = s && s->sheet == now[i] ? at : 0;
        }
        if (!v) {
            v              = web_sheet_js(w, now[i], 0, 0);
            SheetObj* s    = web_unwrap(v, WI_CSSStyleSheet);
            s->constructed = true;
            s->doc         = web_wrap_node(w, &root->doc->n);
        }
        js_array_push(w->cx, all, v);
    }
    js_set(w->cx, arr, S("length"), js_int(0));
    for (int i = 0; i < n; i++)
        js_array_push(w->cx, arr, js_get_index(w->cx, all, (u32)i));
}

WEB_GET(DocumentOrShadowRoot, adoptedStyleSheets) {
    Web* x        = web_of_node(NODE);
    JSContext* cx = x->cx;
    JSValue arr = adopted_target_of(x, NODE), at = *web_same(x, NODE, WI_Node, &adopted_proxy);
    adopted_sync(x, NODE, arr);
    if (at)
        return at;
    JSValue h = js_object_proto(cx, JS_NULL), args[2] = {arr, h};
    js_set(cx, h, S("set"), js_closure(cx, S("set"), adopted_trap, 4, TRAP_SET, &w->this_val, 1));
    js_set(cx, h, S("deleteProperty"),
           js_closure(cx, S("deleteProperty"), adopted_trap, 2, TRAP_DELETE, &w->this_val, 1));
    js_set(cx, h, S("defineProperty"),
           js_closure(cx, S("defineProperty"), adopted_trap, 3, TRAP_DEFINE, &w->this_val, 1));
    at = js_construct(cx, js_get(cx, js_global(cx), S("Proxy")), 2, args);
    if (js_is_exception(at))
        return at;
    return *web_same(x, NODE, WI_Node, &adopted_proxy) = at;
}

WEB_SET(DocumentOrShadowRoot, adoptedStyleSheets) {
    Web* x  = web_of_node(NODE);
    WSeq in = w->a[0].seq;
    for (u32 i = 0; i < in.n; i++)
        if (!adoptable(w->cx, NODE, in.v[i].v, "set the 'adoptedStyleSheets' property"))
            return JS_EXCEPTION;
    JSValue arr = adopted_target_of(x, NODE);
    js_set(x->cx, arr, S("length"), js_int(0));
    for (u32 i = 0; i < in.n; i++)
        js_array_push(x->cx, arr, in.v[i].v);
    adopted_apply(NODE, arr);
    return JS_UNDEFINED;
}

typedef struct Mql {
    WebTarget t;
    Str media;
    bool last;
} Mql;

#define MQL ((Mql*)w->self)

/**
 * Free the query text.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void mql_finalize(JSRuntime* rt, void* p) { free((char*)((Mql*)p)->media.p); }

WEB_CLASS(MediaQueryList, .finalize = mql_finalize);

/**
 * Fill in what media queries are tested against; false (and defaults) without a page.
 * @param w (Web*)
 * @param env (MediaEnv*)
 * @return (bool)
 */
bool web_media_env(Web* w, MediaEnv* env) {
    *env = (MediaEnv){
        .width = 800, .height = 600, .dpr = 1, .hover = true, .fine_pointer = true, .page_zoom = 1};
    if (w->dead || !w->page)
        return false;
    if (page_parent(w->page))
        page_update_rendering(page_parent(w->page));
    StyleEngine* se = page_style(w->page);
    if (se)
        *env = *style_env(se);
    return true;
}

/**
 * Tell whether the media query list matches now.
 * @param m (Mql*)
 * @return (bool)
 */
static bool mql_matches(Mql* m) {
    MediaEnv env;
    return web_media_env(m->t.o.w, &env) && media_matches(m->media, &env);
}

WEB_OP(Window, matchMedia) {
    Mql* m = web_obj_new(w->w, WI_MediaQueryList, sizeof *m);
    Buf b  = {0};
    media_serialize(w->a[0].s, &b);
    m->media = (Str){str_dupz(b.n ? buf_str(&b) : S("")), b.n};
    buf_free(&b);
    m->last = mql_matches(m);
    return m->t.o.self;
}

WEB_GET(MediaQueryList, media) { return web_str(w->w, MQL->media); }

WEB_GET(MediaQueryList, matches) { return js_bool(mql_matches(MQL)); }

/**
 * Implement addListener and removeListener with the EventTarget method how.
 * @param w (WCall*)
 * @param how (Str)
 * @return (JSValue)
 */
static JSValue mql_listen(WCall* w, Str how) {
    if (js_is_nullish(w->a[0].v))
        return JS_UNDEFINED;
    JSValue args[2] = {web_str(w->w, S("change")), w->a[0].v}, et = web_proto(w->w, WI_EventTarget);
    return js_is_exception(js_call(w->cx, js_get(w->cx, et, how), w->this_val, 2, args))
               ? JS_EXCEPTION
               : JS_UNDEFINED;
}

WEB_OP(MediaQueryList, addListener) { return mql_listen(w, S("addEventListener")); }

WEB_OP(MediaQueryList, removeListener) { return mql_listen(w, S("removeEventListener")); }

/**
 * "Evaluate media queries and report changes". Lists with listeners are in w->keep, see
 * web_target_observed.
 * @param w (Web*)
 * @return (void)
 */
void web_own_media_update(Web* w) {
    if (w->dead)
        return;
    JSValue run = 0;
    for (size_t i = w->keep.n; i-- > 0;)
        if (w->keep.p[i]->iface == WI_MediaQueryList) {
            Mql* m = (Mql*)w->keep.p[i];
            if (!m->t.ls.n) {
                web_unkeep(w, m);
                continue;
            }
            bool now = mql_matches(m);
            if (now == m->last)
                continue;
            m->last = now;
            if (!run)
                run = js_array(w->cx, NULL, 0);
            js_array_push(w->cx, run, m->t.o.self);
        }
    for (i64 i = run ? js_length(w->cx, run) : 0; i-- > 0 && !w->dead;) {
        JSValue o = js_get_index(w->cx, run, (u32)i);
        Mql* m    = web_unwrap(o, WI_MediaQueryList);
        if (!m)
            continue;
        WebEvent* e = web_event_new(w, WI_MediaQueryListEvent, S("change"), (EventInit){0});
        web_event_set(e, "media", web_str(w, m->media));
        web_event_set(e, "matches", js_bool(m->last));
        web_dispatch(w, o, e);
    }
}
