#include "input.h"
#include "far.h"

#define NODES_MAX 50000
#define FIELDS_MAX 80
#define WORDS_MAX 200

typedef struct Field {
    Element* e;
    u8 kind;
    bool certain;
} Field;

typedef struct Fields {
    Field at[FIELDS_MAX];
    int n;
} Fields;

typedef struct Labels {
    struct {
        const Element* of;
        Element* label;
    } at[FIELDS_MAX];

    int n;
} Labels;

typedef struct WordRule {
    u8 kind;
    const char* words;
} WordRule;

static const WordRule rules[] = {
    {FILL_CARD_CODE, "cvc|cvv|csc$|security code|card code|card verif|prufziffer|kartenpruf|codigo "
                     "de seg|cryptogram"},
    {FILL_CARD_NUMBER,
     "card number|cardnumber|card no$|cardno|cc number|ccnumber|cc num|ccnum|cardnum|card num|"
     "kartennummer|kreditkarten|numero de carte|numero de tarj|numero carta|numero do cart"},
    {FILL_CARD_NAME,
     "name on card|name on the card|card holder|cardholder|cc name|ccname|card name|cardname|"
     "karteninhaber|titulaire|titular|intestatario"},
    {FILL_CARD_MONTH,
     "exp month|expiry month|expiration month|expmonth|expirymonth|expirationmonth|cc month|"
     "ccmonth|card month|cardmonth|cc exp month|exp mm$"},
    {FILL_CARD_YEAR,
     "exp year|expiry year|expiration year|expyear|expiryyear|expirationyear|cc year|ccyear|card "
     "year|cardyear|cc exp year|exp yy"},
    {FILL_CARD_EXPIRY,
     "expir|exp date|expdate|cc exp|ccexp|card exp|cardexp|valid thru|valid until|gultig bis|"
     "ablaufdatum|date d expir|vencimiento|caducidad|scadenza|validade"},
    {FILL_NONE,
     "user|login|search|coupon|gift|promo|voucher|discount|nick|pass|captcha|otp$|token|birth|"
     "card$|subject|message|comment|url$|website|quantity|amount|iban|tax|vat$|name of|file"},
    {FILL_EMAIL, "email|e mail|mail$|courriel|correo"},
    {FILL_TEL, "phone|tel$|telephone|telefon|mobile|handy|cell$|cellphone|rufnummer|celular"},
    {FILL_GIVEN,
     "first name|firstname|fname|given name|givenname|forename|vorname|prenom|primeiro nome"},
    {FILL_FAMILY,
     "last name|lastname|lname|surname|family name|familyname|nachname|familienname|nom de fam|"
     "apellido|cognome|sobrenome|achternaam"},
    {FILL_COMPANY,
     "company|organi|business name|firma|firmen|unternehmen|entreprise|societe|empresa|azienda"},
    {FILL_LINE2,
     "address 2|address line 2|addressline 2|addr 2|address l 2|line 2|street 2|apartment|apt$|"
     "suite|unit$|adresszusatz|zusatz|complement"},
    {FILL_ZIP,
     "zip|postal|post code|postcode|postleitzahl|plz|code postal|codigo postal|codice postale|cep$|"
     "pincode|pin code"},
    {FILL_HOUSE, "house number|housenumber|house no|street number|hausnummer|haus nr|huisnummer"},
    {FILL_CITY,
     "city|town|locality|address level 2|ort$|wohnort|stadt|ville$|commune|ciudad|localidad|citta|"
     "comune|cidade|plaats"},
    {FILL_REGION,
     "state$|state province|province|region|county|address level 1|bundesland|kanton|provincia|"
     "estado$"},
    {FILL_COUNTRY, "country|land$|pays$|pais$|paese|nazione"},
    {FILL_LINE1,
     "address|addr$|street|strasse|str$|anschrift|adresse|direccion|domicilio|indirizzo|endereco|"
     "rue$|calle$|via$|straat"},
    {FILL_NAME,
     "full name|fullname|your name|recipient|name$|contact name|nom$|nombre|nome$|vollstandiger"}};

/**
 * Return a small letter without its accent, a space for what is no letter or digit.
 * @param c (u32)
 * @param second (char*) another letter that goes after it, or 0
 * @return (char)
 */
