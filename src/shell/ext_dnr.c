#include "ext.h"
#include "window_priv.h"
#include <stdio.h>
#include <stdlib.h>

enum { STATIC_MAX = 330000, OWN_MAX = 30000, SESSION_MAX = 5000, SETS_ON_MAX = 50 };

/**
 * Find a rule set of an extension.
 * @param e (const Ext*)
 * @param id (Str)
 * @return (size_t) SIZE_MAX when there is none
 */
static size_t set_find(const Ext* e, Str id) {
    for (size_t i = 0; i < e->rules.n; i++)
        if (str_eq(e->m->rulesets.p[i].id, id))
            return i;
    return SIZE_MAX;
}

/**
 * Switch the rule sets of a list on or off.
 * @param e (Ext*)
 * @param list (const Json*)
 * @param on (bool)
 * @param dry (bool) only look whether all of them exist
 * @return (bool)
 */
static bool sets_switch(Ext* e, const Json* list, bool on, bool dry) {
    for (const Json* x = list && list->type == JSON_ARRAY ? list->child : NULL; x; x = x->next) {
        const size_t i = set_find(e, x->text);
        if (i == SIZE_MAX)
            return false;
        if (!dry)
            e->rules.p[i].on = on;
    }
    return true;
}

/**
 * declarativeNetRequest.updateEnabledRulesets({disableRulesetIds, enableRulesetIds}).
 * @param c (ExtCall*)
 * @return (void)
 */
static void sets_update(ExtCall* c) {
    const Json* off = json_get(call_arg(c, 0), "disableRulesetIds");
    const Json* on  = json_get(call_arg(c, 0), "enableRulesetIds");
    size_t n        = 0;
    if (!sets_switch(c->e, off, false, true) || !sets_switch(c->e, on, true, true)) {
        call_fail(c, "Invalid ruleset id.");
        return;
    }
    VEC(bool) was = {0};
    for (size_t i = 0; i < c->e->rules.n; i++)
        vec_push(&was, c->e->rules.p[i].on);
    sets_switch(c->e, off, false, false);
    sets_switch(c->e, on, true, false);
    for (size_t i = 0; i < c->e->rules.n; i++)
        n += c->e->rules.p[i].on;
    if (n > SETS_ON_MAX) {
        for (size_t i = 0; i < c->e->rules.n; i++)
            c->e->rules.p[i].on = was.p[i];
        call_fail(c, "The number of enabled static rulesets exceeds the enabled ruleset count "
                     "limit.");
    } else {
        ext_rules_ready(c->e);
        ext_save(c->e);
        call_done(c, S(""));
    }
    vec_free(&was);
}

/**
 * declarativeNetRequest.getEnabledRulesets().
 * @param c (ExtCall*)
 * @return (void)
 */
static void sets_get(ExtCall* c) {
    Buf b = {0};
    buf_putc(&b, '[');
    for (size_t i = 0; i < c->e->rules.n; i++)
        if (c->e->rules.p[i].on) {
            buf_puts(&b, b.n > 1 ? S(",") : S(""));
            json_quote(&b, c->e->m->rulesets.p[i].id);
        }
    buf_putc(&b, ']');
    call_done(c, buf_str(&b));
    buf_free(&b);
}

/**
 * Compare two numbers, for qsort and bsearch.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_number(const void* a, const void* b) {
    const f64 x = *(const f64*)a, y = *(const f64*)b;
    return x < y ? -1 : x > y;
}

typedef VEC(f64) Numbers;

/**
 * Read a list of numbers and sort it.
 * @param list (const Json*)
 * @param out (Numbers*)
 * @return (void)
 */
static void numbers_read(const Json* list, Numbers* out) {
    for (const Json* x = list && list->type == JSON_ARRAY ? list->child : NULL; x; x = x->next)
        vec_push(out, x->number);
    if (out->n)
        qsort(out->p, out->n, sizeof *out->p, by_number);
}

/**
 * Tell whether a sorted list has a number.
 * @param l (const Numbers*)
 * @param v (f64)
 * @return (bool)
 */
