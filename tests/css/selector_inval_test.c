#include "selector_util.h"
#include "../../src/css/selector_impl.h"

static u32 rng_state;

/**
 * Return a pseudo-random number below n (xorshift).
 * @param n (u32)
 * @return (u32)
 */
static u32 rnd(u32 n) {
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 17;
    rng_state ^= rng_state << 5;
    return (rng_state >> 3) % n;
}

#define PICK(arr) (arr)[rnd(ARRAY_LEN(arr))]

static void compound(Buf* b, int d, bool shadow);

/**
 * Append a random complex selector; d limits the nesting of functional pseudo-classes.
 * @param b (Buf*)
 * @param d (int)
 * @param shadow (bool)
 * @return (void)
 */
static void complex_sel(Buf* b, int d, bool shadow) {
    static const char* const comb[] = {" ", " ", " > ", " > ", " + ", " ~ "};
    int n                           = 1 + (rnd(3) == 0) + (rnd(3) == 0);
    for (int i = 0; i < n; i++) {
        if (i)
            buf_puts(b, str_c(PICK(comb)));
        compound(b, d, shadow);
    }
}

/**
 * Append one random complex selector, or two separated by a comma.
 * @param b (Buf*)
 * @param d (int)
 * @param shadow (bool)
 * @return (void)
 */
static void list_sel(Buf* b, int d, bool shadow) {
    complex_sel(b, d, shadow);
    if (rnd(4) == 0) {
        buf_puts(b, S(", "));
        complex_sel(b, d, shadow);
    }
}

/**
 * Append a random compound selector that parses in most cases.
 * @param b (Buf*)
 * @param d (int)
 * @param shadow (bool)
 * @return (void)
 */
static void compound(Buf* b, int d, bool shadow) {
    static const char *const plain[]        = {".a",  ".b",  ".c",     ".a",           ".b",
                                               "div", "p",   "input",  "[x]",          "[x=\"1\"]",
                                               "#n5", "#n9", ":hover", ":focus-within"},
                             *const pos[]   = {":first-child",
                                               ":last-child",
                                               ":only-child",
                                               ":nth-child(2n+1)",
                                               ":nth-last-child(2)",
                                               ":first-of-type",
                                               ":last-of-type",
                                               ":only-of-type",
                                               ":nth-of-type(2n)",
                                               ":nth-last-of-type(2n+1)",
                                               ":empty"},
                             *const state[] = {
                                 ":dir(rtl)",         ":dir(ltr)", ":lang(en)",   ":lang(fr)",
                                 ":disabled",         ":enabled",  ":invalid",    ":valid",
                                 ":checked",          ":required", ":read-write", ":default",
                                 ":indeterminate",    ":any-link", ":root",       ":has-slotted",
                                 ":placeholder-shown"};
    if (rnd(4) == 0)
        buf_puts(b, S("*"));
    int n = 1 + (rnd(4) == 0);
    for (int i = 0; i < n; i++) {
        u32 k = rnd(d > 0 ? 24 : 14);
        if (k < 8 && !(i && k))
            buf_puts(b, str_c(plain[rnd(5)]));
        else if (k < 10) {
            const char* s = PICK(plain);
            if (i && ch_alpha(*s))
                s = ".c";
            if (ch_alpha(*s) && b->n && b->p[b->n - 1] == '*')
                b->n--;
            buf_puts(b, str_c(s));
        } else if (k < 12)
            buf_puts(b, str_c(PICK(pos)));
        else if (k < 14)
            buf_puts(b, str_c(PICK(state)));
        else if (k < 16) {
            buf_puts(b, S(":is("));
            list_sel(b, d - 1, shadow);
            buf_putc(b, ')');
        } else if (k < 18) {
            buf_puts(b, S(":not("));
            list_sel(b, d - 1, shadow);
            buf_putc(b, ')');
        } else if (k < 21) {
            static const char* const rel[] = {"", "", "> ", "+ ", "~ "};
            buf_puts(b, S(":has("));
            buf_puts(b, str_c(PICK(rel)));
            complex_sel(b, d - 1, shadow);
            buf_putc(b, ')');
        } else if (k < 22) {
            buf_puts(b, rnd(2) ? S(":nth-child(2n+1 of ") : S(":nth-last-child(2 of "));
            list_sel(b, d - 1, shadow);
            buf_putc(b, ')');
        } else if (!shadow)
            buf_puts(b, S(".a"));
        else if (k < 23)
            buf_puts(b, S(":host"));
        else {
            buf_puts(b, rnd(3) ? S(":host(") : S(":host-context("));
            compound(b, d - 1, false);
            buf_putc(b, ')');
        }
    }
}