static char plain(u32 c, char* second) {
    static const char from[] = "aaaaaaaceeeeiiiidnooooo ouuuuypsaaaaaaaceeeeiiiidnooooo ouuuuypy";
    *second                  = c == 0xDF ? 's' : 0;
    if (c >= 0xC0 && c <= 0xFF)
        return from[c - 0xC0];
    if (c >= 'A' && c <= 'Z')
        return (char)(c + 32);
    return c < 128 && (ch_digit((int)c) || ch_alpha((int)c)) ? (char)c : ' ';
}

/**
 * Append a text as words in small letters with one space around each; "addressLine2" has three.
 * @param s (Str)
 * @param out (char*) WORDS_MAX bytes
 * @param n (size_t*)
 * @return (void)
 */
static void put_words(Str s, char* out, size_t* n) {
    const char *p = s.p, *end = s.p + MIN(s.n, (size_t)WORDS_MAX);
    u32 was = ' ';
    if (!*n)
        out[(*n)++] = ' ';
    while (p < end && *n + 4 < WORDS_MAX) {
        const u32 c = utf8_next(&p, end);
        char more, x = plain(c, &more);
        const bool digit = c < 128 && ch_digit((int)c), before = was < 128 && ch_digit((int)was),
                   up = c < 128 && c >= 'A' && c <= 'Z' && was >= 'a' && was <= 'z';
        if ((digit != before || up) && out[*n - 1] != ' ')
            out[(*n)++] = ' ';
        if (x != ' ' || out[*n - 1] != ' ')
            out[(*n)++] = x;
        if (more)
            out[(*n)++] = more;
        was = c;
    }
    if (out[*n - 1] != ' ')
        out[(*n)++] = ' ';
}

/**
 * Tell whether the words of a field have one of the words of a rule.
 * @param have (Str) as put_words makes it
 * @param words (const char*) see WordRule
 * @return (bool)
 */
static bool has_word(Str have, const char* words) {
    while (*words) {
        size_t n         = strcspn(words, "|");
        const char* next = words + n + (words[n] == '|');
        const bool whole = n && words[n - 1] == '$';
        n -= whole;
        for (size_t i = 0; i + n + 1 < have.n; i++)
            if (have.p[i] == ' ' && !memcmp(have.p + i + 1, words, n) &&
                (!whole || have.p[i + 1 + n] == ' '))
                return true;
        words = next;
    }
    return false;
}

/**
 * Guess what the words mean that a page uses for a field.
 * @param s (Str)
 * @return (FillKind)
 */
static FillKind by_words(Str s) {
    char w[WORDS_MAX];
    size_t n = 0;
    put_words(s, w, &n);
    for (size_t i = 0; i < ARRAY_LEN(rules) && n > 2; i++)
        if (has_word(str_n(w, n), rules[i].words))
            return rules[i].kind;
    return FILL_NONE;
}

/**
 * Take a last word that says only whose telephone or address it is from the words before the kind.
 * @param s (Str)
 * @return (Str)
 */
static Str purpose(Str s) {
    static const char* const whose[] = {"home", "work", "mobile", "fax", "pager"};
    s                                = str_trim(s);
    size_t a                         = s.n;
    while (a && !ch_ws(s.p[a - 1]))
        a--;
    for (size_t i = 0; i < ARRAY_LEN(whose); i++)
        if (str_ieq(str_sub(s, a, s.n), str_c(whose[i])))
            return str_trim(str_sub(s, 0, a));
    return s;
}

/**
 * Return what the autocomplete attribute says a field takes.
 * @param e (const Element*)
 * @param group (Str*) the words before that: its section, shipping or billing
 * @param silent (bool*) it says nothing, so the field may be guessed
 * @return (FillKind)
 */