static bool number_in(const Numbers* l, f64 v) {
    return l->n && bsearch(&v, l->p, l->n, sizeof v, by_number);
}

/**
 * declarativeNetRequest.updateDynamicRules and updateSessionRules({addRules, removeRuleIds}).
 * @param c (ExtCall*)
 * @return (void)
 */
static void rules_update(ExtCall* c) {
    const bool session = str_ends(c->name, S("SessionRules"));
    ExtOwnRules* own   = session ? &c->e->session : &c->e->dynamic;
    const Json* add    = json_get(call_arg(c, 0), "addRules");
    Numbers off        = {0};
    Arena a            = {0};
    Buf all = {0}, why = {0};
    size_t n       = 0;
    const char* no = NULL;
    numbers_read(json_get(call_arg(c, 0), "removeRuleIds"), &off);
    const Json* old = own->json ? json_parse(&a, str_c(own->json)) : NULL;
    buf_putc(&all, '[');
    for (int part = 0; part < 2; part++)
        for (const Json* x = part ? (add && add->type == JSON_ARRAY ? add->child : NULL)
                                  : (old ? old->child : NULL);
             x; x          = x->next) {
            if (!part && number_in(&off, json_num(x, "id", 0)))
                continue;
            buf_puts(&all, n++ ? S(",") : S(""));
            buf_puts(&all, x->raw);
        }
    buf_putc(&all, ']');
    if (n > (session ? SESSION_MAX : OWN_MAX))
        no = "Rule count exceeded.";
    else
        no = ext_own_rules(c->e, own, buf_str(&all), &why);
    if (no)
        call_fail(c, "%s", no);
    else
        call_done(c, S(""));
    buf_free(&all);
    buf_free(&why);
    vec_free(&off);
    arena_free(&a);
}

/**
 * declarativeNetRequest.getDynamicRules and getSessionRules({ruleIds}).
 * @param c (ExtCall*)
 * @return (void)
 */
static void rules_get(ExtCall* c) {
    const ExtOwnRules* own = str_ends(c->name, S("SessionRules")) ? &c->e->session : &c->e->dynamic;
    const Json* ids        = json_get(call_arg(c, 0), "ruleIds");
    if (!ids || !own->json) {
        call_done(c, own->json ? str_c(own->json) : S("[]"));
        return;
    }
    Numbers want = {0};
    Arena a      = {0};
    Buf b        = {0};
    numbers_read(ids, &want);
    const Json* all = json_parse(&a, str_c(own->json));
    buf_putc(&b, '[');
    for (const Json* x = all ? all->child : NULL; x; x = x->next)
        if (number_in(&want, json_num(x, "id", 0))) {
            buf_puts(&b, b.n > 1 ? S(",") : S(""));
            buf_puts(&b, x->raw);
        }
    buf_putc(&b, ']');
    call_done(c, buf_str(&b));
    vec_free(&want);
    arena_free(&a);
    buf_free(&b);
}

/**
 * declarativeNetRequest.updateStaticRules({rulesetId, disableRuleIds, enableRuleIds}).
 * @param c (ExtCall*)
 * @return (void)
 */
static void static_update(ExtCall* c) {
    const Json* o  = call_arg(c, 0);
    const size_t i = set_find(c->e, json_text(o, "rulesetId"));
    Numbers off = {0}, on = {0};
    if (i == SIZE_MAX) {
        call_fail(c, "Invalid ruleset id.");
        return;
    }
    ExtRuleFile* f = &c->e->rules.p[i];
    numbers_read(json_get(o, "disableRuleIds"), &off);
    numbers_read(json_get(o, "enableRuleIds"), &on);
    for (size_t k = f->off.n; k-- > 0;)
        if (number_in(&on, f->off.p[k]) || number_in(&off, f->off.p[k]))
            vec_remove(&f->off, k);
    for (size_t k = 0; k < off.n && f->off.n < 5000; k++)
        if (off.p[k] >= 1 && off.p[k] < 4294967295.0)
            vec_push(&f->off, (u32)off.p[k]);
    ext_rules_ready(c->e);
    ext_save(c->e);
    vec_free(&off);
    vec_free(&on);
    call_done(c, S(""));
}