/**
 * Return a random selector that parses, owned by the caller, and leave its text in b.
 * @param shadow (bool)
 * @param b (Buf*)
 * @return (Selector*)
 */
static Selector* random_selector(bool shadow, Buf* b) {
    for (;;) {
        b->n = 0;
        complex_sel(b, 2, shadow);
        u32 k = rnd(shadow ? 8 : 12);
        if (k == 0)
            buf_puts(b, S("::part(p)"));
        else if (shadow && k < 3) {
            buf_puts(b, S("::slotted("));
            compound(b, 1, false);
            buf_putc(b, ')');
        }
        Selector* s = sel_parse(buf_str(b), NULL);
        if (s)
            return s;
    }
}

enum { MAX_EL = 400, MAX_HOSTS = 7, PER_SCOPE = 8, MAX_SCOPES = (MAX_HOSTS + 1) * PER_SCOPE };

static Element* els[MAX_EL];
static int nels;

/**
 * Create an element with random tag and attributes and register it in els.
 * @param d (Document*)
 * @return (Element*)
 */
static Element* random_el(Document* d) {
    static const char *const tags[]       = {"div",      "div",    "div",    "p",        "p",
                                             "input",    "input",  "bdi",    "slot",     "form",
                                             "fieldset", "legend", "button", "textarea", "a"},
                             *const cls[] = {"a", "b", "c", "a b", "b c", "", ""};
    Element* e                            = el_new(d, NS_HTML, atom(str_c(PICK(tags))));
    char id[16];
    snprintf(id, sizeof id, "n%d", nels);
    if (rnd(2))
        el_set(e, A_id, str_c(id));
    el_set(e, A_class, str_c(PICK(cls)));
    if (rnd(6) == 0)
        el_set(e, A_part, S("p"));
    if (rnd(8) == 0)
        el_set(e, A_dir, rnd(2) ? S("auto") : S("rtl"));
    if (rnd(12) == 0)
        el_set(e, A_lang, S("en"));
    if (rnd(6) == 0)
        el_set(e, A_required, S(""));
    if (rnd(8) == 0)
        el_set(e, A_disabled, S(""));
    if (e->tag == T_input) {
        static const char* const t[] = {"text", "checkbox", "radio", "submit", "number"};
        el_set(e, A_type, str_c(PICK(t)));
        if (rnd(2))
            el_set(e, A_name, S("g"));
    }
    if (rnd(8) == 0)
        el_set(e, A_exportparts, S("p"));
    els[nels++] = e;
    return e;
}

/**
 * Return a random attached element, or its shadow root.
 * @return (Node*)
 */
static Node* random_parent(void) {
    for (;;) {
        Element* e = els[rnd((u32)nels)];
        if (e->n.parent)
            return e->shadow && rnd(2) ? e->shadow : &e->n;
    }
}

/**
 * Tell whether n is top or below it, crossing from shadow roots to their hosts.
 * @param n (Node*)
 * @param top (Node*)
 * @return (bool)
 */
static bool under(Node* n, Node* top) {
    for (; n; n = n->parent ? n->parent : (Node*)sel_shadow_host(n))
        if (n == top)
            return true;
    return false;
}

/**
 * Build a document of n random elements, some with shadow roots.
 * @param n (int)
 * @return (Document*)
 */
static Document* random_doc(int n) {
    Document* d = build("<html id=n0></html>");
    int hosts   = 0;
    nels        = 0;
    els[nels++] = doc_element(d);
    while (nels < n) {
        Node* p    = random_parent();
        Element* e = random_el(d);
        node_insert(p, &e->n, rnd(3) ? NULL : p->first);
        if (rnd(4) == 0)
            node_append(p, text_new(d, rnd(2) ? S("x") : S("\xD7\x90")));
        if (e->tag == T_div && hosts < MAX_HOSTS && rnd(4) == 0) {
            shadow_attach(e, false);
            hosts++;
        }
    }
    return d;
}