static FillKind by_token(const Element* e, Str* group, bool* silent) {
    static const struct {
        const char* token;
        FillKind kind;
    } all[] = {{"name", FILL_NAME},
               {"given-name", FILL_GIVEN},
               {"family-name", FILL_FAMILY},
               {"organization", FILL_COMPANY},
               {"street-address", FILL_STREET},
               {"address-line1", FILL_LINE1},
               {"address-line2", FILL_LINE2},
               {"address-level2", FILL_CITY},
               {"address-level1", FILL_REGION},
               {"postal-code", FILL_ZIP},
               {"country", FILL_COUNTRY},
               {"country-name", FILL_COUNTRY_NAME},
               {"tel", FILL_TEL},
               {"tel-national", FILL_TEL},
               {"email", FILL_EMAIL},
               {"cc-name", FILL_CARD_NAME},
               {"cc-number", FILL_CARD_NUMBER},
               {"cc-exp", FILL_CARD_EXPIRY},
               {"cc-exp-month", FILL_CARD_MONTH},
               {"cc-exp-year", FILL_CARD_YEAR},
               {"cc-csc", FILL_CARD_CODE}};

    const Str s = str_trim(el_get(e, A_autocomplete));
    size_t end  = s.n, at;
    *group      = S("");
    *silent     = !s.n || str_ieq(s, S("on"));
    for (int left = 4; end && left; left--) {
        while (end && ch_ws(s.p[end - 1]))
            end--;
        for (at = end; at && !ch_ws(s.p[at - 1]); at--)
            ;
        for (size_t i = 0; i < ARRAY_LEN(all); i++)
            if (str_ieq(str_sub(s, at, end), str_c(all[i].token))) {
                *group = purpose(str_sub(s, 0, at));
                return all[i].kind;
            }
        end = at;
    }
    return FILL_NONE;
}

/**
 * Tell whether a control can take an address or a card at all.
 * @param e (Element*)
 * @return (bool)
 */
static bool takes(Element* e) {
    const ControlType t = control_type(e);
    return t == CTL_TEXT || t == CTL_EMAIL || t == CTL_TEL || t == CTL_NUMBER || t == CTL_MONTH ||
           t == CTL_TEXTAREA || el_is(&e->n, T_select);
}

/**
 * Find out what a field takes.
 * @param e (Element*)
 * @param labels (const Labels*) or NULL
 * @param certain (bool*) it says so itself
 * @return (FillKind)
 */
static FillKind kind_of(Element* e, const Labels* labels, bool* certain) {
    Str group;
    bool silent;
    if (!takes(e))
        return FILL_NONE;
    FillKind k = by_token(e, &group, &silent);
    *certain   = k != FILL_NONE;
    if (k || !silent)
        return k;
    const Str names[] = {el_get(e, A_name), atom_str(e->id), el_get(e, ATOM("aria-label")),
                         el_get(e, A_placeholder)};
    for (size_t i = 0; i < ARRAY_LEN(names) && !k; i++)
        k = names[i].n ? by_words(names[i]) : FILL_NONE;
    for (int i = 0; labels && i < labels->n && !k; i++)
        if (labels->at[i].of == e) {
            Buf b = {0};
            node_text_content(&labels->at[i].label->n, &b);
            k = by_words(buf_str(&b));
            buf_free(&b);
        }
    if (!k && control_type(e) == CTL_EMAIL)
        k = FILL_EMAIL;
    if (!k && control_type(e) == CTL_TEL)
        k = FILL_TEL;
    return k == FILL_LINE1 && control_type(e) == CTL_TEXTAREA ? FILL_STREET : k;
}

/**
 * Tell whether a field is for a card.
 * @param k (FillKind)
 * @return (bool)
 */
static bool of_card(FillKind k) { return k >= FILL_CARD_NUMBER; }

/**
 * List the fields of a form that take something known, or of those that have no form.
 * @param v (View*)
 * @param form (Element*) or NULL
 * @param out (Fields*)
 * @return (void)
 */
static void list_fields(View* v, Element* form, Fields* out) {
    Labels labels;
    int left  = NODES_MAX;
    labels.n  = 0;
    out->n    = 0;
    Node* all = &v->doc->n;
    for (Node* n = all; n && left-- > 0 && labels.n < FIELDS_MAX; n = node_next(n, all)) {
        Element* of = el_is(n, T_label) ? label_control(as_el(n)) : NULL;
        if (of && takes(of)) {
            labels.at[labels.n].of      = of;
            labels.at[labels.n++].label = as_el(n);
        }
    }
    left = NODES_MAX;
    for (Node* n = all; n && left-- > 0 && out->n < FIELDS_MAX; n = node_next(n, all)) {
        Element* e = as_el(n);
        Field f    = {.e = e};
        if (!e || control_form(e) != form || !takes(e))
            continue;
        f.kind = (u8)kind_of(e, &labels, &f.certain);
        if (f.kind)
            out->at[out->n++] = f;
    }
}

/**
 * Keep the fields that go together with one of them: of a card or of an address, for the same
 * purpose, and each kind once.
 * @param f (Fields*)
 * @param at (int)
 * @return (int) where that one is now
 */