/**
 * declarativeNetRequest.getDisabledRuleIds({rulesetId}).
 * @param c (ExtCall*)
 * @return (void)
 */
static void static_get(ExtCall* c) {
    const size_t i = set_find(c->e, json_text(call_arg(c, 0), "rulesetId"));
    Buf b          = {0};
    if (i == SIZE_MAX) {
        call_fail(c, "Invalid ruleset id.");
        return;
    }
    buf_putc(&b, '[');
    for (size_t k = 0; k < c->e->rules.p[i].off.n; k++)
        buf_printf(&b, "%s%u", k ? "," : "", c->e->rules.p[i].off.p[k]);
    buf_putc(&b, ']');
    call_done(c, buf_str(&b));
    buf_free(&b);
}

/**
 * declarativeNetRequest.getAvailableStaticRuleCount().
 * @param c (ExtCall*)
 * @return (void)
 */
static void static_left(ExtCall* c) {
    int n = 0;
    char text[16];
    for (size_t i = 0; i < c->e->rules.n; i++)
        n += c->e->rules.p[i].r ? rules_count(c->e->rules.p[i].r) : 0;
    snprintf(text, sizeof text, "%d", MAX(STATIC_MAX - n, 0));
    call_done(c, str_c(text));
}

/**
 * declarativeNetRequest.isRegexSupported({regex, isCaseSensitive}).
 * @param c (ExtCall*)
 * @return (void)
 */
static void regex_supported(ExtCall* c) {
    const Json* o = call_arg(c, 0);
    call_done(c, rules_regex_ok(json_text(o, "regex"), !json_true(o, "isCaseSensitive"))
                     ? S("{\"isSupported\":true}")
                     : S("{\"isSupported\":false,\"reason\":\"syntaxError\"}"));
}

/**
 * declarativeNetRequest.setExtensionActionOptions({displayActionCountAsBadgeText}).
 * @param c (ExtCall*)
 * @return (void)
 */
static void action_options(ExtCall* c) {
    const Json* show = json_get(call_arg(c, 0), "displayActionCountAsBadgeText");
    if (show)
        c->e->counts = json_true(call_arg(c, 0), "displayActionCountAsBadgeText");
    ext_save(c->e);
    ext_changed();
    call_done(c, S(""));
}

/**
 * declarativeNetRequest.getMatchedRules(): which rules matched where is not kept.
 * @param c (ExtCall*)
 * @return (void)
 */
static void rules_matched(ExtCall* c) { call_done(c, S("{\"rulesMatchedInfo\":[]}")); }

/**
 * webRequest.handlerBehaviorChanged(): nothing here remembers what listeners said.
 * @param c (ExtCall*)
 * @return (void)
 */
static void behavior_changed(ExtCall* c) { call_done(c, S("")); }

#define DNR (EPB(DNR) | EPB(DNR_HOSTS))

const ExtApiRow api_net[] = {
    {"declarativeNetRequest.updateEnabledRulesets", DNR, false, sets_update},
    {"declarativeNetRequest.getEnabledRulesets", DNR, false, sets_get},
    {"declarativeNetRequest.updateDynamicRules", DNR, false, rules_update},
    {"declarativeNetRequest.updateSessionRules", DNR, false, rules_update},
    {"declarativeNetRequest.getDynamicRules", DNR, false, rules_get},
    {"declarativeNetRequest.getSessionRules", DNR, false, rules_get},
    {"declarativeNetRequest.updateStaticRules", DNR, false, static_update},
    {"declarativeNetRequest.getDisabledRuleIds", DNR, false, static_get},
    {"declarativeNetRequest.getAvailableStaticRuleCount", DNR, false, static_left},
    {"declarativeNetRequest.isRegexSupported", DNR, false, regex_supported},
    {"declarativeNetRequest.setExtensionActionOptions", DNR, false, action_options},
    {"declarativeNetRequest.getMatchedRules", DNR | EPB(DNR_FEEDBACK), false, rules_matched},
    {"webRequest.handlerBehaviorChanged", EPB(WEB_REQUEST), false, behavior_changed},
    {NULL, 0, false, NULL},
};