typedef struct Scope {
    Element* host;
    Selector* s;
    SelFeatures* f;
    Buf text;
} Scope;

static Scope scopes[MAX_SCOPES];
static int nscopes;
static u64 marked[MAX_EL];
static bool seen_scope[MAX_SCOPES];
static long total_marks, total_changes;

/**
 * Record that the scope with index *ud marked e (SelInval.mark).
 * @param ud (void*)
 * @param e (Element*)
 * @return (void)
 */
static void mark_cb(void* ud, Element* e) {
    for (int i = 0; i < nels; i++)
        if (els[i] == e) {
            marked[i] |= 1ull << *(int*)ud;
            return;
        }
}

/**
 * Record that a change can matter to the scope of this host.
 * @param ud (void*)
 * @param host (Element*)
 * @return (void)
 */
static void scope_cb(void* ud, Element* host) {
    UNUSED(ud);
    for (int i = 0; i < nscopes; i++)
        if (scopes[i].host == host)
            seen_scope[i] = true;
}

/**
 * Find in seen_scope which scopes a change at x can matter to.
 * @param x (Node*)
 * @return (void)
 */
static void scopes_for(Node* x) {
    memset(seen_scope, 0, sizeof seen_scope);
    sel_inval_scopes(x, scope_cb, NULL);
    for (int i = 0; i < nscopes; i++)
        if (sel_inval_sees(&(SelInval){.f = scopes[i].f, .host = scopes[i].host}, x))
            seen_scope[i] = true;
}

/**
 * sel_match leaves it to the caller to try a rule only where its keys say: the scope's tree, its
 * host, slotted nodes, parts.
 * @param s (const Scope*)
 * @param e (Element*)
 * @return (bool)
 */
static bool candidate(const Scope* s, Element* e) {
    const SelComplex* c = &s->s->l.v[0];
    Node *root = node_root(&e->n), *own = s->host ? s->host->shadow : NULL;
    for (int i = 0; i < c->nkeys; i++)
        switch (c->keys[i].kind) {
        case SEL_KEY_HOST:
            if (e == s->host)
                return true;
            break;
        case SEL_KEY_SLOTTED:
            for (Element* sl = slot_assigned(&e->n); sl; sl = slot_assigned(&sl->n))
                if (node_root(&sl->n) == own)
                    return true;
            break;
        case SEL_KEY_PART:
            if (root != own && root->is_shadow_root)
                return true;
            break;
        default:
            if (own ? root == own : !root->is_shadow_root)
                return true;
        }
    return false;
}

static VEC(Element*) slots;

/**
 * Collect a slot whose assignment changed (DomObserver.slot_changed).
 * @param ud (void*)
 * @param slot (Element*)
 * @return (void)
 */
static void slot_cb(void* ud, Element* slot) {
    UNUSED(ud);
    vec_push(&slots, slot);
}

/**
 * Store for each element under doc the set of scopes whose selector matches it.
 * @param bits (u64*)
 * @param doc (Node*)
 * @return (void)
 */
static void snapshot(u64* bits, Node* doc) {
    SelCache cache = {0};
    for (int i = 0; i < nels; i++)
        bits[i] = 0;
    for (int k = 0; k < nscopes; k++) {
        SelCtx x = {.host    = scopes[k].host,
                    .cache   = &cache,
                    .pseudo  = SPE_ANY,
                    .visited = SEL_VISITED_STATE};
        for (int i = 0; i < nels; i++)
            if (under(&els[i]->n, doc) && candidate(&scopes[k], els[i]) &&
                sel_match_list(scopes[k].s, els[i], &x, NULL))
                bits[i] |= 1ull << k;
    }
    sel_cache_clear(&cache);
    free(cache.ents);
}