static int keep_block(Fields* f, int at) {
    const Field one = f->at[at];
    Str group, other;
    bool silent;
    int from = at, to = at + 1, n = 0, now = 0;
    u32 have = 1u << one.kind;
    by_token(one.e, &group, &silent);
    for (int way = -1; way <= 1; way += 2)
        for (int i = at + way; i >= 0 && i < f->n; i += way) {
            const Field x = f->at[i];
            by_token(x.e, &other, &silent);
            if (of_card(x.kind) != of_card(one.kind) || !str_ieq(other, group))
                continue;
            if (have >> x.kind & 1)
                break;
            have |= 1u << x.kind;
            from = MIN(from, i);
            to   = MAX(to, i + 1);
        }
    for (int i = from; i < to; i++) {
        const Field x = f->at[i];
        by_token(x.e, &other, &silent);
        if (of_card(x.kind) != of_card(one.kind) || !str_ieq(other, group))
            continue;
        now        = x.e == one.e ? n : now;
        f->at[n++] = x;
    }
    f->n = n;
    return now;
}

/**
 * Tell whether a guess can be trusted, as the fields around it go with it.
 * @param f (const Fields*) one block
 * @param at (int)
 * @return (bool)
 */
static bool trusted(const Fields* f, int at) {
    u32 have = 0;
    for (int i = 0; i < f->n; i++)
        have |= 1u << f->at[i].kind;
    if (f->at[at].certain)
        return true;
    if (of_card(f->at[at].kind))
        return have >> FILL_CARD_NUMBER & 1 &&
               have & (1u << FILL_CARD_EXPIRY | 1u << FILL_CARD_MONTH | 1u << FILL_CARD_CODE);
    return have & (1u << FILL_LINE1 | 1u << FILL_STREET | 1u << FILL_ZIP) &&
           __builtin_popcount(have) >= 3;
}

/**
 * Tell whether the user can see a field, if need be by scrolling: it is drawn within the page, and
 * nothing covers its middle.
 * @param v (View*)
 * @param e (Element*)
 * @return (bool)
 */
static bool can_see(View* v, Element* e) {
    Rect r;
    view_update(v);
    if (!in_view(v, e) || !field_drawn(v, e, &r))
        return false;
    int found = 0;
    r         = box_page_rect(box_of(&e->n), true);
    for (int i = 1; i <= 3; i++) {
        const f32 x = r.x + r.w * (f32)i / 4, y = r.y + r.h / 2;
        const Hit h  = x >= 0 && y >= 0 ? hit_test(v->l, x, y) : (Hit){0};
        Element* hit = as_el(h.node);
        found += hit && (hit == e || label_control(hit) == e);
    }
    return found >= 2;
}

/**
 * Tell whether numbers of cards may go to a document: not in the open, but for this computer
 * itself.
 * @param v (const View*)
 * @return (bool)
 */
static bool safe_way(const View* v) {
    return str_starts(v->site->ser, S("https://")) ||
           (str_starts(v->site->ser, S("http://")) && host_is_local(v->url.host));
}

/**
 * Tell whether a card may be filled in a frame of another site, as shops have it that leave payment
 * to others: that frame and all around it came by a safe way, and each has an origin.
 * @param v (View*) for which view_may_fill says no
 * @return (bool)
 */
static bool pays_in(View* v) {
    for (Page* p = v->p; p; p = p->parent)
        if (p->v->site->opaque || p->v->is_error || p->v->bare || !safe_way(p->v))
            return false;
    return true;
}

/**
 * Note for a field what it may be given by where its document is: whether it takes a card, whether
 * that goes to another site, and whether it gets nothing.
 * @param v (View*) of the field
 * @param s (FillSpot*) with its kind; barred is added to
 * @return (void)
 */
void fill_judge(View* v, FillSpot* s) {
    const bool may = view_may_fill(v);
    s->card        = of_card(s->kind);
    s->foreign     = s->card && !may && pays_in(v);
    s->barred |= !(may || s->foreign) || (s->card && !safe_way(v));
}

/**
 * Find the block of fields around the one that has the focus in a tab.
 * @param top (Page*)
 * @param f (Fields*)
 * @param at (int*) the one with the focus
 * @return (View*) NULL when there is nothing to fill
 */
