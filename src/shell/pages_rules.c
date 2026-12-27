#include "filter.h"
#include "pages_priv.h"
#include "window_priv.h"
#include "os.h"
#include <limits.h>

#define PART "rules"
#define RULES_MAX (256u << 10)

enum { FAULTS_SHOWN = 20 };

static const CRule looks[] = {
    R(SEL(CLASS("rules")), D(font, PX(12), SLASH, NUM(1.6), KW(ui_monospace), COMMA, KW(monospace)),
      D(display, KW(block)), D(width, PCT(100)), D(height, PX(150)), D(resize, KW(vertical)),
      D(padding, PX(9), PX(11)), D(border, PX(1), KW(solid), LD(0xcfcfd6, 0x4a4a50)),
      D(border_radius, PX(8)), D(background_color, LD(0xffffff, 0x252528)), D(color, KW(inherit))),
    R(SEL(CLASS("save")), D(font, KW(inherit)), D(font_size, PX(13)), D(border, NUM(0)),
      D(margin, PX(10), PX(0), PX(4))),
    R(SEL(CLASS("filter"), CHILD, TAG(code)), D(overflow_wrap, KW(anywhere)),
      D(flex, NUM(1), NUM(1), PX(200))),
    R(SEL(CLASS("filter"), CHILD, CLASS("bad")), D(color, LD(0xb3261e, 0xff8a80)),
      D(font_size, PX(13))),
};

static bool g_unsaved;

/**
 * Give a page of ours the look of the field and of the lines below it.
 * @param o (Doc*) before page_head
 * @return (void)
 */
void rules_style(Doc* o) {
    o->more  = looks;
    o->nmore = ARRAY_LEN(looks);
}

/**
 * Say what is wrong with a rule.
 * @param fault (FilterFault) not FAULT_NONE
 * @param part (Str) the option it is about
 * @param out (Buf*)
 * @return (void)
 */
static void fault_words(FilterFault fault, Str part, Buf* out) {
    static const char* const words[] = {
        [FAULT_SHORT]    = "Too short: it would match nearly every address",
        [FAULT_REGEX]    = "This regular expression is not valid",
        [FAULT_SPACE]    = "An address has no spaces",
        [FAULT_SELECTOR] = "This selector is not valid",
        [FAULT_SITE]     = "The site is missing in front of ##",
        [FAULT_KIND]     = "This browser does not know this kind of rule",
    };
    if (fault == FAULT_OPTION)
        buf_printf(out, tr("Not understood: " STR_FMT), STR_ARG(str_sub(part, 0, 80)));
    else
        buf_puts(out, tr_text(str_c(words[fault])));
}

/**
 * List the lines that are not used, each with what is wrong with it.
 * @param o (Doc*)
 * @param rules (Str)
 * @return (void)
 */
static void put_faults(Doc* o, Str rules) {
    Buf b      = {0};
    size_t bad = 0;
    for (size_t at = 0, line = 1; at < rules.n; line++) {
        const Str rest      = str_sub(rules, at, rules.n);
        const ptrdiff_t end = str_find_ch(rest, '\n');
        const Str rule      = str_sub(rest, 0, end < 0 ? rest.n : (size_t)end);
        Str part;
        at += rule.n + 1;
        const FilterFault fault = filter_fault(rule, &part);
        if (!fault || ++bad > FAULTS_SHOWN)
            continue;
        Element* row = add(o->main, T_div, "filter");
        b.n          = 0;
        buf_printf(&b, tr("Line %zu"), line);
        say(row, T_span, "sub", buf_str(&b));
        node_append(&add(row, T_code, NULL)->n, text_new(o->d, str_sub(str_trim(rule), 0, 200)));
        b.n = 0;
        fault_words(fault, part, &b);
        say(row, T_span, "bad", buf_str(&b));
    }
    if (bad > FAULTS_SHOWN) {
        b.n = 0;
        buf_printf(&b, tr("%zu more lines are not understood"), bad - FAULTS_SHOWN);
        say(o->main, T_p, "sub", buf_str(&b));
    }
    buf_free(&b);
}

/**
 * Append the field with the user's own rules to the settings.
 * @param o (Doc*)
 * @return (void)
 */
void rules_settings(Doc* o) {
    char path[PATH_MAX];
    Buf rules = {0};
    if (!lists_path(path, OWN_RULES))
        return;
    file_read(path, &rules);
    el_set(say(o->main, T_h2, NULL, S("Your own rules")), A_id, S(PART));
    Element* form = add(o->main, T_form, NULL);
    el_set(form, A_action, S("about:settings#" PART));
    act_form(form);
    Element* field = add(form, T_textarea, "rules");
    el_set(field, A_name, S("ownrules"));
    el_set(field, ATOM("aria-label"), tr_text(S("Your own rules")));
    el_set(field, ATOM("spellcheck"), S("false"));
    el_set(field, A_placeholder, S("||ads.example^\nshop.example##.banner"));
    node_append(&field->n, text_new(o->d, buf_str(&rules)));
    say(form, T_button, "btn save", S("Save Rules"));
    if (g_unsaved)
        say(o->main, T_p, "sub", S("The rules could not be saved."));
    g_unsaved = false;
    say(o->main, T_p, "sub",
        S("One a line, as filter lists have them. ||ads.example^ blocks a host everywhere, "
          "@@||cdn.example^ lets one through, and shop.example##.banner hides a part of one site. "
          "Open pages follow when you reload them."));
    put_faults(o, buf_str(&rules));
    buf_free(&rules);
}

/**
 * Save the rules that were sent from the settings.
 * @param q (const Query*)
 * @return (void)
 */
void rules_action(const Query* q) {
    const Str sent = query_get(q, "ownrules");
    if (!sent.p)
        return;
    Buf b = {0};
    for (size_t i = 0; i < sent.n; i++)
        if (sent.p[i] != '\r')
            buf_putc(&b, sent.p[i]);
    const Str text = str_trim(buf_str(&b));
    g_unsaved      = text.n > RULES_MAX || !lists_write_own(text);
    buf_free(&b);
}