#define EACH_SCOPE(call)                                                                           \
    do {                                                                                           \
        bool groups_ = false;                                                                      \
        for (int k_ = 0; k_ < nscopes; k_++)                                                       \
            if (seen_scope[k_]) {                                                                  \
                SelInval iv = {scopes[k_].f, scopes[k_].host, mark_cb, &k_, &groups_, 0};          \
                call;                                                                              \
                if (groups_) {                                                                     \
                    groups_ = false;                                                               \
                    sel_inval_groups(&iv, scopes[k_].host ? scopes[k_].host->shadow                \
                                                          : node_root(&els[0]->n));                \
                }                                                                                  \
            }                                                                                      \
    } while (0)

static char what[160];

/**
 * Set or remove a random attribute of e and mark what that invalidates.
 * @param e (Element*)
 * @param id (int) its index, for messages
 * @return (void)
 */
static void change_attr(Element* e, int id) {
    static const Atom names[] = {A_class, A_class,       A_class,    A_class,    A_id,
                                 A_dir,   A_lang,        A_disabled, A_required, A_type,
                                 A_name,  A_slot,        A_part,     A_value,    A_placeholder,
                                 A_href,  A_exportparts, A_readonly, 0};

    static const char *const classes[]      = {"a", "b", "c", "a b", "b c", "a c", "", "x"},
                             *const other[] = {"rtl", "ltr",   "auto",   "en", "fr", "1",
                                               "",    "radio", "submit", "p",  "g",  "p: p"};
    Atom a                                  = PICK(names);
    if (!a)
        a = ATOM("x");
    Buf keep = {0};
    buf_puts(&keep, el_get(e, a));
    Str old = buf_str(&keep), nv = str_c(a == A_class ? PICK(classes)
                                         : a == A_id  ? "n5"
                                                      : PICK(other));
    bool had = el_has(e, a);
    if (rnd(4) == 0) {
        nv = (Str){0};
        el_remove_attr(e, a);
    } else
        el_set(e, a, nv);
    snprintf(what, sizeof what, "attr " STR_FMT " '" STR_FMT "' -> '" STR_FMT "' on #%d",
             STR_ARG(atom_str(a)), STR_ARG(old), STR_ARG(nv), id);
    old = had ? old.p ? old : S("") : (Str){0};
    scopes_for(&e->n);
    EACH_SCOPE(sel_inval_attr(&iv, e, a, old, nv));
    buf_free(&keep);
}

/**
 * Flip a random state bit of e and mark what that invalidates.
 * @param e (Element*)
 * @param id (int) its index, for messages
 * @return (void)
 */
static void change_state(Element* e, int id) {
    static const u32 st[] = {EL_HOVER,         EL_FOCUS_WITHIN, EL_CHECKED,
                             EL_INDETERMINATE, EL_VISITED,      EL_PLACEHOLDER};
    u32 bit               = PICK(st);
    el_set_state(e, bit, !(e->state & bit));
    snprintf(what, sizeof what, "state %u on #%d", bit, id);
    scopes_for(&e->n);
    EACH_SCOPE(sel_inval_state(&iv, e, bit));
}

/**
 * Change a random text of the document and mark what that invalidates; false when there is none.
 * @param d (Document*)
 * @return (bool)
 */
static bool change_text(Document* d) {
    Node* t = NULL;
    for (Node* n = &d->n; n; n = node_next(n, &d->n))
        if (is_text(n) && rnd(4) == 0)
            t = n;
    if (!t)
        return false;
    text_set((Text*)t, rnd(3) == 0 ? S("") : rnd(2) ? S("x") : S("\xD7\x90"));
    snprintf(what, sizeof what, "text");
    scopes_for(t->parent);
    EACH_SCOPE(sel_inval_text(&iv, t));
    return true;
}

/**
 * Insert a detached or new node somewhere in the document and mark what that invalidates.
 * @param d (Document*)
 * @return (Node*) NULL when nothing was inserted
 */