static View* block_at(Page* top, Fields* f, int* at) {
    View* v = !top || top->dead || is_inner(top) ? NULL : focused_view(top);
    if (!live(v) || !v->focus || !takes(v->focus))
        return NULL;
    page_update_rendering(top);
    if (!live(v) || !v->focus)
        return NULL;
    list_fields(v, control_form(v->focus), f);
    for (int i = 0; i < f->n; i++)
        if (f->at[i].e == v->focus) {
            *at = keep_block(f, i);
            return trusted(f, *at) && f->at[*at].kind != FILL_CARD_CODE ? v : NULL;
        }
    return NULL;
}

/**
 * Describe the field that has the focus in a tab, when it is one for an address or a card.
 * @param top (Page*)
 * @param out (FillSpot*)
 * @return (bool) false when it is not
 */
bool page_fill_at(Page* top, FillSpot* out) {
    if (top && !top->dead && top->far)
        return far_fill_at(top, out);
    Fields f;
    int at;
    *out    = (FillSpot){0};
    View* v = block_at(top, &f, &at);
    if (!v)
        return false;
    Element* e = f.at[at].e;
    if (!field_drawn(v, e, &out->r) || v->site->ser.n >= sizeof out->origin)
        return false;
    memcpy(out->origin, v->site->ser.p, v->site->ser.n);
    out->r      = (Rect){out->r.x * top->zoom, out->r.y * top->zoom, out->r.w * top->zoom,
                         out->r.h * top->zoom};
    out->page   = v->p->serial;
    out->doc    = v->id;
    out->at     = e;
    out->kind   = (FillKind)f.at[at].kind;
    out->barred = field_sent_bare(v, e);
    fill_judge(v, out);
    for (int i = 0; i < f.n; i++)
        if (i == at ||
            (f.at[i].kind != FILL_CARD_CODE && control_mutable(f.at[i].e) && can_see(v, f.at[i].e)))
            out->kinds |= 1u << f.at[i].kind;
    const Str typed = el_is(&e->n, T_select) ? S("") : control_value(e);
    out->held       = typed.n;
    if (!out->card && typed.n < sizeof out->typed)
        memcpy(out->typed, typed.p, typed.n);
    return true;
}

/**
 * Read the number that a text begins or ends with.
 * @param s (Str)
 * @param end (bool)
 * @return (int) -1: none
 */
static int number_in(Str s, bool end) {
    size_t a = 0, b = s.n;
    int v = 0;
    while (end && b && !ch_digit(s.p[b - 1]))
        b--;
    for (a = end ? b : 0; end && a && ch_digit(s.p[a - 1]);)
        a--;
    for (b = end ? b : 0; !end && b < s.n && ch_digit(s.p[b]);)
        b++;
    if (a == b || b - a > 4)
        return -1;
    for (; a < b; a++)
        v = v * 10 + (s.p[a] - '0');
    return v;
}

static const char regions[] =
    "|AL|Alabama|AK|Alaska|AZ|Arizona|AR|Arkansas|CA|California|CO|Colorado|CT|Connecticut|DE|"
    "Delaware|DC|District of Columbia|FL|Florida|GA|Georgia|HI|Hawaii|ID|Idaho|IL|Illinois|IN|"
    "Indiana|IA|Iowa|KS|Kansas|KY|Kentucky|LA|Louisiana|ME|Maine|MD|Maryland|MA|Massachusetts|MI|"
    "Michigan|MN|Minnesota|MS|Mississippi|MO|Missouri|MT|Montana|NE|Nebraska|NV|Nevada|NH|New "
    "Hampshire|NJ|New Jersey|NM|New Mexico|NY|New York|NC|North Carolina|ND|North Dakota|OH|Ohio|"
    "OK|Oklahoma|OR|Oregon|PA|Pennsylvania|PR|Puerto Rico|RI|Rhode Island|SC|South Carolina|SD|"
    "South Dakota|TN|Tennessee|TX|Texas|UT|Utah|VT|Vermont|VA|Virginia|WA|Washington|WV|West "
    "Virginia|WI|Wisconsin|WY|Wyoming|AB|Alberta|BC|British Columbia|MB|Manitoba|NB|New Brunswick|"
    "NL|Newfoundland and Labrador|NT|Northwest Territories|NS|Nova Scotia|NU|Nunavut|ON|Ontario|"
    "PE|Prince Edward Island|QC|Quebec|SK|Saskatchewan|YT|Yukon|";

/**
 * Return the two letters of a state or province by its name or by themselves.
 * @param s (Str)
 * @return (Str) empty when it is none of those
 */
