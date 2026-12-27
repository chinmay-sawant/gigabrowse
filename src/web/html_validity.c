#include "forms.h"
#include "regexp.h"
#include "../engine/controls.h"

/**
 * Return the days from 1970-01-01 to a Gregorian date; m counts from 1.
 * @param y (i64)
 * @param m (int)
 * @param d (int)
 * @return (i64)
 */
static i64 days_of(i64 y, int m, int d) {
    y -= m <= 2;
    i64 era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400,
        doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

/**
 * Split days since 1970-01-01 into year, month from 1 and day.
 * @param z (i64)
 * @param y (i64*)
 * @param m (int*)
 * @param d (int*)
 * @return (void)
 */
static void date_of(i64 z, i64* y, int* m, int* d) {
    z += 719468;
    i64 era = (z >= 0 ? z : z - 146096) / 146097, doe = z - era * 146097,
        yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365,
        doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y = yoe + era * 400 + (*m <= 2);
}

/**
 * Read digits at *i, saturating above 10^9; false when there are none.
 * @param s (Str)
 * @param i (size_t*)
 * @param v (i64*)
 * @return (bool)
 */
static bool num_at(Str s, size_t* i, i64* v) {
    size_t from = *i;
    *v          = 0;
    while (*i < s.n && ch_digit(s.p[*i])) {
        if (*v < 1000000000)
            *v = *v * 10 + (s.p[*i] - '0');
        ++*i;
    }
    return *i > from;
}

/**
 * Step over the character c at *i; false when another one is there.
 * @param s (Str)
 * @param i (size_t*)
 * @param c (char)
 * @return (bool)
 */
static bool lit_at(Str s, size_t* i, char c) {
    if (*i >= s.n || s.p[*i] != c)
        return false;
    ++*i;
    return true;
}

/**
 * Read hh:mm[:ss[.fff]] at *i as milliseconds.
 * @param s (Str)
 * @param i (size_t*)
 * @param out (f64*)
 * @return (bool)
 */
static bool time_ms(Str s, size_t* i, f64* out) {
    i64 h, m, sec = 0, f = 0;
    if (!num_at(s, i, &h) || !lit_at(s, i, ':') || !num_at(s, i, &m))
        return false;
    if (lit_at(s, i, ':') && num_at(s, i, &sec) && lit_at(s, i, '.')) {
        size_t from = *i;
        if (!num_at(s, i, &f))
            return false;
        for (size_t k = *i - from; k < 3; k++)
            f *= 10;
    }
    *out = (f64)(((h * 60 + m) * 60 + sec) * 1000 + f);
    return true;
}

/**
 * Parse a date, and a time after it if asked, into milliseconds since 1970; false when invalid.
 * @param s (Str)
 * @param with_time (bool)
 * @param out (f64*)
 * @return (bool)
 */
static bool date_ms(Str s, bool with_time, f64* out) {
    size_t i = 0;
    i64 y, m, d;
    f64 ms = 0;
    if (!num_at(s, &i, &y) || !lit_at(s, &i, '-') || !num_at(s, &i, &m) || !lit_at(s, &i, '-') ||
        !num_at(s, &i, &d) || m < 1 || m > 12)
        return false;
    *out = (f64)days_of(y, (int)m, (int)d) * 86400000;
    if (with_time && ((!lit_at(s, &i, 'T') && !lit_at(s, &i, ' ')) || !time_ms(s, &i, &ms)))
        return false;
    *out += ms;
    return true;
}

/**
 * Convert a sanitized value to its number, see forms.h; false when it is not one.
 * @param t (ControlType)
 * @param s (Str)
 * @param out (f64*)
 * @return (bool)
 */
bool web_input_number(ControlType t, Str s, f64* out) {
    size_t i = 0;
    i64 y, m, d;
    switch (t) {
    case CTL_NUMBER:
    case CTL_RANGE:
        return valid_number(s, out);
    case CTL_TIME:
        return s.n && time_ms(s, &i, out);
    case CTL_MONTH:
        if (!num_at(s, &i, &y) || !lit_at(s, &i, '-') || !num_at(s, &i, &m))
            return false;
        *out = (f64)((y - 1970) * 12 + m - 1);
        return true;
    case CTL_WEEK: {
        if (!num_at(s, &i, &y) || !lit_at(s, &i, '-') || !lit_at(s, &i, 'W') || !num_at(s, &i, &d))
            return false;
        i64 jan4 = days_of(y, 1, 4), monday = jan4 - ((jan4 + 3) % 7 + 7) % 7;
        *out = (f64)((monday + (d - 1) * 7) * 86400000);
        return true;
    }
    case CTL_DATE:
    case CTL_DATETIME:
        return date_ms(s, t == CTL_DATETIME, out);
    default:
        return false;
    }
}

/**
 * Append a time of day given in ms, with seconds and fraction only when not zero.
 * @param out (Buf*)
 * @param ms (i64)
 * @return (void)
 */
static void put_time(Buf* out, i64 ms) {
    buf_printf(out, "%02d:%02d", (int)(ms / 3600000), (int)(ms / 60000 % 60));
    if (ms % 60000)
        buf_printf(out, ":%02d", (int)(ms / 1000 % 60));
    if (ms % 1000) {
        char b[8];
        snprintf(b, sizeof b, ".%03d", (int)(ms % 1000));
        size_t n = strlen(b);
        while (b[n - 1] == '0')
            n--;
        buf_put(out, b, n);
    }
}

/**
 * Append the value string for a number of web_input_number(); false when out of range.
 * @param t (ControlType)
 * @param v (f64)
 * @param out (Buf*)
 * @return (bool)
 */
bool web_input_string(ControlType t, f64 v, Buf* out) {
    if (!isfinite(v))
        return false;
    if (t == CTL_NUMBER || t == CTL_RANGE) {
        number_put(v, out);
        return true;
    }
    if (fabs(v) > 8.64e15)
        return false;
    i64 y;
    int m, d;
    if (t == CTL_MONTH) {
        i64 k = (i64)floor(v) + 1970 * 12;
        if (k < 12 || k > 275760LL * 12 + 8)
            return false;
        buf_printf(out, "%04d-%02d", (int)(k / 12), (int)(k % 12) + 1);
        return true;
    }
    i64 ms = (i64)floor(v), day = ms >= 0 ? ms / 86400000 : -((-ms + 86399999) / 86400000),
        rest = ms - day * 86400000;
    if (t == CTL_TIME) {
        put_time(out, rest);
        return true;
    }
    if (t == CTL_WEEK) {
        i64 thu = day - ((day + 3) % 7 + 7) % 7 + 3;
        date_of(thu, &y, &m, &d);
        if (y < 1)
            return false;
        buf_printf(out, "%04d-W%02d", (int)y, (int)((thu - days_of(y, 1, 1)) / 7) + 1);
        return true;
    }
    date_of(day, &y, &m, &d);
    if (y < 1 || y > 275760 || (t != CTL_DATE && t != CTL_DATETIME))
        return false;
    buf_printf(out, "%04d-%02d-%02d", (int)y, m, d);
    if (t == CTL_DATETIME) {
        buf_putc(out, 'T');
        put_time(out, rest);
    }
    return true;
}

/**
 * Return what a step of 1 is worth in the numbers of web_input_number().
 * @param t (ControlType)
 * @return (f64)
 */
static f64 scale_of(ControlType t) {
    return t == CTL_DATE                        ? 86400000
           : t == CTL_WEEK                      ? 604800000
           : t == CTL_TIME || t == CTL_DATETIME ? 1000
                                                : 1;
}

/**
 * Parse an attribute as a value of the type; false unless it is a valid one.
 * @param t (ControlType)
 * @param e (const Element*)
 * @param s (Str)
 * @param out (f64*)
 * @return (bool)
 */
static bool good_number(ControlType t, const Element* e, Str s, f64* out) {
    if (!s.n)
        return false;
    Buf b = {0};
    bool ok;
    if (t == CTL_RANGE || t == CTL_NUMBER)
        ok = valid_number(s, out);
    else {
        control_sanitize(e, s, &b);
        ok = b.n && web_input_number(t, buf_str(&b), out);
    }
    buf_free(&b);
    return ok;
}

/**
 * Get the min or max of an input; a range has 0 and 100 by default. False: no limit.
 * @param e (const Element*)
 * @param t (ControlType)
 * @param max (bool)
 * @param out (f64*)
 * @return (bool)
 */
bool web_input_limit(const Element* e, ControlType t, bool max, f64* out) {
    if (good_number(t, e, el_get(e, max ? A_max : A_min), out))
        return true;
    if (t == CTL_RANGE) {
        *out = max ? 100 : 0;
        return true;
    }
    return false;
}

/**
 * Return the "allowed value step" in value units, 0 for any; base is the "step base".
 * @param e (const Element*)
 * @param t (ControlType)
 * @param base (f64*)
 * @return (f64)
 */
f64 web_input_step(const Element* e, ControlType t, f64* base) {
    f64 s, dflt = t == CTL_TIME || t == CTL_DATETIME ? 60 : 1;
    Str a = el_get(e, A_step);
    *base = t == CTL_WEEK ? -259200000 : 0;
    if (!good_number(t, e, el_get(e, A_min), base))
        good_number(t, e, el_get(e, A_value), base);
    if (str_ieq(a, S("any")))
        return 0;
    if (!web_parse_double(a, &s) || s <= 0)
        s = dflt;
    if (t == CTL_DATE || t == CTL_WEEK || t == CTL_MONTH)
        s = MAX(1, round(s));
    return s * scale_of(t);
}

/**
 * Tell whether e is a "submittable element".
 * @param e (const Element*)
 * @return (bool)
 */
bool web_is_submittable(const Element* e) {
    if (e->ns != NS_HTML)
        return false;
    return e->tag == T_button || e->tag == T_input || e->tag == T_select || e->tag == T_textarea ||
           web_ce_is_face(e);
}

/**
 * Tell whether e is a "candidate for constraint validation".
 * @param e (Element*)
 * @return (bool)
 */
bool web_will_validate(Element* e) {
    if (!web_is_submittable(e) || web_el_disabled(e))
        return false;
    ControlType t = control_type(e);
    if (t == CTL_HIDDEN || t == CTL_RESET || t == CTL_BUTTON)
        return false;
    if (el_has(e, A_readonly) && (t == CTL_NONE || t == CTL_TEXTAREA || el_is(&e->n, T_input)))
        return false;
    for (Node* p = e->n.parent; p; p = p->parent)
        if (el_is(p, T_datalist))
            return false;
    return true;
}

/**
 * Tell whether s is a "valid e-mail address".
 * @param s (Str)
 * @return (bool)
 */
static bool email_ok(Str s) {
    ptrdiff_t at = str_find_ch(s, '@');
    if (at <= 0)
        return false;
    for (size_t i = 0; i < (size_t)at; i++) {
        u8 c = (u8)s.p[i];
        if (!ch_alpha(c) && !ch_digit(c) && !(c && strchr(".!#$%&'*+/=?^_`{|}~-", c)))
            return false;
    }
    Str d = str_sub(s, (size_t)at + 1, s.n);
    for (;;) {
        ptrdiff_t dot = str_find_ch(d, '.');
        Str l         = dot < 0 ? d : str_sub(d, 0, (size_t)dot);
        if (!l.n || l.n > 63 || l.p[0] == '-' || l.p[l.n - 1] == '-')
            return false;
        for (size_t i = 0; i < l.n; i++)
            if (!ch_alpha((u8)l.p[i]) && !ch_digit((u8)l.p[i]) && l.p[i] != '-')
                return false;
        if (dot < 0)
            return true;
        d = str_sub(d, (size_t)dot + 1, d.n);
    }
}

/**
 * Call ok for each trimmed part between commas; false as soon as one call says so.
 * @param v (Str)
 * @param ok (bool (*)(Str, void*))
 * @param ud (void*)
 * @return (bool)
 */
static bool each_email(Str v, bool (*ok)(Str, void*), void* ud) {
    for (;;) {
        ptrdiff_t c = str_find_ch(v, ',');
        if (!ok(str_trim(c < 0 ? v : str_sub(v, 0, (size_t)c)), ud))
            return false;
        if (c < 0)
            return true;
        v = str_sub(v, (size_t)c + 1, v.n);
    }
}

/**
 * Adapt email_ok() to each_email().
 * @param s (Str)
 * @param ud (void*)
 * @return (bool)
 */
static bool email_cb(Str s, void* ud) { return email_ok(s); }

typedef struct Pattern {
    Regexp* re;
    f64 until;
} Pattern;

/**
 * Stop callback of the regexp: true once the time at ud has passed.
 * @param ud (void*)
 * @return (bool)
 */
static bool too_long(void* ud) { return now_ms() > *(f64*)ud; }

/**
 * Tell whether s matches the Pattern at ud; true also when the time ran out.
 * @param s (Str)
 * @param ud (void*)
 * @return (bool)
 */
static bool pattern_cb(Str s, void* ud) {
    Pattern* p = ud;
    u16 tmp[256], *u = s.n <= 256 ? tmp : xmalloc(s.n * sizeof *u);
    size_t n  = utf8_to_utf16(s, u);
    i32* caps = xcalloc((size_t)re_ngroups(p->re) * 2, sizeof *caps);
    int r     = re_exec(p->re, u, 2, n, 0, caps, too_long, &p->until);
    free(caps);
    if (u != tmp)
        free(u);
    return r != 0;
}

/**
 * Tell whether v, or each address when many, fits a pattern; an invalid pattern fits all.
 * @param pat (Str)
 * @param v (Str)
 * @param many (bool)
 * @return (bool)
 */
static bool pattern_ok(Str pat, Str v, bool many) {
    const char* err = NULL;
    static Str last;
    static Regexp* last_re;
    if (!last.p || !str_eq(last, pat)) {
        if (last_re)
            re_free(last_re);
        free((char*)last.p);
        last     = (Str){str_dupz(pat), pat.n};
        u16* u   = xmalloc((pat.n + 8) * sizeof *u);
        size_t n = utf8_to_utf16(pat, u);
        last_re  = re_compile(u, n, RE_SETS, &err);
        if (last_re) {
            re_free(last_re);
            static const char pre[] = "^(?:", post[] = ")$";
            memmove(u + 4, u, n * sizeof *u);
            for (int i = 0; i < 4; i++)
                u[i] = (u16)pre[i];
            for (int i = 0; i < 2; i++)
                u[n + 4 + (size_t)i] = (u16)post[i];
            last_re = re_compile(u, n + 6, RE_SETS, &err);
        }
        free(u);
    }
    if (!last_re)
        return true;
    Pattern p = {last_re, now_ms() + 200};
    return many ? each_email(v, pattern_cb, &p) : pattern_cb(v, &p);
}

/**
 * Tell whether a radio group has a required button but none that is checked.
 * @param e (Element*)
 * @return (bool)
 */
static bool group_missing(Element* e) {
    if (control_radio_checked(e))
        return false;
    if (el_has(e, A_required))
        return true;
    Str name = el_get(e, A_name);
    if (!name.n)
        return false;
    Element* form = web_form_owner(e);
    Node* root    = node_root(&e->n);
    for (Node* n = root; n; n = node_next(n, root))
        if (el_is(n, T_input) && el_has((Element*)n, A_required) &&
            control_type((Element*)n) == CTL_RADIO && str_eq(el_get((Element*)n, A_name), name) &&
            web_form_owner((Element*)n) == form)
            return true;
    return false;
}

/**
 * Tell whether a required select has nothing selected but its "placeholder label option".
 * @param s (Element*)
 * @return (bool)
 */
static bool select_missing(Element* s) {
    if (!el_has(s, A_required))
        return false;
    Element* first = select_next(s, NULL);
    i64 size;
    bool single = !el_has(s, A_multiple) && !(web_parse_long(el_get(s, A_size), &size) && size > 1);
    for (Element* o = first; o; o = select_next(s, o))
        if (option_selected(o) &&
            !(single && o == first && o->n.parent == &s->n && !control_value(o).n))
            return false;
    return true;
}

static const char custom_key;

/**
 * Return the message of setCustomValidity(), 0 when there is none.
 * @param e (Element*)
 * @return (JSValue)
 */
static JSValue custom_message(Element* e) {
    NodeX* x = nodex_get(&e->n);
    if (x)
        for (size_t i = 0; i < x->same.n; i++)
            if (x->same.p[i].key == &custom_key)
                return x->same.p[i].v;
    return 0;
}

/**
 * Check the type, pattern and length of a text control's value.
 * @param e (Element*)
 * @param t (ControlType)
 * @param v (Str) not empty
 * @return (u16) VF_* flags
 */
static u16 text_flags(Element* e, ControlType t, Str v) {
    u16 f     = 0;
    bool line = t >= CTL_TEXT && t <= CTL_PASSWORD, many = t == CTL_EMAIL && el_has(e, A_multiple);
    if (t == CTL_URL) {
        Url u;
        if (url_parse(v, NULL, &u))
            url_free(&u);
        else
            f |= VF_TYPE;
    }
    if (t == CTL_EMAIL && !(many ? each_email(v, email_cb, NULL) : email_ok(v)))
        f |= VF_TYPE;
    if (line && el_has(e, ATOM("pattern")) && !pattern_ok(el_get(e, ATOM("pattern")), v, many))
        f |= VF_PATTERN;
    if (control_of(e)->by_user && (line || t == CTL_TEXTAREA)) {
        i64 n, len = (i64)utf8_to_utf16_len(v);
        if (web_parse_long(el_get(e, A_maxlength), &n) && n >= 0 && len > n)
            f |= VF_LONG;
        if (web_parse_long(el_get(e, A_minlength), &n) && n >= 0 && len < n)
            f |= VF_SHORT;
    }
    return f;
}

/**
 * Check a value of a number, range or date control against min, max and step.
 * @param e (Element*)
 * @param t (ControlType)
 * @param x (f64)
 * @return (u16) VF_* flags
 */
static u16 number_flags(Element* e, ControlType t, f64 x) {
    u16 f = 0;
    f64 lo, hi, base;
    bool has_lo = web_input_limit(e, t, false, &lo), has_hi = web_input_limit(e, t, true, &hi);
    if (t == CTL_TIME && has_lo && has_hi && hi < lo) {
        if (x < lo && x > hi)
            f |= VF_UNDER | VF_OVER;
    } else {
        if (has_lo && x < lo)
            f |= VF_UNDER;
        if (has_hi && x > hi)
            f |= VF_OVER;
    }
    f64 st = web_input_step(e, t, &base);
    if (st > 0) {
        f64 k = (x - base) / st, off = fabs(k - round(k));
        if (off > 1e-9 * MAX(1, fabs(k)) && off * st > fabs(x) * 1e-15)
            f |= VF_STEP;
    }
    return f;
}

/**
 * Tell whether a select, radio button, checkbox or file input lacks a choice that it requires.
 * @param e (Element*)
 * @param t (ControlType)
 * @return (bool)
 */
static bool choice_missing(Element* e, ControlType t) {
    if (t == CTL_SELECT)
        return select_missing(e);
    if (t == CTL_RADIO)
        return group_missing(e);
    if (!el_has(e, A_required))
        return false;
    return t == CTL_CHECKBOX ? !control_checked(e) : !control_of(e)->files.n;
}

/**
 * Compute the VF_* flags of a control; 0 means valid.
 * @param e (Element*)
 * @return (u16)
 */
u16 web_validity(Element* e) {
    if (web_ce_is_face(e)) {
        WebInternals* i = web_internals(e);
        return i ? i->validity : 0;
    }
    u16 f         = custom_message(e) ? VF_CUSTOM : 0;
    ControlType t = control_type(e);
    if (t == CTL_SELECT || t == CTL_RADIO || t == CTL_CHECKBOX || t == CTL_FILE)
        return f | (choice_missing(e, t) ? VF_MISSING : 0);
    if (!control_is_text(t) && t != CTL_RANGE)
        return f;
    Str shown = control_value(e);
    if (!shown.n) {
        if (el_has(e, A_required) && t != CTL_RANGE && control_mutable(e))
            f |= VF_MISSING;
        if ((t == CTL_NUMBER || (t >= CTL_DATE && t <= CTL_DATETIME)) && control_shown(e).n)
            f |= VF_BAD;
        return f;
    }
    Buf copy = {0};
    buf_puts(&copy, shown);
    f64 x;
    f |= text_flags(e, t, buf_str(&copy));
    if (t >= CTL_DATE && t <= CTL_RANGE && web_input_number(t, buf_str(&copy), &x))
        f |= number_flags(e, t, x);
    buf_free(&copy);
    return f;
}

/**
 * Tell whether :in-range and :out-of-range can apply to an input type.
 * @param t (ControlType)
 * @return (bool)
 */
static bool labels_type(ControlType t) { return t >= CTL_DATE && t <= CTL_RANGE; }

/**
 * Answer a form pseudo-class: 1 or 0, or -1 when the caller has to decide itself.
 * @param ce (const Element*)
 * @param q (SelQuery)
 * @return (int)
 */
int web_control_query(const Element* ce, SelQuery q) {
    Element* e = (Element*)(uintptr_t)ce;
    if (q == SEL_Q_VALID || q == SEL_Q_INVALID) {
        bool ok = true;
        if (el_is(&e->n, T_form)) {
            Node* root = node_root(&e->n);
            for (Node* n = root; n && ok; n = node_next(n, root))
                if (is_el(n) && web_will_validate((Element*)n) && web_form_owner((Element*)n) == e)
                    ok = !web_validity((Element*)n);
        } else if (el_is(&e->n, T_fieldset)) {
            for (Node* n = e->n.first; n && ok; n = node_next(n, &e->n))
                if (is_el(n) && web_will_validate((Element*)n))
                    ok = !web_validity((Element*)n);
        } else if (!web_will_validate(e))
            return 0;
        else
            ok = !web_validity(e);
        return ok == (q == SEL_Q_VALID);
    }
    if (q == SEL_Q_IN_RANGE || q == SEL_Q_OUT_OF_RANGE) {
        ControlType t = control_type(e);
        f64 x;
        if (!labels_type(t) || !web_will_validate(e) ||
            !(web_input_limit(e, t, false, &x) || web_input_limit(e, t, true, &x)))
            return 0;
        return !(web_validity(e) & (VF_UNDER | VF_OVER)) == (q == SEL_Q_IN_RANGE);
    }
    if (q == SEL_Q_INDETERMINATE && control_type(e) == CTL_RADIO)
        return !control_radio_checked(e);
    return -1;
}

/**
 * Check one control and fire `invalid` when it fails; true means fine.
 * @param w (Web*)
 * @param e (Element*)
 * @return (bool)
 */
bool web_check_validity(Web* w, Element* e) {
    if (!web_will_validate(e) || !web_validity(e))
        return true;
    web_fire(web_of_node(&e->n), web_wrap_node(w, &e->n), S("invalid"),
             (EventInit){.cancelable = true});
    return false;
}

/**
 * Return what is wrong with a control: the custom text or one for the first failed constraint.
 * @param w (Web*)
 * @param e (Element*)
 * @param a (Arena*) for the text while it is put together
 * @return (JSValue) a string, "" when nothing is
 */
static JSValue message(Web* w, Element* e, Arena* a) {
    if (!web_will_validate(e))
        return web_str(w, S(""));
    u16 f         = web_validity(e);
    ControlType t = control_type(e);
    if (f & VF_CUSTOM)
        return custom_message(e);
    if (f & VF_BAD)
        return web_str(
            w,
            t == CTL_NUMBER
                ? S("Please enter a number.")
                : S("Please enter a valid value. The field is incomplete or has an invalid date."));
    if (f & VF_MISSING)
        return web_str(w, t == CTL_CHECKBOX ? S("Please check this box if you want to proceed.")
                          : t == CTL_RADIO  ? S("Please select one of these options.")
                          : t == CTL_SELECT ? S("Please select an item in the list.")
                          : t == CTL_FILE   ? S("Please select a file.")
                                            : S("Please fill out this field."));
    if (f & VF_TYPE)
        return web_str(w, t == CTL_URL ? S("Please enter a URL.")
                                       : S("Please enter an email address."));
    if (f & VF_PATTERN)
        return web_str(w, S("Please match the requested format."));
    Str v = control_value(e);
    if (f & VF_LONG)
        return web_str(w,
                       arena_printf(a,
                                    "Please shorten this text to " STR_FMT
                                    " characters or less (you are currently using %zu characters).",
                                    STR_ARG(el_get(e, A_maxlength)), utf8_to_utf16_len(v)));
    if (f & VF_SHORT)
        return web_str(w,
                       arena_printf(a,
                                    "Please lengthen this text to " STR_FMT
                                    " characters or more (you are currently using %zu characters).",
                                    STR_ARG(el_get(e, A_minlength)), utf8_to_utf16_len(v)));
    if (f & VF_UNDER)
        return web_str(w, arena_printf(a, "Value must be greater than or equal to " STR_FMT ".",
                                       STR_ARG(el_has(e, A_min) ? el_get(e, A_min) : S("0"))));
    if (f & VF_OVER)
        return web_str(w, arena_printf(a, "Value must be less than or equal to " STR_FMT ".",
                                       STR_ARG(el_has(e, A_max) ? el_get(e, A_max) : S("100"))));
    if (f & VF_STEP)
        return web_str(w, S("Please enter a valid value. The nearest valid values are on the "
                            "steps of this field."));
    return web_str(w, S(""));
}

/**
 * Focus an invalid field, scroll it into view and say there what is wrong; NULL and elements
 * without a page are ignored.
 * @param w (Web*)
 * @param e (Element*)
 * @return (void)
 */
static void report(Web* w, Element* e) {
    if (!e || !w->page || !e->n.in_document)
        return;
    page_update_rendering(w->page);
    Element* t = page_focus_target(w->page, e);
    if (t) {
        e->n.pins++;
        t->n.pins++;
        page_set_focus(w->page, t, true);
        if (w->page && e->n.in_document)
            page_scroll_into_view(w->page, e, S("nearest"), S("nearest"), false);
        if (w->page && t->n.in_document) {
            Arena a  = {0};
            Str text = js_to_str(w->cx, message(w, e, &a), &a), hint = el_get(e, A_title);
            if (hint.n && (web_validity(e) &
                           (VF_CUSTOM | VF_BAD | VF_MISSING | VF_TYPE | VF_PATTERN)) == VF_PATTERN)
                text = arena_printf(&a, STR_FMT "\n" STR_FMT, STR_ARG(text), STR_ARG(hint));
            page_tell_invalid(w->page, t, text);
            arena_free(&a);
        }
        t->n.pins--;
        e->n.pins--;
    }
}

/**
 * What is wrong with a control, for assistive technology.
 * @param e (Element*)
 * @param out (Buf*)
 * @return (void)
 */
void web_complaint(Element* e, Buf* out) {
    Web* w = web_of_node(&e->n);
    if (!w || w->dead)
        return;
    Arena a = {0};
    buf_puts(out, js_to_str(w->cx, message(w, e, &a), &a));
    arena_free(&a);
}

/**
 * Fire `invalid` at all bad controls of a form; report: focus the first one not handled.
 * @param w (Web*)
 * @param form (Element*)
 * @param rep (bool)
 * @return (bool)
 */
bool web_form_validate(Web* w, Element* form, bool rep) {
    JSValue bad = js_array(w->cx, NULL, 0);
    Node* root  = node_root(&form->n);
    u32 k       = 0;
    for (Node* n = root; n; n = node_next(n, root))
        if (is_el(n) && web_will_validate((Element*)n) && web_form_owner((Element*)n) == form &&
            web_validity((Element*)n)) {
            js_array_push(w->cx, bad, web_wrap_node(w, n));
            k++;
        }
    Element* first = NULL;
    for (u32 i = 0; i < k; i++) {
        JSValue v = js_get_index(w->cx, bad, i);
        if (web_fire(w, v, S("invalid"), (EventInit){.cancelable = true}) && !first)
            first = (Element*)web_unwrap_node(v);
        if (w->dead)
            return false;
    }
    if (rep)
        report(w, first);
    return !k;
}

/**
 * Return the VF_* flags of the element behind a ValidityState.
 * @param owner (JSValue)
 * @return (u16)
 */
static u16 node_flags(JSValue owner) {
    Node* n = web_unwrap_node(owner);
    return is_el(n) ? web_validity((Element*)n) : 0;
}

/**
 * Return the ValidityState of a control, the same object each time.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue validity(WCall* w) {
    static const char k;
    JSValue v = *web_same(w->w, ELEM, WI_Element, &k);
    if (v)
        return v;
    v = web_validity_state(w->w, w->this_val, node_flags);
    return *web_same(w->w, ELEM, WI_Element, &k) = v;
}

/**
 * reportValidity(): fire `invalid` and, unless prevented, focus the control.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue report_one(WCall* w) {
    Element* e = ELEM;
    if (!web_will_validate(e) || !web_validity(e))
        return JS_TRUE;
    if (web_fire(w->w, w->this_val, S("invalid"), (EventInit){.cancelable = true}))
        report(w->w, e);
    return JS_FALSE;
}

/**
 * setCustomValidity(): store the message with normalized newlines, "" clears it.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue set_custom(WCall* w) {
    Buf b = {0};
    Str s = w->a[0].s;
    for (size_t i = 0; i < s.n; i++)
        if (s.p[i] != '\r')
            buf_putc(&b, s.p[i]);
        else {
            buf_putc(&b, '\n');
            if (i + 1 < s.n && s.p[i + 1] == '\n')
                i++;
        }
    *web_state(w->w, ELEM, &custom_key) = b.n ? web_str(w->w, buf_str(&b)) : 0;
    buf_free(&b);
    if (control_hooks.changed && ELEM->n.in_document)
        control_hooks.changed(ELEM);
    return JS_UNDEFINED;
}

#define VALIDATED(I)                                                                               \
    WEB_GET(I, willValidate) { return js_bool(web_will_validate(ELEM)); }                          \
    WEB_GET(I, validity) { return validity(w); }                                                   \
    WEB_GET(I, validationMessage) { return message(w->w, ELEM, &w->ar); }                          \
    WEB_OP(I, checkValidity) { return js_bool(web_check_validity(w->w, ELEM)); }                   \
    WEB_OP(I, reportValidity) { return report_one(w); }                                            \
    WEB_OP(I, setCustomValidity) { return set_custom(w); }
VALIDATED(HTMLInputElement)
VALIDATED(HTMLButtonElement)
VALIDATED(HTMLSelectElement)
VALIDATED(HTMLTextAreaElement)
VALIDATED(HTMLOutputElement)
VALIDATED(HTMLFieldSetElement)
VALIDATED(HTMLObjectElement)

WEB_OP(HTMLFormElement, checkValidity) { return js_bool(web_form_validate(w->w, ELEM, false)); }

WEB_OP(HTMLFormElement, reportValidity) { return js_bool(web_form_validate(w->w, ELEM, true)); }