static Node* insert_node(Document* d) {
    Node *p = random_parent(), *before_n = p->first;
    if (!under(p, &d->n))
        return NULL;
    for (int i = (int)rnd(5); i > 0 && before_n; i--)
        before_n = before_n->next;
    Node* moved = NULL;
    for (int i = 0; i < nels && !moved; i++)
        if (!els[i]->n.parent && !under(p, &els[i]->n) && rnd(2))
            moved = &els[i]->n;
    if (!moved)
        moved = rnd(5) ? &random_el(d)->n : text_new(d, rnd(2) ? S("x") : S("\xD7\x90"));
    node_insert(p, moved, before_n);
    int pid     = 0;
    Element* pe = is_el(p) ? (Element*)p : sel_shadow_host(p);
    while (els[pid] != pe)
        pid++;
    snprintf(what, sizeof what, "insert under #%d%s", pid, is_el(p) ? "" : " (shadow)");
    scopes_for(p);
    EACH_SCOPE(sel_inval_children(&iv, p, moved, moved->prev, moved->next));
    return moved;
}

/**
 * Remove e from its parent and mark what that invalidates.
 * @param e (Element*)
 * @param id (int) its index, for messages
 * @return (Node*) NULL when e has to stay
 */
static Node* remove_node(Element* e, int id) {
    if (!e->n.parent || e->n.parent->type == NODE_DOCUMENT)
        return NULL;
    Node* moved = &e->n;
    Node *p = moved->parent, *prev = moved->prev, *next = moved->next;
    node_remove(moved);
    snprintf(what, sizeof what, "remove #%d", id);
    scopes_for(p);
    EACH_SCOPE(sel_inval_children(&iv, p, moved, prev, next));
    return moved;
}

/**
 * Make one random change to the document; false when the chosen one was not possible.
 * @param d (Document*)
 * @param moved (Node**) set to the node inserted or removed
 * @return (bool)
 */
static bool random_change(Document* d, Node** moved) {
    Element* e;
    do
        e = els[rnd((u32)nels)];
    while (!under(&e->n, &d->n));
    int id = 0;
    while (els[id] != e)
        id++;
    u32 k = rnd(20);
    if (k < 11)
        change_attr(e, id);
    else if (k < 14)
        change_state(e, id);
    else if (k < 15)
        return change_text(d);
    else
        return (*moved = k < 18 && nels < MAX_EL - 1 ? insert_node(d) : remove_node(e, id)) != NULL;
    return true;
}

/**
 * Print the elements with their parents and attributes.
 * @return (void)
 */
static void print_elements(void) {
    for (int i = 0; i < nels; i++) {
        Node* p     = els[i]->n.parent;
        Element* pe = is_el(p) ? (Element*)p : p ? sel_shadow_host(p) : NULL;
        int pid     = -1;
        for (int j = 0; j < nels; j++)
            if (els[j] == pe)
                pid = j;
        fprintf(stderr, "  #%d parent #%d%s <" STR_FMT, i, pid, p && !is_el(p) ? " shadow" : "",
                STR_ARG(atom_str(els[i]->tag)));
        for (size_t j = 0; j < els[i]->attrs.n; j++)
            fprintf(stderr, " " STR_FMT "='" STR_FMT "'",
                    STR_ARG(atom_str(els[i]->attrs.p[j].local)), STR_ARG(els[i]->attrs.p[j].value));
        fprintf(stderr, ">%s\n", els[i]->shadow ? " host" : "");
    }
}

/**
 * Run 12 random mutations for a seed; false when an element's match changed without a mark.
 * @param seed (u32)
 * @param size (int)
 * @param only (int) prints the failure; above 1 also the elements
 * @return (bool)
 */