static Str region_code(Str s) {
    for (const char* p = regions + 1; *p;) {
        const Str code = str_n(p, 2), name = str_n(p + 3, strcspn(p + 3, "|"));
        if (str_ieq(s, code) || str_ieq(s, name))
            return code;
        p = name.p + name.n + 1;
    }
    return S("");
}

/**
 * Tell whether a text of an option stands for a value.
 * @param k (FillKind)
 * @param s (Str)
 * @param want (Str)
 * @return (bool)
 */
static bool means(FillKind k, Str s, Str want) {
    s = str_trim(s);
    if (!s.n || !want.n)
        return false;
    if (k == FILL_CARD_MONTH)
        return number_in(s, false) == number_in(want, false);
    if (k == FILL_CARD_YEAR) {
        const int year = number_in(s, true);
        return year >= 0 && year % 100 == number_in(want, true) % 100;
    }
    if (k == FILL_REGION && region_code(s).n)
        return str_eq(region_code(s), region_code(want));
    return str_ieq(s, want);
}

/**
 * Choose the option of a select that stands for a value, as the user would.
 * @param v (View*)
 * @param s (Element*)
 * @param k (FillKind)
 * @param want (const Str*) of all kinds
 * @return (bool)
 */
static bool choose(View* v, Element* s, FillKind k, const Str* want) {
    Element* to = NULL;

    const int first = k == FILL_CARD_MONTH;
    for (int pass = 0; pass < 4 && !to; pass++)
        for (Element* o = select_next(s, NULL); o && !to; o = select_next(s, o)) {
            Buf b             = {0};
            const FillKind by = pass > 1 && k == FILL_COUNTRY        ? FILL_COUNTRY_NAME
                                : pass > 1 && k == FILL_COUNTRY_NAME ? FILL_COUNTRY
                                                                     : k;
            if ((pass & 1) != first)
                option_text(o, &b);
            else
                buf_puts(&b, control_value(o));
            if (!option_disabled(o) && means(by, buf_str(&b), want[by]))
                to = o;
            buf_free(&b);
        }
    if (!to)
        return false;
    if (!option_selected(to)) {
        option_set_selected(to, true);
        control_of(s)->by_user = true;
        fire(v, &s->n, "input", true, false);
        if (in_view(v, s))
            fire(v, &s->n, "change", true, false);
    }
    return true;
}

/**
 * Write the end of a card's life the way a field wants it.
 * @param e (Element*)
 * @param want (const Str*) of all kinds
 * @param out (Buf*)
 * @return (void)
 */
static void put_expiry(Element* e, const Str* want, Buf* out) {
    const Str m = want[FILL_CARD_MONTH], y = want[FILL_CARD_YEAR];
    const Str hint = el_get(e, A_placeholder), most = el_get(e, A_maxlength);
    const int cap = most.n ? atoi(most.p) : 0;
    char words[WORDS_MAX];
    size_t n = 0;
    put_words(hint, words, &n);
    if (m.n != 2 || y.n != 4)
        return;
    const bool whole = cap ? cap >= 7 && (!hint.n || has_word(str_n(words, n), "yyyy|jjjj|aaaa"))
                           : has_word(str_n(words, n), "yyyy|jjjj|aaaa");
    if (control_type(e) == CTL_MONTH)
        buf_printf(out, STR_FMT "-" STR_FMT, STR_ARG(y), STR_ARG(m));
    else
        buf_printf(out, STR_FMT "%s" STR_FMT, STR_ARG(m), cap == 4 ? "" : "/",
                   STR_ARG(whole ? y : str_sub(y, 2, 4)));
}

/**
 * Work out the text for a field from the values and from the other fields that are there.
 * @param f (Field)
 * @param have (u32) the kinds of the block
 * @param want (const Str*) of all kinds
 * @param out (Buf*)
 * @return (void)
 */
static void put_value(Field f, u32 have, const Str* want, Buf* out) {
    const FillKind k   = (FillKind)f.kind;
    const Str most     = el_get(f.e, A_maxlength);
    const Str two[]    = {want[FILL_LINE1], want[FILL_LINE2]};
    const bool numbers = have >> FILL_HOUSE & 1 && want[FILL_HOUSE].n;
    if (k == FILL_CARD_EXPIRY)
        put_expiry(f.e, want, out);
    else if (k == FILL_CARD_YEAR && most.n && atoi(most.p) == 2)
        buf_puts(out, str_sub(want[k], 2, 4));
    else if (k == FILL_REGION && most.n && atoi(most.p) == 2 && region_code(want[k]).n)
        buf_puts(out, region_code(want[k]));
    else if (k == FILL_COUNTRY && !f.certain)
        buf_puts(out, want[FILL_COUNTRY_NAME]);
    else if (k == FILL_LINE1 && numbers)
        buf_puts(out, want[FILL_ROAD]);
    else if (k == FILL_STREET || (k == FILL_LINE1 && !(have >> FILL_LINE2 & 1))) {
        buf_puts(out, two[0]);
        if (two[1].n)
            buf_puts(out, control_type(f.e) == CTL_TEXTAREA ? S("\n") : S(", "));
        buf_puts(out, two[1]);
    } else
        buf_puts(out, want[k]);
}

/**
 * Type one value into its field, unless something else is there.
 * @param v (View*)
 * @param f (Field)
 * @param have (u32) the kinds of the block
 * @param want (const Str*) of all kinds
 * @param chosen (bool) it is the one that the user was in
 * @return (bool)
 */
static bool type_into(View* v, Field f, u32 have, const Str* want, bool chosen) {
    bool certain;
    if (!in_view(v, f.e) || !takes(f.e) || !control_mutable(f.e) ||
        !(view_may_fill(v) || (of_card(f.kind) && pays_in(v))) || !can_see(v, f.e) ||
        (f.certain && kind_of(f.e, NULL, &certain) != f.kind))
        return false;
    if (el_is(&f.e->n, T_select))
        return (chosen || !control_of(f.e)->by_user) && choose(v, f.e, (FillKind)f.kind, want);
    if (control_value(f.e).n && !chosen)
        return false;
    Buf b = {0};
    put_value(f, have, want, &b);
    const bool some = b.n > 0;
    if (some)
        field_pick(v, f.e, buf_str(&b));
    if (b.p)
        memset(b.p, 0, b.n);
    buf_free(&b);
    return some;
}

/**
 * Type an address or a card into the block around the field that has the focus.
 * @param top (Page*)
 * @param s (const FillSpot*) what the user was looking at when he chose
 * @param values (const Str[FILL__N]) empty: leave its fields
 * @return (int) how many fields were filled
 */
int page_fill(Page* top, const FillSpot* s, const Str values[FILL__N]) {
    if (top && !top->dead && top->far)
        return far_fill(top, s, values);
    FillSpot now;
    Fields f;
    int at, did = 0;
    if (!page_fill_at(top, &now) || now.barred || now.page != s->page || now.doc != s->doc ||
        now.at != s->at || now.kind != s->kind || (now.foreign && !s->foreign) ||
        strcmp(now.origin, s->origin))
        return 0;
    View* v = block_at(top, &f, &at);
    if (!v)
        return 0;
    engine_enter(top->b);
    for (int i = 0; i < f.n; i++)
        keep(f.at[i].e);
    for (int i = 0; i < f.n && live(v); i++)
        if (s->kinds >> f.at[i].kind & 1 && f.at[i].kind != FILL_CARD_CODE)
            did += type_into(v, f.at[i], s->kinds, values, i == at);
    for (int i = 0; i < f.n; i++)
        drop(f.at[i].e);
    engine_leave(top->b);
    return did;
}

/**
 * Tell the host what the user has typed into a block of fields.
 * @param v (View*)
 * @param f (const Fields*) one block
 * @param card (bool)
 * @return (void)
 */
static void tell(View* v, const Fields* f, bool card) {
    const PageHost* h = &root_of(v->p)->h;
    FillSent s        = {.card = card};
    Buf text[FILL__N] = {0};
    bool by_user      = false;
    if (v->site->ser.n >= sizeof s.origin)
        return;
    memcpy(s.origin, v->site->ser.p, v->site->ser.n);
    for (int i = 0; i < f->n; i++) {
        Element* e = f->at[i].e;
        Buf* b     = &text[f->at[i].kind];
        by_user |= control_of(e)->by_user;
        if (f->at[i].kind == FILL_CARD_CODE || b->n)
            continue;
        Element* o = NULL;
        if (el_is(&e->n, T_select))
            for (o = select_next(e, NULL); o && !option_selected(o);)
                o = select_next(e, o);
        if (o && (!control_value(o).n || el_get(o, A_disabled).p))
            continue;
        if (o && f->at[i].kind != FILL_CARD_MONTH &&
            (f->at[i].kind != FILL_COUNTRY || control_value(o).n != 2))
            option_text(o, b);
        else
            buf_puts(b, control_value(e));
    }
    for (int i = 0; i < FILL__N; i++)
        s.values[i] = str_trim(buf_str(&text[i]));
    const bool enough = card ? s.values[FILL_CARD_NUMBER].n >= 12
                             : (s.values[FILL_LINE1].n || s.values[FILL_STREET].n) &&
                                   (s.values[FILL_CITY].n || s.values[FILL_ZIP].n);
    if (by_user && enough)
        h->fill_sent(h->ud, &s);
    for (int i = 0; i < FILL__N; i++) {
        if (text[i].p)
            memset(text[i].p, 0, text[i].n);
        buf_free(&text[i]);
    }
}