static bool one(u32 seed, int size, int only) {
    rng_state = seed * 2654435761u + 1;
    for (int i = 0; i < 4; i++)
        rnd(2);
    Document* d = random_doc(size);
    nscopes     = 0;
    for (int i = -1; i < nels; i++)
        if (i < 0 || els[i]->shadow)
            for (int j = 0; j < PER_SCOPE; j++) {
                Scope* s = &scopes[nscopes++];
                *s       = (Scope){.host = i < 0 ? NULL : els[i]};
                s->s     = random_selector(i >= 0, &s->text);
                s->f     = sel_features_new();
                sel_features_add(s->f, s->s);
            }
    doc_observe(d, (DomObserver){.slot_changed = slot_cb});
    static u64 before[MAX_EL], after[MAX_EL];
    bool ok = true;
    for (int step = 0; step < 12 && ok; step++) {
        snapshot(before, &d->n);
        memset(marked, 0, sizeof marked);
        slots.n     = 0;
        Node* moved = NULL;
        what[0]     = 0;
        if (!random_change(d, &moved))
            continue;
        for (size_t i = 0; i < slots.n; i++) {
            scopes_for(&slots.p[i]->n);
            EACH_SCOPE(sel_inval_slot(&iv, slots.p[i]));
        }
        snapshot(after, &d->n);
        for (int i = 0; i < nels; i++) {
            if (!under(&els[i]->n, &d->n) || (moved && under(&els[i]->n, moved)))
                continue;
            u64 diff = before[i] ^ after[i];
            total_marks += __builtin_popcountll(marked[i]);
            total_changes += __builtin_popcountll(diff);
            if (!(diff &= ~marked[i]))
                continue;
            ok    = false;
            int s = 0;
            while (!(diff >> s & 1))
                s++;
            if (only)
                fprintf(stderr, "seed %u step %d: %s: #%d %s for scope %s: " STR_FMT "\n", seed,
                        step, what, i, after[i] >> s & 1 ? "now matches" : "stopped matching",
                        scopes[s].host ? "shadow" : "document", STR_ARG(buf_str(&scopes[s].text)));
            break;
        }
    }
    if (!ok && only > 1)
        print_elements();
    for (int i = 0; i < nscopes; i++) {
        sel_features_free(scopes[i].f);
        selector_free(scopes[i].s);
        buf_free(&scopes[i].text);
    }

    doc_free(d);
    return ok;
}

static int marks;

/**
 * Count a mark (SelInval.mark).
 * @param ud (void*)
 * @param e (Element*)
 * @return (void)
 */
static void count_mark(void* ud, Element* e) {
    UNUSED(ud);
    UNUSED(e);
    marks++;
}

/**
 * Return the invalidation features of the given selectors, owned by the caller.
 * @param sels (const char* const*)
 * @param n (size_t)
 * @return (SelFeatures*)
 */
static SelFeatures* features(const char* const* sels, size_t n) {
    SelFeatures* f = sel_features_new();
    for (size_t i = 0; i < n; i++) {
        Selector* s = selector_parse(str_c(sels[i]), false, false);
        CHECK(s);
        sel_features_add(f, s);
        selector_free(s);
    }
    return f;
}

/**
 * Check the exact number of marks that common changes cause.
 * @return (void)
 */
static void precision(void) {
    Document* d = build("<html id=h><div id=r><ul id=u></ul><p id=p class=t></p></div></html>");
    Node* u     = &by_id(&d->n, "u")->n;
    for (int i = 0; i < 5000; i++) {
        Element* e = el_new(d, NS_HTML, T_li);
        if (i % 100 == 0)
            el_set(e, A_class, S("hit"));
        node_append(u, &e->n);
    }
    static const char* const sels[] = {".on", ".dark .hit", ".x:hover", "li:first-child",
                                       "#p:has(+ .z)"};
    SelFeatures* f                  = features(sels, ARRAY_LEN(sels));
    SelInval iv                     = {.f = f, .mark = count_mark};
    Element *r = by_id(&d->n, "r"), *li = (Element*)u->first->next->next;
#define COST(call, want)                                                                           \
    do {                                                                                           \
        marks = 0;                                                                                 \
        call;                                                                                      \
        if (marks != (want))                                                                       \
            fprintf(stderr, "  line %d: %d marks\n", __LINE__, marks);                             \
        CHECK(marks == (want));                                                                    \
    } while (0)
    el_set(r, A_class, S("zzz"));
    COST(sel_inval_attr(&iv, r, A_class, S(""), S("zzz")), 0);
    COST(sel_inval_attr(&iv, r, A_class, S("zzz"), S("on")), 1);
    COST(sel_inval_attr(&iv, r, A_class, S("a on"), S("on b")), 0);
    COST(sel_inval_attr(&iv, r, A_class, S(""), S("dark")), 50);
    COST(sel_inval_attr(&iv, r, A_title, S(""), S("dark")), 0);
    COST(sel_inval_state(&iv, r, EL_FOCUS), 0);
    COST(sel_inval_state(&iv, r, EL_HOVER), 1);
    Element* n = el_new(d, NS_HTML, T_li);
    node_insert(u, &n->n, &li->n);
    COST(sel_inval_children(&iv, u, &n->n, n->n.prev, n->n.next), 1);
    sel_features_free(f);
    doc_free(d);

    d = build("<fieldset id=f disabled><legend id=l><input id=i/></legend></fieldset>");
    static const char* const dis[] = {":disabled"};
    f                              = features(dis, 1);
    iv.f                           = f;
    Node* fs                       = &by_id(&d->n, "f")->n;
    Element* leg                   = el_new(d, NS_HTML, T_legend);
    CHECK(!sel_is_disabled(by_id(&d->n, "i")));
    node_insert(fs, &leg->n, fs->first);
    CHECK(sel_is_disabled(by_id(&d->n, "i")));
    marks = 0;
    sel_inval_children(&iv, fs, &leg->n, NULL, leg->n.next);
    CHECK(marks > 0);
    sel_features_free(f);
    doc_free(d);
}