/**
 * Note that the user may be sending a form: if it has an address or a card, tell the host.
 * @param v (View*)
 * @param form (Element*) or NULL: the one with the focus
 * @return (void)
 */
void fill_tell(View* v, Element* form) {
    if (!live(v) || !v->fills || !root_of(v->p)->h.fill_sent || !view_may_fill(v))
        return;
    if (!form && v->focus)
        form = control_form(v->focus);
    for (int card = 0; card <= 1; card++) {
        Fields f;
        list_fields(v, form, &f);
        for (int i = 0; i < f.n; i++)
            if (of_card(f.at[i].kind) == (bool)card && f.at[i].kind != FILL_CARD_CODE) {
                const int at = keep_block(&f, i);
                if (trusted(&f, at))
                    tell(v, &f, card);
                break;
            }
    }
}

/**
 * Tell whether a field that got the focus may be one for an address or a card, at a glance.
 * @param e (Element*)
 * @return (bool)
 */
bool fill_field(Element* e) {
    bool certain;
    return kind_of(e, NULL, &certain) != FILL_NONE;
}

/**
 * Tell whether the words of a field are about a password or a code that signs in.
 * @param s (Str)
 * @return (bool)
 */
static bool signs_in(Str s) {
    char w[WORDS_MAX];
    size_t n = 0;
    put_words(s, w, &n);
    return n > 2 && has_word(str_n(w, n), "password|passwort|passwd|passcode|passphrase|one time|"
                                          "otp$|totp$|mfa|2 fa|verification code|"
                                          "authentication code|recovery code|recovery phrase");
}

/**
 * Tell whether a field holds something that no program is to hear of or to type: a password, also
 * one that the page shows by now, a code that signs in, or a part of a payment card.
 * @param e (Element*)
 * @param label (Str) what the field is called on the page
 * @return (bool)
 */
bool control_is_secret(Element* e, Str label) {
    const ControlType t = control_type(e);
    if (t == CTL_PASSWORD || (t != CTL_NONE && control_of(e)->secret))
        return true;
    if (t != CTL_NONE && !control_is_text(t) && !takes(e))
        return false;
    Str group;
    bool silent;
    if (of_card(by_token(e, &group, &silent)) || signs_in(el_get(e, A_autocomplete)))
        return true;
    const Str names[] = {el_get(e, A_name), atom_str(e->id), el_get(e, ATOM("aria-label")),
                         el_get(e, A_placeholder), label};
    for (size_t i = 0; i < ARRAY_LEN(names); i++)
        if ((takes(e) && of_card(by_words(names[i]))) || signs_in(names[i]))
            return true;
    return false;
}

/**
 * Give a list, a slider, a date or a color the value that the user would pick for it.
 * @param p (Page*) that has the element
 * @param e (Element*)
 * @param want (Str) the text or the value of an option, else a value as scripts write it
 * @return (bool) false when there is no such choice
 */
bool control_choose(Page* p, Element* e, Str want) {
    const ControlType t = control_type(e);
    View* v             = p->v;
    if (!live(v) || !in_view(v, e) || !control_mutable(e))
        return false;
    bool ok = false;
    engine_enter(p->b);
    keep(e);
    if (t == CTL_SELECT) {
        Str all[FILL__N]    = {0};
        all[FILL_CARD_NAME] = want;
        ok                  = choose(v, e, FILL_CARD_NAME, all);
    } else {
        Buf b = {0};
        control_sanitize(e, want, &b);
        ok = b.n && (t == CTL_RANGE || str_ieq(buf_str(&b), str_trim(want)));
        if (ok)
            field_pick(v, e, buf_str(&b));
        buf_free(&b);
    }
    drop(e);
    engine_leave(p->b);
    return ok;
}