/**
 * Check that one change in a big tree stays fast for expensive selectors.
 * @return (void)
 */
static void hostile(void) {
    Document* d = build("<html id=h></html>");
    Node* at    = &doc_element(d)->n;
    for (int i = 0; i < 4000; i++) {
        Element* e = el_new(d, NS_HTML, T_div);
        el_set(e, A_class, S("a"));
        node_append(at, &e->n);
        at = &e->n;
    }
    for (int i = 0; i < 20000; i++) {
        Element* e = el_new(d, NS_HTML, T_p);
        el_set(e, A_class, S("a"));
        node_append(at, &e->n);
    }
    static const char* const sels[] = {".a .a .a",
                                       ".a ~ .a",
                                       ".a ~ .a .a",
                                       ".a:has(.a)",
                                       ".a:has(.a) .a",
                                       ".a:has(~ .a) ~ .a",
                                       ".a:nth-child(2n of .a) .a",
                                       ".a:has(.a ~ .a) ~ .a .a",
                                       ".a:has(.a .a + .a):not(.b) > .a",
                                       ":dir(rtl) .a",
                                       ".a:has(:nth-child(2n of .a))",
                                       ".a:has(:is(.a .a ~ .a)) .a",
                                       "p:first-child ~ p",
                                       ":has(~ .a) .a"};
    Element *deep = (Element*)at->last, *top = doc_element(d);
    for (size_t i = 0; i < ARRAY_LEN(sels); i++) {
        SelFeatures* f = features(&sels[i], 1);
        SelInval iv    = {.f = f, .mark = count_mark};
        marks          = 0;
        f64 t          = cpu_ms();
        sel_inval_attr(&iv, deep, A_class, S(""), S("a"));
        sel_inval_attr(&iv, top, A_class, S(""), S("a"));
        sel_inval_children(&iv, at, &deep->n, deep->n.prev, NULL);
        sel_inval_children(&iv, at, at->first, NULL, at->first->next);
        t = cpu_ms() - t;
        if (t > 200)
            fprintf(stderr, "  %s: %.0f ms, %d marks\n", sels[i], t, marks);
        CHECK(t < 1000);
        sel_features_free(f);
    }
    doc_free(d);
}

/**
 * Test selector invalidation; arguments "seed [size]" rerun one random case.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    if (argc > 1) {
        CHECK(one((u32)atoi(argv[1]), argc > 2 ? atoi(argv[2]) : 30, 2));
        TEST_DONE();
    }
    precision();
    hostile();
    int bad = 0;

    enum { ROUNDS = 8000 };

    for (u32 seed = 1; seed <= ROUNDS; seed++)
        if (!one(seed, seed % 3 ? 14 : 50, bad < 12))
            bad++;
    printf(
        "random invalidation: %d of %d runs miss an element; %ld marks for %ld changed matches\n",
        bad, ROUNDS, total_marks, total_changes);
    CHECK(bad == 0);
    TEST_DONE();
}
