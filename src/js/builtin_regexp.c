#include "builtin.h"

#define UNI (RE_UNICODE | RE_SETS)
#define TRACKS (RE_GLOBAL | RE_STICKY)
#define TICK(cx) (UNLIKELY(--(cx)->rt->budget < 0) && !jerr_interrupt(cx))
#define FLAT_STR(v) jstr_flat(cx->rt, as_str(TRY(jv_to_str(cx, (v)))))

static const struct {
    char ch;
    u8 bit;
    const char* name;
} flag_defs[] = {
    {'d', RE_INDICES, "hasIndices"},  {'g', RE_GLOBAL, "global"}, {'i', RE_ICASE, "ignoreCase"},
    {'m', RE_MULTILINE, "multiline"}, {'s', RE_DOTALL, "dotAll"}, {'u', RE_UNICODE, "unicode"},
    {'v', RE_SETS, "unicodeSets"},    {'y', RE_STICKY, "sticky"},
};

static JSValue get_flag(JSCall* c);
static JSValue get_flags(JSCall* c);

#define CACHE_SIZE 128

/**
 * Create a RegExp from strings; short patterns are compiled once and shared through a cache.
 * @param cx (JSContext*)
 * @param src (JSValue)
 * @param flags (JSValue)
 * @param proto (JSValue)
 * @return (JSValue)
 */
static JSValue make(JSContext* cx, JSValue src, JSValue flags, JSValue proto) {
    JSRuntime* rt = cx->rt;
    JSString *s = as_str(src), *f = as_str(flags);
    if (jstr_len(s) > 1024) {
        JSValue r = TRY(vm_regexp_literal(cx, src, flags));
        jshape_set_proto(rt, as_obj(r), proto);
        return r;
    }
    ValArray* cache = (ValArray*)vptr(cx->in[I_RegExpCache]);
    JSValue* slot   = &cache->v[(jstr_hash(rt, s) ^ jstr_hash(rt, f) * 31) % CACHE_SIZE];
    if (!*slot || !jstr_eq(rt, as_str(as_regexp(*slot)->source), s) ||
        !jstr_eq(rt, as_str(as_regexp(*slot)->flags), f))
        *slot = TRY(vm_regexp_literal(cx, src, flags));
    return vm_regexp_clone(cx, *slot, proto);
}

/**
 * Create a RegExp of this realm from string values; JS_EXCEPTION with a SyntaxError.
 * @param cx (JSContext*)
 * @param src (JSValue)
 * @param flags (JSValue)
 * @return (JSValue)
 */
JSValue lib_regexp_new(JSContext* cx, JSValue src, JSValue flags) {
    return make(cx, src, flags, cx->in[I_RegExpPrototype]);
}

/**
 * Implement the RegExp constructor.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue regexp_ctor(JSCall* c) {
    JSContext* cx = c->cx;
    JSValue pat = ARG(0), flags = ARG(1), nt = c->new_target;
    int is_re = lib_is_regexp(cx, pat);
    if (is_re < 0)
        return JS_EXCEPTION;
    if (js_is_undefined(nt)) {
        nt = c->callee;
        if (is_re && js_is_undefined(flags) && TRY(jv_get(cx, pat, AK(constructor))) == nt)
            return pat;
    }
    if (v_class(pat, C_REGEXP)) {
        if (js_is_undefined(flags))
            flags = as_regexp(pat)->flags;
        pat = as_regexp(pat)->source;
    } else if (is_re) {
        JSValue o = pat;
        pat       = TRY(jv_get(cx, o, AK(source)));
        if (js_is_undefined(flags))
            flags = TRY(jv_get(cx, o, AK(flags)));
    }
    JSValue proto        = TRY(jo_create_from_ctor(cx, nt, I_RegExpPrototype));
    pat                  = js_is_undefined(pat) ? AK(empty) : TRY(jv_to_str(cx, pat));
    flags                = js_is_undefined(flags) ? AK(empty) : TRY(jv_to_str(cx, flags));
    JSValue r            = TRY(make(cx, pat, flags, proto));
    as_regexp(r)->legacy = nt != c->callee;
    return r;
}

/**
 * Slot of an own data property, or -1.
 * @param o (JSObject*)
 * @param k (PropKey)
 * @return (i32)
 */
static i32 data_slot(JSObject* o, PropKey k) {
    u32 a;
    i32 s = jshape_find(o->shape, k, &a);
    return s >= 0 && !(a & PA_ACC) ? s : -1;
}

/**
 * Whether own property k is still an accessor with this native getter.
 * @param o (JSObject*)
 * @param k (PropKey)
 * @param fn (JSNative)
 * @param magic (int)
 * @return (bool)
 */
static bool getter_is(JSObject* o, PropKey k, JSNative fn, int magic) {
    u32 a;
    i32 s = jshape_find(o->shape, k, &a);
    if (s < 0 || !(a & PA_ACC))
        return false;
    JSValue g = as_acc(o->slots[s])->get;
    return v_class(g, C_NATIVE) && as_native(g)->fn == fn && as_native(g)->magic == magic;
}

/**
 * Whether RegExp.prototype has its original flag getters; remembers the slot of exec.
 * @param cx (JSContext*)
 * @param p (JSObject*)
 * @return (bool)
 */
static bool proto_pristine(JSContext* cx, JSObject* p) {
    i32 ex = data_slot(p, AK(exec));
    if (ex < 0 || !getter_is(p, AK(flags), get_flags, 0))
        return false;
    for (size_t i = 0; i < ARRAY_LEN(flag_defs); i++)
        if (!getter_is(p, atom_c(cx->rt, flag_defs[i].name), get_flag, (int)i))
            return false;
    cx->re_cache.exec_slot = (u32)ex;
    return true;
}

/**
 * Whether v is a RegExp on which no step of the specification can run user code.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (bool)
 */
static bool pristine(JSContext* cx, JSValue v) {
    if (!v_class(v, C_REGEXP))
        return false;
    Shape* sh = as_obj(v)->shape;
    if (sh->n != 1 || sh->h.flags & SHAPE_DICT || sh->proto != cx->in[I_RegExpPrototype] ||
        PROP_ATTRS(sh->last) != PA_W)
        return false;
    JSObject* p             = as_obj(sh->proto);
    typeof(cx->re_cache)* c = &cx->re_cache;
    if (c->epoch != cx->rt->epoch || c->proto != p->shape) {
        c->ok    = proto_pristine(cx, p);
        c->epoch = cx->rt->epoch;
        c->proto = p->shape;
    }
    return c->ok && p->slots[c->exec_slot] == cx->in[I_RegExpExec];
}

/**
 * Whether SpeciesConstructor(rx, %RegExp%) would be %RegExp% for a pristine rx.
 * @param cx (JSContext*)
 * @return (bool)
 */
static bool species_pristine(JSContext* cx) {
    JSObject* p = as_obj(cx->in[I_RegExpPrototype]);
    i32 s       = data_slot(p, AK(constructor));
    return s >= 0 && p->slots[s] == cx->in[I_RegExp] &&
           getter_is(as_obj(cx->in[I_RegExp]), cx->rt->atoms[SYM_species], lib_species, 0);
}

typedef struct Caps {
    i32* p;
    int n;
    i32 buf[48];
} Caps;

/**
 * Get room for the offsets of all groups of r.
 * @param k (Caps*)
 * @param r (JSRegExp*)
 * @return (void)
 */
static void caps_init(Caps* k, JSRegExp* r) {
    k->n = re_ngroups(r->re);
    k->p = 2 * (size_t)k->n <= ARRAY_LEN(k->buf) ? k->buf : xreallocarray(NULL, (size_t)k->n, 8);
}

/**
 * Free the offsets if they are not in the inline buffer.
 * @param k (Caps*)
 * @return (void)
 */
static void caps_free(Caps* k) {
    if (k->p != k->buf)
        free(k->p);
}

/**
 * Callback of the matcher: true when the script has to stop.
 * @param cx (void*)
 * @return (bool)
 */
static bool poll_interrupt(void* cx) { return !jerr_interrupt(cx); }

/**
 * Match at an index: 1 match, 0 none, -1 exception.
 * @param cx (JSContext*)
 * @param r (JSRegExp*)
 * @param s (JSString*)
 * @param at (u32)
 * @param caps (i32*)
 * @return (int)
 */
static int run(JSContext* cx, JSRegExp* r, JSString* s, u32 at, i32* caps) {
    bool w = jstr_wide(s);
    int k  = re_exec(r->re, w ? (const void*)jstr_w(s) : jstr_l(s), 1 + w, jstr_len(s), at, caps,
                     poll_interrupt, cx);
    if (k < 0 && !cx->rt->terminating && !cx->rt->has_exc)
        jerr_range(cx, "Maximum call stack size exceeded");
    return k;
}

/**
 * Set lastIndex of a RegExp; false with a TypeError pending when it is read-only.
 * @param cx (JSContext*)
 * @param r (JSRegExp*)
 * @param v (u32)
 * @return (bool)
 */
static bool set_last_index(JSContext* cx, JSRegExp* r, u32 v) {
    u32 a = 0;
    if (r->o.shape->n > 1 || PROP_ATTRS(r->o.shape->last) != PA_W)
        jshape_find(r->o.shape, AK(lastIndex), &a);
    else
        a = PA_W;
    if (a & PA_W) {
        r->o.slots[0] = jv_i64(v);
        return true;
    }
    jerr_type(cx, "Cannot assign to read only property 'lastIndex' of object '[object RegExp]'");
    return false;
}

enum { LEG_TEXT, LEG_INPUT, LEG_CAPS, LEG_LAST = LEG_CAPS + 20, LEG_SIZE = LEG_LAST + 2 };

/**
 * Remember a match for RegExp.$1 and the other legacy properties.
 * @param cx (JSContext*)
 * @param r (JSRegExp*)
 * @param s (JSString*)
 * @param caps (const i32*)
 * @param n (int)
 * @return (void)
 */
static void note_match(JSContext* cx, JSRegExp* r, JSString* s, const i32* caps, int n) {
    JSValue* v = ((ValArray*)vptr(cx->in[I_RegExpLegacy]))->v;
    if (r->legacy || r->cx != cx) {
        v[LEG_TEXT] = JS_EMPTY;
        return;
    }
    v[LEG_TEXT] = v[LEG_INPUT] = vcell(s);
    for (int i = 0; i < 10; i++) {
        v[LEG_CAPS + 2 * i]     = js_int(i < n ? caps[2 * i] : -1);
        v[LEG_CAPS + 2 * i + 1] = js_int(i < n ? caps[2 * i + 1] : -1);
    }
    v[LEG_LAST]     = js_int(n > 1 ? caps[2 * n - 2] : -1);
    v[LEG_LAST + 1] = js_int(n > 1 ? caps[2 * n - 1] : -1);
}

/**
 * Implement RegExpBuiltinExec up to the result object.
 * It initializes k in every case but an exception (-1).
 * @param cx (JSContext*)
 * @param r (JSRegExp*)
 * @param s (JSString*)
 * @param k (Caps*)
 * @return (int)
 */
static int exec_caps(JSContext* cx, JSRegExp* r, JSString* s, Caps* k) {
    i64 at;
    if (!jv_to_length(cx, r->o.slots[0], &at))
        return -1;
    bool track = r->re_flags & TRACKS;
    caps_init(k, r);
    if (!track)
        at = 0;
    int m = at > jstr_len(s) ? 0 : run(cx, r, s, (u32)at, k->p);
    if (m >= 0 && track && !set_last_index(cx, r, m ? (u32)k->p[1] : 0))
        m = -1;
    if (m > 0)
        note_match(cx, r, s, k->p, k->n);
    if (m < 0)
        caps_free(k);
    return m;
}

/**
 * Text of group i, or undefined when it did not take part.
 * @param cx (JSContext*)
 * @param s (JSString*)
 * @param caps (const i32*)
 * @param i (int)
 * @return (JSValue)
 */
static inline JSValue cap(JSContext* cx, JSString* s, const i32* caps, int i) {
    return caps[2 * i] < 0 ? JS_UNDEFINED : jstr_sub(cx, s, (u32)caps[2 * i], (u32)caps[2 * i + 1]);
}

/**
 * Keys of the named groups, or NULL when there are none.
 * v[0] is the shape for the groups object, usable while no name occurs twice.
 * @param cx (JSContext*)
 * @param r (JSRegExp*)
 * @return (ValArray*)
 */
static ValArray* group_names(JSContext* cx, JSRegExp* r) {
    if (r->owner)
        r = as_regexp(r->owner);
    if (!r->names) {
        int n    = re_ngroups(r->re);
        bool any = false, dup = false;
        size_t len;
        for (int i = 1; i < n; i++)
            any |= re_group_name(r->re, i, &len) != NULL;
        ValArray* a = valarray_new(cx->rt, any ? (u32)n : 1);
        Shape* sh   = jshape_root(cx->rt, JS_NULL);
        for (int i = 1; any && i < n; i++) {
            const u16* p = re_group_name(r->re, i, &len);
            u32 at;
            if (!p)
                continue;
            a->v[i] = vcell(jstr_intern_utf16(cx->rt, p, (u32)len));
            if (jshape_find(sh, a->v[i], &at) >= 0)
                dup = true;
            else
                sh = jshape_add(cx->rt, sh, a->v[i], PA_WEC);
        }
        if (!dup && sh->n <= 32)
            a->v[0] = vcell(sh);
        r->names = a;
    }
    return r->names->h.aux > 1 ? r->names : NULL;
}

/**
 * Build the groups object of a match, undefined when no group has a name.
 * @param cx (JSContext*)
 * @param names (const ValArray*)
 * @param vals (const JSValue*)
 * @param n (int)
 * @return (JSValue)
 */
static JSValue groups_object(JSContext* cx, const ValArray* names, const JSValue* vals, int n) {
    if (!names)
        return JS_UNDEFINED;
    if (names->v[0]) {
        Shape* sh = (Shape*)vptr(names->v[0]);
        JSObject* o =
            jo_alloc(cx, C_OBJECT, sizeof(JSObject) + sh->n * 8, sh, sh->n, sizeof(JSObject));
        for (int i = 1, k = 0; i < n; i++)
            if (names->v[i])
                o->slots[k++] = vals[i];
        return vcell(o);
    }
    JSObject* o = jo_new(cx, JS_NULL);
    for (int i = 1; i < n; i++) {
        u32 a;
        if (!names->v[i])
            continue;
        i32 s = jshape_find(o->shape, names->v[i], &a);
        if (s < 0)
            jo_add(cx, o, names->v[i], vals[i], PA_WEC);
        else if (!js_is_undefined(vals[i]))
            o->slots[s] = vals[i];
    }
    return vcell(o);
}

/**
 * Create the result array for n groups with room for index, input and groups.
 * @param cx (JSContext*)
 * @param n (int)
 * @return (JSObject*)
 */
static JSObject* match_array(JSContext* cx, int n) {
    JSObject* a = jo_alloc(cx, C_ARRAY, sizeof(JSObject) + 4 * 8,
                           as_obj(cx->in[I_RegExpResult])->shape, 4, sizeof(JSObject));
    a->elems    = valarray_new(cx->rt, (u32)n)->v;
    a->nelems = a->len = (u32)n;
    return a;
}

/**
 * Build the `indices` array of the d flag.
 * @param cx (JSContext*)
 * @param names (const ValArray*)
 * @param caps (const i32*)
 * @param n (int)
 * @return (JSValue)
 */
static JSValue indices_array(JSContext* cx, const ValArray* names, const i32* caps, int n) {
    JSObject* a = jo_new_array(cx, (u32)n);
    for (int i = 0; i < n; i++) {
        JSValue pair[2] = {js_int(caps[2 * i]), js_int(caps[2 * i + 1])};
        jo_array_push(cx, a, caps[2 * i] < 0 ? JS_UNDEFINED : js_array(cx, pair, 2));
    }
    jo_add(cx, a, AK(groups), groups_object(cx, names, a->elems, n), PA_WEC);
    return vcell(a);
}

/**
 * Build the result of exec from the offsets of a match.
 * @param cx (JSContext*)
 * @param r (JSRegExp*)
 * @param s (JSString*)
 * @param caps (const i32*)
 * @param n (int)
 * @return (JSValue)
 */
static JSValue match_result(JSContext* cx, JSRegExp* r, JSString* s, const i32* caps, int n) {
    ValArray* names = group_names(cx, r);
    JSObject* a     = match_array(cx, n);
    for (int i = 0; i < n; i++)
        a->elems[i] = cap(cx, s, caps, i);
    a->slots[0] = js_int(caps[0]);
    a->slots[1] = vcell(s);
    a->slots[2] = groups_object(cx, names, a->elems, n);
    if (r->re_flags & RE_INDICES)
        jo_add(cx, a, AK(indices), indices_array(cx, names, caps, n), PA_WEC);
    return vcell(a);
}

/**
 * Implement RegExpBuiltinExec: a result array, null or JS_EXCEPTION.
 * @param cx (JSContext*)
 * @param r (JSRegExp*)
 * @param s (JSString*)
 * @return (JSValue)
 */
static JSValue builtin_exec(JSContext* cx, JSRegExp* r, JSString* s) {
    Caps k;
    int m = exec_caps(cx, r, s, &k);
    if (m < 0)
        return JS_EXCEPTION;
    JSValue v = m ? match_result(cx, r, s, k.p, k.n) : JS_NULL;
    caps_free(&k);
    return v;
}

/**
 * Implement RegExpExec: returns an array-like object or null.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param s (JSString*)
 * @return (JSValue)
 */
static JSValue regexp_exec(JSContext* cx, JSObject* o, JSString* s) {
    JSValue ex = TRY(jo_get(cx, o, AK(exec), vcell(o)));
    if (jv_is_callable(ex) && !(ex == cx->in[I_RegExpExec] && o->h.cls == C_REGEXP)) {
        JSValue a = vcell(s), v = TRY(jv_call(cx, ex, vcell(o), 1, &a));
        return v_obj(v) || js_is_null(v)
                   ? v
                   : jerr_type(
                         cx, "RegExp exec method returned something other than an Object or null");
    }
    if (o->h.cls != C_REGEXP)
        return jb_incompatible(cx, "RegExp.prototype.exec", vcell(o));
    return builtin_exec(cx, (JSRegExp*)o, s);
}

/**
 * Implement RegExp.prototype.exec.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue exec(JSCall* c) {
    JSContext* cx = c->cx;
    JSRegExp* r   = (JSRegExp*)jb_this(c, C_REGEXP, "RegExp.prototype.exec");
    return r ? builtin_exec(cx, r, FLAT_STR(ARG(0))) : JS_EXCEPTION;
}

/**
 * Return `this` if it is an object, else NULL with a TypeError pending.
 * @param c (JSCall*)
 * @param method (const char*)
 * @return (JSObject*)
 */
static JSObject* this_object(JSCall* c, const char* method) {
    if (v_obj(c->this_val))
        return as_obj(c->this_val);
    jb_incompatible(c->cx, method, c->this_val);
    return NULL;
}

/**
 * Code units from i to the next character: 2 for a surrogate pair in Unicode mode.
 * @param s (JSString*)
 * @param i (i64)
 * @param uni (bool)
 * @return (u32)
 */
static u32 unit_step(JSString* s, i64 i, bool uni) {
    return uni && i + 1 < jstr_len(s) && (jstr_at(s, (u32)i) & 0xFC00) == 0xD800 &&
                   (jstr_at(s, (u32)i + 1) & 0xFC00) == 0xDC00
               ? 2
               : 1;
}

/**
 * Set lastIndex of any object; false with an exception pending.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param v (JSValue)
 * @return (bool)
 */
static bool put_index(JSContext* cx, JSObject* o, JSValue v) {
    return jv_set(cx, vcell(o), AK(lastIndex), v, true) >= 0;
}

/**
 * Set lastIndex to AdvanceStringIndex(s, lastIndex) after an empty match.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param s (JSString*)
 * @param uni (bool)
 * @return (bool)
 */
static bool bump_index(JSContext* cx, JSObject* o, JSString* s, bool uni) {
    i64 i;
    JSValue v = jo_get(cx, o, AK(lastIndex), vcell(o));
    return v != JS_EXCEPTION && jv_to_length(cx, v, &i) &&
           put_index(cx, o, js_number((f64)i + unit_step(s, i, uni)));
}

/**
 * Whether the ASCII character ch occurs in s.
 * @param cx (JSContext*)
 * @param s (JSString*)
 * @param ch (char)
 * @return (bool)
 */
static bool has_char(JSContext* cx, JSString* s, char ch) {
    return jstr_index_of(cx->rt, s, as_str(jstr_char(cx->rt, (u8)ch)), 0) >= 0;
}

/**
 * Read ToString(Get(o, "flags")) as bits; callers look only at g, u, v and y.
 * @param cx (JSContext*)
 * @param o (JSObject*)
 * @param str (JSValue*)
 * @return (int)
 */
static int read_flags(JSContext* cx, JSObject* o, JSValue* str) {
    JSValue f = jo_get(cx, o, AK(flags), vcell(o));
    if (f == JS_EXCEPTION || (f = jv_to_str(cx, f)) == JS_EXCEPTION)
        return -1;
    JSString* s = jstr_flat(cx->rt, as_str(f));
    if (str)
        *str = f;
    return (has_char(cx, s, 'g') ? RE_GLOBAL : 0) | (has_char(cx, s, 'u') ? RE_UNICODE : 0) |
           (has_char(cx, s, 'v') ? RE_SETS : 0) | (has_char(cx, s, 'y') ? RE_STICKY : 0);
}

/**
 * Get the matched string of a result object.
 * @param cx (JSContext*)
 * @param res (JSValue)
 * @return (JSValue)
 */
static JSValue result_text(JSContext* cx, JSValue res) {
    JSValue v = jo_get(cx, as_obj(res), KEY_INDEX(0), res);
    return v == JS_EXCEPTION ? v : jv_to_str(cx, v);
}

/**
 * Implement RegExp.prototype.test.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue test(JSCall* c) {
    JSContext* cx = c->cx;
    JSObject* o   = this_object(c, "RegExp.prototype.test");
    if (!o)
        return JS_EXCEPTION;
    JSString* s = FLAT_STR(ARG(0));
    if (!pristine(cx, vcell(o)))
        return js_bool(!js_is_null(TRY(regexp_exec(cx, o, s))));
    Caps k;
    int m = exec_caps(cx, (JSRegExp*)o, s, &k);
    if (m >= 0)
        caps_free(&k);
    return m < 0 ? JS_EXCEPTION : js_bool(m);
}

/**
 * Call fn for all matches from index 0, for g without observable steps.
 * fn returns false on an exception.
 * @param cx (JSContext*)
 * @param r (JSRegExp*)
 * @param s (JSString*)
 * @param fn (bool (*)(JSContext*, JSString*, const i32*, int, void*))
 * @param ud (void*)
 * @return (bool)
 */
static bool each_match(JSContext* cx, JSRegExp* r, JSString* s,
                       bool (*fn)(JSContext*, JSString*, const i32*, int, void*), void* ud) {
    Caps k;
    caps_init(&k, r);
    int m = 0, seen = 0;
    i32* last     = xreallocarray(NULL, (size_t)k.n, 8);
    r->o.slots[0] = js_int(0);
    for (u32 at = 0, n = jstr_len(s); at <= n && (m = run(cx, r, s, at, k.p)) > 0; seen = 1) {
        if (!fn(cx, s, k.p, k.n, ud) || TICK(cx)) {
            m = -1;
            break;
        }
        memcpy(last, k.p, (size_t)k.n * 8);
        at = (u32)k.p[1];
        if (k.p[0] == k.p[1])
            at += unit_step(s, at, r->re_flags & UNI);
    }
    if (seen && m >= 0)
        note_match(cx, r, s, last, k.n);
    free(last);
    caps_free(&k);
    return m >= 0;
}

/**
 * Callback of each_match(): append the matched text to the array ud.
 * @param cx (JSContext*)
 * @param s (JSString*)
 * @param caps (const i32*)
 * @param n (int)
 * @param ud (void*)
 * @return (bool)
 */
static bool push_text(JSContext* cx, JSString* s, const i32* caps, int n, void* ud) {
    jo_array_push(cx, ud, cap(cx, s, caps, 0));
    return true;
}

/**
 * Implement RegExp.prototype[@@match].
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue sym_match(JSCall* c) {
    JSContext* cx = c->cx;
    JSObject* o   = this_object(c, "RegExp.prototype.@@match");
    if (!o)
        return JS_EXCEPTION;
    JSString* s = FLAT_STR(ARG(0));
    JSObject* a = NULL;
    if (pristine(cx, vcell(o))) {
        JSRegExp* r = (JSRegExp*)o;
        if (!(r->re_flags & RE_GLOBAL))
            return builtin_exec(cx, r, s);
        a = jo_new_array(cx, 0);
        if (!each_match(cx, r, s, push_text, a))
            return JS_EXCEPTION;
        return a->len ? vcell(a) : JS_NULL;
    }
    int fl = read_flags(cx, o, NULL);
    if (fl < 0)
        return JS_EXCEPTION;
    if (!(fl & RE_GLOBAL))
        return regexp_exec(cx, o, s);
    if (!put_index(cx, o, js_int(0)))
        return JS_EXCEPTION;
    for (;;) {
        JSValue res = TRY(regexp_exec(cx, o, s));
        if (js_is_null(res))
            return a ? vcell(a) : JS_NULL;
        JSValue t = TRY(result_text(cx, res));
        if (!a)
            a = jo_new_array(cx, 0);
        jo_array_push(cx, a, t);
        if ((!jstr_len(as_str(t)) && !bump_index(cx, o, s, fl & UNI)) || TICK(cx))
            return JS_EXCEPTION;
    }
}

/**
 * Implement RegExp.prototype[@@search].
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue sym_search(JSCall* c) {
    JSContext* cx = c->cx;
    JSObject* o   = this_object(c, "RegExp.prototype.@@search");
    if (!o)
        return JS_EXCEPTION;
    JSString* s = FLAT_STR(ARG(0));
    if (pristine(cx, vcell(o))) {
        JSRegExp* r = (JSRegExp*)o;
        Caps k;
        caps_init(&k, r);
        int m = run(cx, r, s, 0, k.p), at = m > 0 ? k.p[0] : -1;
        if (m > 0)
            note_match(cx, r, s, k.p, k.n);
        caps_free(&k);
        return m < 0 ? JS_EXCEPTION : js_int(at);
    }
    JSValue prev = TRY(jo_get(cx, o, AK(lastIndex), vcell(o)));
    if (!jv_same_value(prev, js_int(0)) && !put_index(cx, o, js_int(0)))
        return JS_EXCEPTION;
    JSValue res = TRY(regexp_exec(cx, o, s)), cur = TRY(jo_get(cx, o, AK(lastIndex), vcell(o)));
    if (!jv_same_value(cur, prev) && !put_index(cx, o, prev))
        return JS_EXCEPTION;
    return js_is_null(res) ? js_int(-1) : jo_get(cx, as_obj(res), AK(index), res);
}

/**
 * Implement RegExp.prototype[@@matchAll].
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue sym_match_all(JSCall* c) {
    JSContext* cx = c->cx;
    JSObject* o   = this_object(c, "RegExp.prototype.@@matchAll");
    if (!o)
        return JS_EXCEPTION;
    JSString* s  = FLAT_STR(ARG(0));
    JSValue ctor = TRY(jo_species_ctor(cx, vcell(o), cx->in[I_RegExp])),
            a[2] = {vcell(o), JS_UNDEFINED};
    int fl       = read_flags(cx, o, &a[1]);
    if (fl < 0)
        return JS_EXCEPTION;
    JSValue m  = TRY(jv_construct(cx, ctor, 2, a, ctor)),
            li = TRY(jo_get(cx, o, AK(lastIndex), vcell(o)));
    i64 at;
    if (!jv_to_length(cx, li, &at) || !put_index(cx, as_obj(m), js_number((f64)at)))
        return JS_EXCEPTION;
    JSBoxObj* b = (JSBoxObj*)jo_new_class(cx, C_REGEXP_ITER, sizeof(JSBoxObj),
                                          cx->in[I_RegExpStringIteratorPrototype]);
    b->v        = m;
    b->v2       = vcell(s);
    b->kind     = (u32)fl;
    return vcell(b);
}

/**
 * Implement next() of the matchAll iterator.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue iter_next(JSCall* c) {
    JSContext* cx = c->cx;
    JSBoxObj* b   = (JSBoxObj*)jb_this(c, C_REGEXP_ITER, "%RegExpStringIterator%.prototype.next");
    if (!b)
        return JS_EXCEPTION;
    if (!b->v)
        return vm_iter_result(cx, JS_UNDEFINED, true);
    JSObject* o = as_obj(b->v);
    JSString* s = as_str(b->v2);
    JSValue res = regexp_exec(cx, o, s);
    if (res == JS_EXCEPTION || js_is_null(res) || !(b->kind & RE_GLOBAL))
        b->v = JS_EMPTY;
    if (res == JS_EXCEPTION)
        return res;
    if (js_is_null(res))
        return vm_iter_result(cx, JS_UNDEFINED, true);
    if (b->kind & RE_GLOBAL) {
        JSValue t = result_text(cx, res);
        if (t == JS_EXCEPTION || (!jstr_len(as_str(t)) && !bump_index(cx, o, s, b->kind & UNI))) {
            b->v = JS_EMPTY;
            return JS_EXCEPTION;
        }
    }
    return vm_iter_result(cx, res, false);
}

typedef struct Rep {
    StrBuild b;
    u32 last;
    JSString* tpl;
    bool plain, ok;
    ValArray* names;
    ValArray* vals;
    VEC(i32) all;
} Rep;

/**
 * Callback of each_match(): append the text before a match and its replacement.
 * @param cx (JSContext*)
 * @param s (JSString*)
 * @param caps (const i32*)
 * @param n (int)
 * @param ud (void*)
 * @return (bool)
 */
static bool rep_template(JSContext* cx, JSString* s, const i32* caps, int n, void* ud) {
    Rep* p = ud;
    sb_put_range(cx->rt, &p->b, s, p->last, (u32)caps[0]);
    if (p->plain)
        sb_put_str(cx->rt, &p->b, p->tpl);
    else {
        for (int i = 0; i < n; i++)
            p->vals->v[i] = cap(cx, s, caps, i);
        if (!lib_substitute(cx, &p->b, s, (u32)caps[0], (u32)(caps[1] - caps[0]), p->vals->v + 1,
                            n - 1, groups_object(cx, p->names, p->vals->v, n), p->tpl, NULL))
            return false;
    }
    p->last = (u32)caps[1];
    return true;
}

/**
 * Callback of each_match(): keep the offsets until the replacer function may run.
 * @param cx (JSContext*)
 * @param s (JSString*)
 * @param caps (const i32*)
 * @param n (int)
 * @param ud (void*)
 * @return (bool)
 */
static bool rep_collect(JSContext* cx, JSString* s, const i32* caps, int n, void* ud) {
    Rep* p = ud;
    vec_reserve(&p->all, p->all.n + 2 * (size_t)n);
    memcpy(p->all.p + p->all.n, caps, (size_t)n * 8);
    p->all.n += 2 * (size_t)n;
    return true;
}

/**
 * Call the replacer function for every collected match.
 * @param cx (JSContext*)
 * @param s (JSString*)
 * @param fn (JSValue)
 * @param n (int)
 * @param p (Rep*)
 * @return (bool)
 */
static bool rep_call(JSContext* cx, JSString* s, JSValue fn, int n, Rep* p) {
    int argc = n + 2 + (p->names != NULL);
    for (size_t at = 0; at < p->all.n; at += 2 * (size_t)n) {
        const i32* caps = p->all.p + at;
        JSValue* v      = p->vals->v;
        for (int i = 0; i < n; i++)
            v[i] = cap(cx, s, caps, i);
        v[n]     = js_int(caps[0]);
        v[n + 1] = vcell(s);
        if (p->names)
            v[n + 2] = groups_object(cx, p->names, v, n);
        JSValue r = jv_call(cx, fn, JS_UNDEFINED, argc, v);
        if (r == JS_EXCEPTION || (r = jv_to_str(cx, r)) == JS_EXCEPTION || TICK(cx))
            return false;
        sb_put_range(cx->rt, &p->b, s, p->last, (u32)caps[0]);
        sb_put_str(cx->rt, &p->b, as_str(r));
        p->last = (u32)caps[1];
    }
    return true;
}

/**
 * Replace in a pristine RegExp, by the function fn or else by the template tpl.
 * @param cx (JSContext*)
 * @param r (JSRegExp*)
 * @param s (JSString*)
 * @param fn (JSValue)
 * @param tpl (JSString*)
 * @return (JSValue)
 */
static JSValue fast_replace(JSContext* cx, JSRegExp* r, JSString* s, JSValue fn, JSString* tpl) {
    int n   = re_ngroups(r->re);
    Rep p   = {.tpl = tpl, .names = group_names(cx, r), .vals = valarray_new(cx->rt, (u32)n + 3)};
    p.plain = tpl && !has_char(cx, tpl, '$');
    if (n > 100000)
        return jerr_range(cx, "Maximum call stack size exceeded");
    bool (*step)(JSContext*, JSString*, const i32*, int, void*) = tpl ? rep_template : rep_collect;
    bool ok                                                     = true;
    if (r->re_flags & RE_GLOBAL)
        ok = each_match(cx, r, s, step, &p);
    else {
        Caps k;
        int m = exec_caps(cx, r, s, &k);
        ok    = m >= 0;
        if (m > 0)
            ok = k.n == n ? step(cx, s, k.p, n, &p) : true;
        if (m >= 0)
            caps_free(&k);
    }
    if (ok && fn)
        ok = rep_call(cx, s, fn, n, &p);
    vec_free(&p.all);
    if (!ok) {
        sb_free(&p.b);
        return JS_EXCEPTION;
    }
    if (!p.last && !p.b.n && !p.b.overflow) {
        sb_free(&p.b);
        return vcell(s);
    }
    sb_put_range(cx->rt, &p.b, s, p.last, jstr_len(s));
    return sb_done(cx, &p.b);
}

/**
 * Process one result of the observable form of replace.
 * @param cx (JSContext*)
 * @param s (JSString*)
 * @param res (JSValue)
 * @param fn (JSValue)
 * @param tpl (JSString*)
 * @param p (Rep*)
 * @return (bool)
 */
static bool slow_step(JSContext* cx, JSString* s, JSValue res, JSValue fn, JSString* tpl, Rep* p) {
    JSObject* o = as_obj(res);
    i64 n;
    f64 pos;
    if (!jv_length(cx, o, &n))
        return false;
    n         = MAX(n, 1);
    JSValue v = result_text(cx, res), t = v;
    if (v == JS_EXCEPTION || (v = jo_get(cx, o, AK(index), res)) == JS_EXCEPTION ||
        !jv_to_integer(cx, v, &pos))
        return false;
    u32 at  = (u32)CLAMP(pos, 0.0, (f64)jstr_len(s));
    JList a = {0};
    jlist_push(cx, &a, t);
    for (i64 i = 1; i < n; i++) {
        PropKey k;
        if (!jv_to_key(cx, jv_i64(i), &k) || (v = jo_get(cx, o, k, res)) == JS_EXCEPTION)
            return false;
        if (!js_is_undefined(v) && (v = jv_to_str(cx, v)) == JS_EXCEPTION)
            return false;
        jlist_push(cx, &a, v);
        if (TICK(cx))
            return false;
        if (i > 400000) {
            jerr_range(cx, "Maximum call stack size exceeded");
            return false;
        }
    }
    JSValue named = jo_get(cx, o, AK(groups), res);
    if (named == JS_EXCEPTION)
        return false;
    if (fn) {
        jlist_push(cx, &a, js_int((i32)at));
        jlist_push(cx, &a, vcell(s));
        if (!js_is_undefined(named))
            jlist_push(cx, &a, named);
        v = jv_call(cx, fn, JS_UNDEFINED, (int)a.n, a.a->v);
        if (v == JS_EXCEPTION || (v = jv_to_str(cx, v)) == JS_EXCEPTION)
            return false;
        if (at < p->last)
            return true;
        sb_put_range(cx->rt, &p->b, s, p->last, at);
        sb_put_str(cx->rt, &p->b, as_str(v));
    } else {
        StrBuild sub = {0};
        if (!js_is_undefined(named) && (named = js_to_object(cx, named)) == JS_EXCEPTION)
            return false;
        if (!lib_substitute(cx, &sub, s, at, jstr_len(as_str(t)), a.a->v + 1, (int)n - 1, named,
                            tpl, as_str(t))) {
            sb_free(&sub);
            return false;
        }
        if (at < p->last) {
            sb_free(&sub);
            return true;
        }
        v = sb_done(cx, &sub);
        if (v == JS_EXCEPTION)
            return false;
        sb_put_range(cx->rt, &p->b, s, p->last, at);
        sb_put_str(cx->rt, &p->b, as_str(v));
    }
    p->last = (u32)MIN((u64)at + jstr_len(as_str(t)), (u64)jstr_len(s));
    return true;
}

/**
 * Implement RegExp.prototype[@@replace].
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue sym_replace(JSCall* c) {
    JSContext* cx = c->cx;
    JSObject* o   = this_object(c, "RegExp.prototype.@@replace");
    if (!o)
        return JS_EXCEPTION;
    JSString *s = FLAT_STR(ARG(0)), *tpl = NULL;
    JSValue fn = jv_is_callable(ARG(1)) ? ARG(1) : JS_EMPTY;
    if (!fn)
        tpl = FLAT_STR(ARG(1));
    if (pristine(cx, vcell(o)))
        return fast_replace(cx, (JSRegExp*)o, s, fn, tpl);
    int fl = read_flags(cx, o, NULL);
    if (fl < 0 || (fl & RE_GLOBAL && !put_index(cx, o, js_int(0))))
        return JS_EXCEPTION;
    JList results = {0};
    for (;;) {
        JSValue res = TRY(regexp_exec(cx, o, s));
        if (js_is_null(res))
            break;
        jlist_push(cx, &results, res);
        if (!(fl & RE_GLOBAL))
            break;
        JSValue t = TRY(result_text(cx, res));
        if ((!jstr_len(as_str(t)) && !bump_index(cx, o, s, fl & UNI)) || TICK(cx))
            return JS_EXCEPTION;
    }
    Rep p = {0};
    for (u32 i = 0; i < results.n; i++)
        if (!slow_step(cx, s, results.a->v[i], fn, tpl, &p)) {
            sb_free(&p.b);
            return JS_EXCEPTION;
        }
    sb_put_range(cx->rt, &p.b, s, p.last, jstr_len(s));
    return sb_done(cx, &p.b);
}

/**
 * Split by a pristine RegExp into at most lim pieces, without a splitter object.
 * @param cx (JSContext*)
 * @param r (JSRegExp*)
 * @param s (JSString*)
 * @param lim (u32)
 * @return (JSValue)
 */
static JSValue fast_split(JSContext* cx, JSRegExp* r, JSString* s, u32 lim) {
    JSObject* a = jo_new_array(cx, 0);
    u32 n = jstr_len(s), p = 0, q = 0;
    bool uni = r->re_flags & UNI, sticky = r->re_flags & RE_STICKY;
    Caps k;
    int m = 0;
    if (!lim)
        return vcell(a);
    caps_init(&k, r);
    if (!n && (m = run(cx, r, s, 0, k.p)) > 0)
        note_match(cx, r, s, k.p, k.n);
    while (q < n) {
        m = run(cx, r, s, q, k.p);
        if (m < 0 || TICK(cx)) {
            m = -1;
            break;
        }
        if (!m) {
            if (!sticky)
                break;
            q += unit_step(s, q, uni);
            continue;
        }
        note_match(cx, r, s, k.p, k.n);
        u32 at = (u32)k.p[0], e = (u32)k.p[1];
        m = 0;
        if (at >= n)
            break;
        if (e == p) {
            q = at + unit_step(s, at, uni);
            continue;
        }
        jo_array_push(cx, a, jstr_sub(cx, s, p, at));
        for (int i = 1; i < k.n && a->len < lim; i++)
            jo_array_push(cx, a, cap(cx, s, k.p, i));
        if (a->len >= lim) {
            p = UINT32_MAX;
            break;
        }
        p = e;
        q = e == at ? e + unit_step(s, e, uni) : e;
    }
    caps_free(&k);
    if (m < 0)
        return JS_EXCEPTION;
    if (p != UINT32_MAX && !m)
        jo_array_push(cx, a, jstr_sub(cx, s, p, n));
    return vcell(a);
}

/**
 * Append the captures of a match result to the array a, up to the length lim.
 * Returns undefined, or JS_EXCEPTION.
 * @param cx (JSContext*)
 * @param a (JSObject*)
 * @param res (JSValue)
 * @param lim (u32)
 * @return (JSValue)
 */
static JSValue push_captures(JSContext* cx, JSObject* a, JSValue res, u32 lim) {
    i64 n;
    if (!jv_length(cx, as_obj(res), &n))
        return JS_EXCEPTION;
    for (i64 i = 1; i < n && a->len < lim; i++) {
        PropKey k;
        if (TICK(cx) || !jv_to_key(cx, jv_i64(i), &k))
            return JS_EXCEPTION;
        jo_array_push(cx, a, TRY(jo_get(cx, as_obj(res), k, res)));
    }
    return JS_UNDEFINED;
}

/**
 * Implement RegExp.prototype[@@split].
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue sym_split(JSCall* c) {
    JSContext* cx = c->cx;
    JSObject* o   = this_object(c, "RegExp.prototype.@@split");
    if (!o)
        return JS_EXCEPTION;
    JSString* s = FLAT_STR(ARG(0));
    u32 lim     = UINT32_MAX;
    if ((js_is_undefined(ARG(1)) || js_is_int(ARG(1))) && pristine(cx, vcell(o)) &&
        species_pristine(cx))
        return fast_split(cx, (JSRegExp*)o, s, js_is_int(ARG(1)) ? (u32)js_as_int(ARG(1)) : lim);
    JSValue ctor = TRY(jo_species_ctor(cx, vcell(o), cx->in[I_RegExp])),
            v[2] = {vcell(o), JS_UNDEFINED};
    int fl       = read_flags(cx, o, &v[1]);
    if (fl < 0)
        return JS_EXCEPTION;
    if (!(fl & RE_STICKY))
        v[1] = TRY(jstr_concat(cx, as_str(v[1]), as_str(jstr_char(cx->rt, 'y'))));
    JSValue sp         = TRY(jv_construct(cx, ctor, 2, v, ctor));
    JSObject *splitter = as_obj(sp), *a = jo_new_array(cx, 0);
    if (!js_is_undefined(ARG(1)) && !js_to_u32(cx, ARG(1), &lim))
        return JS_EXCEPTION;
    if (!lim)
        return vcell(a);
    u32 n = jstr_len(s), p = 0;
    if (!n) {
        if (js_is_null(TRY(regexp_exec(cx, splitter, s))))
            jo_array_push(cx, a, vcell(s));
        return vcell(a);
    }
    for (u32 q = 0; q < n;) {
        i64 e = 0;
        if (TICK(cx) || !put_index(cx, splitter, js_int((i32)q)))
            return JS_EXCEPTION;
        JSValue res = TRY(regexp_exec(cx, splitter, s)), li;
        if (!js_is_null(res)) {
            li = TRY(jo_get(cx, splitter, AK(lastIndex), sp));
            if (!jv_to_length(cx, li, &e))
                return JS_EXCEPTION;
            e = MIN(e, (i64)n);
        }
        if (js_is_null(res) || e == p) {
            q += unit_step(s, q, fl & UNI);
            continue;
        }
        jo_array_push(cx, a, jstr_sub(cx, s, p, q));
        if (a->len == lim)
            return vcell(a);
        p = q = (u32)e;
        TRY(push_captures(cx, a, res, lim));
        if (a->len == lim)
            return vcell(a);
    }
    jo_array_push(cx, a, jstr_sub(cx, s, p, n));
    return vcell(a);
}

/**
 * Implement the getters for single flags; magic is an index into flag_defs.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue get_flag(JSCall* c) {
    JSContext* cx = c->cx;
    if (v_class(c->this_val, C_REGEXP))
        return js_bool(as_regexp(c->this_val)->re_flags & flag_defs[c->magic].bit);
    if (c->this_val == cx->in[I_RegExpPrototype])
        return JS_UNDEFINED;
    Buf b = {0};
    jv_describe(cx, c->this_val, &b);
    jerr_type(cx, "RegExp.prototype.%s getter called on %s " STR_FMT, flag_defs[c->magic].name,
              v_obj(c->this_val) ? "non-RegExp object" : "non-object", STR_ARG(buf_str(&b)));
    buf_free(&b);
    return JS_EXCEPTION;
}

/**
 * Implement the flags getter of RegExp.prototype.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue get_flags(JSCall* c) {
    JSContext* cx = c->cx;
    if (!v_obj(c->this_val))
        return jerr_value(cx, JS_TYPE_ERROR,
                          "RegExp.prototype.flags getter called on non-object %s", c->this_val);
    char b[ARRAY_LEN(flag_defs)];
    u32 n = 0;
    if (pristine(cx, c->this_val)) {
        for (size_t i = 0; i < ARRAY_LEN(flag_defs); i++)
            if (as_regexp(c->this_val)->re_flags & flag_defs[i].bit)
                b[n++] = flag_defs[i].ch;
    } else
        for (size_t i = 0; i < ARRAY_LEN(flag_defs); i++)
            if (jv_truthy(TRY(jo_get(cx, as_obj(c->this_val), atom_c(cx->rt, flag_defs[i].name),
                                     c->this_val))))
                b[n++] = flag_defs[i].ch;
    return vcell(jstr_latin1(cx->rt, (u8*)b, n));
}

/**
 * Implement the source getter: the pattern as it can stand between slashes.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue get_source(JSCall* c) {
    JSContext* cx = c->cx;
    if (!v_class(c->this_val, C_REGEXP)) {
        if (c->this_val == cx->in[I_RegExpPrototype])
            return CSTR("(?:)");
        return jerr_value(cx, JS_TYPE_ERROR,
                          "RegExp.prototype.source getter called on non-RegExp object %s",
                          c->this_val);
    }
    JSValue src = as_regexp(c->this_val)->source;
    JSString* s = jstr_flat(cx->rt, as_str(src));
    u32 n       = jstr_len(s);
    if (!n)
        return CSTR("(?:)");
    StrBuild b    = {0};
    bool in_class = false, changed = false;
    for (u32 i = 0; i < n; i++) {
        u32 u    = jstr_at(s, i);
        bool esc = u == '\\' && i + 1 < n;
        if (esc)
            u = jstr_at(s, ++i);
        else if (u == '[')
            in_class = true;
        else if (u == ']')
            in_class = false;
        const char* nl = u == '\n'     ? "\\n"
                         : u == '\r'   ? "\\r"
                         : u == 0x2028 ? "\\u2028"
                         : u == 0x2029 ? "\\u2029"
                                       : NULL;
        if (nl) {
            sb_puts(&b, nl);
            changed = true;
            continue;
        }
        if (esc)
            sb_put(&b, '\\');
        else if (u == '/' && !in_class) {
            sb_put(&b, '\\');
            changed = true;
        }
        sb_put(&b, u);
    }
    if (!changed) {
        sb_free(&b);
        return src;
    }
    return sb_done(cx, &b);
}

/**
 * Implement RegExp.prototype.toString.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue to_string(JSCall* c) {
    JSContext* cx = c->cx;
    JSObject* o   = this_object(c, "RegExp.prototype.toString");
    if (!o)
        return JS_EXCEPTION;
    JSValue src = TRY(jo_get(cx, o, AK(source), vcell(o)));
    src         = TRY(jv_to_str(cx, src));
    JSValue fl  = TRY(jo_get(cx, o, AK(flags), vcell(o)));
    fl          = TRY(jv_to_str(cx, fl));
    StrBuild b  = {0};
    sb_put(&b, '/');
    sb_put_str(cx->rt, &b, as_str(src));
    sb_put(&b, '/');
    sb_put_str(cx->rt, &b, as_str(fl));
    return sb_done(cx, &b);
}

/**
 * Implement RegExp.prototype.compile; legacy static properties limit it to this realm.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue compile(JSCall* c) {
    JSContext* cx = c->cx;
    JSRegExp* r   = (JSRegExp*)jb_this(c, C_REGEXP, "RegExp.prototype.compile");
    if (!r)
        return JS_EXCEPTION;
    if (r->cx != cx || r->legacy)
        return jerr_type(
            cx, "RegExp.prototype.compile called on a RegExp of another realm or of a subclass");
    JSValue p = ARG(0), f = ARG(1);
    if (v_class(p, C_REGEXP)) {
        if (!js_is_undefined(f))
            return jerr_type(cx, "Invalid flags supplied to RegExp constructor");
        f = as_regexp(p)->flags;
        p = as_regexp(p)->source;
    } else {
        p = js_is_undefined(p) ? AK(empty) : TRY(jv_to_str(cx, p));
        f = js_is_undefined(f) ? AK(empty) : TRY(jv_to_str(cx, f));
    }
    JSValue tmpl = TRY(vm_regexp_literal(cx, p, f));
    if (!r->owner)
        re_free(r->re);
    JSRegExp* t = as_regexp(tmpl);
    r->re       = t->re;
    r->re_flags = t->re_flags;
    r->source   = p;
    r->flags    = f;
    r->names    = NULL;
    r->owner    = tmpl;
    return set_last_index(cx, r, 0) ? vcell(r) : JS_EXCEPTION;
}

/**
 * Implement RegExp.escape.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue escape(JSCall* c) {
    JSContext* cx = c->cx;
    if (!v_str(ARG(0)))
        return jerr_value(cx, JS_TYPE_ERROR, "RegExp.escape: %s is not a string", ARG(0));
    JSString* s = jstr_flat(cx->rt, as_str(ARG(0)));
    StrBuild b  = {0};
    char t[8];
    for (u32 i = 0, n = jstr_len(s); i < n; i++) {
        u32 u           = jstr_at(s, i);
        const char* ctl = u >= 9 && u <= 13 ? strchr("\tt\nn\vv\ff\rr", (int)u) : NULL;
        if (unit_step(s, i, true) == 2) {
            sb_put(&b, u);
            sb_put(&b, jstr_at(s, ++i));
            continue;
        }
        if (!i && u < 128 && (ch_digit((int)u) || ch_alpha((int)u))) {
            snprintf(t, sizeof t, "\\x%02x", u);
            sb_puts(&b, t);
        } else if (u && u < 128 && strchr("^$\\.*+?()[]{}|/", (int)u)) {
            sb_put(&b, '\\');
            sb_put(&b, u);
        } else if (ctl) {
            sb_put(&b, '\\');
            sb_put(&b, (u8)ctl[1]);
        } else if ((u && u < 128 && strchr(",-=<>#&!%:;@~'`\"", (int)u)) || lib_ws(u) ||
                   (u >= 0xD800 && u < 0xE000)) {
            snprintf(t, sizeof t, u < 256 ? "\\x%02x" : "\\u%04x", u);
            sb_puts(&b, t);
        } else
            sb_put(&b, u);
    }
    return sb_done(cx, &b);
}

enum { L_INPUT = 10, L_MATCH, L_PAREN, L_LEFT, L_RIGHT };

static const struct {
    const char *name, *alias;
} legacy_names[] = {{"input", "$_"},
                    {"lastMatch", "$&"},
                    {"lastParen", "$+"},
                    {"leftContext", "$`"},
                    {"rightContext", "$'"}};

/**
 * State of the legacy static properties; NULL with a TypeError pending for a wrong `this`.
 * @param c (JSCall*)
 * @return (JSValue*)
 */
static JSValue* legacy_of(JSCall* c) {
    JSContext* cx = c->cx;
    if (c->this_val == cx->in[I_RegExp])
        return ((ValArray*)vptr(cx->in[I_RegExpLegacy]))->v;
    jerr_type(cx, "Receiver is not the RegExp constructor");
    return NULL;
}

/**
 * Implement the getters RegExp.$1 to $9, input, lastMatch and the others.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue legacy_get(JSCall* c) {
    JSContext* cx = c->cx;
    JSValue* v    = legacy_of(c);
    if (!v)
        return JS_EXCEPTION;
    if (!v[LEG_TEXT])
        return jerr_type(cx,
                         "The last match does not support the legacy static properties of RegExp");
    if (c->magic == L_INPUT)
        return v[LEG_INPUT];
    JSString* s      = as_str(v[LEG_TEXT]);
    const JSValue* p = c->magic < L_INPUT    ? v + LEG_CAPS + 2 * c->magic
                       : c->magic == L_PAREN ? v + LEG_LAST
                                             : v + LEG_CAPS;
    i32 a = js_as_int(p[0]), b = js_as_int(p[1]);
    if (a < 0)
        return AK(empty);
    if (c->magic == L_LEFT) {
        b = a;
        a = 0;
    }
    if (c->magic == L_RIGHT) {
        a = b;
        b = (i32)jstr_len(s);
    }
    return jstr_sub(cx, s, (u32)a, (u32)b);
}

/**
 * Implement the setter of RegExp.input.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue legacy_set(JSCall* c) {
    JSContext* cx = c->cx;
    JSValue* v    = legacy_of(c);
    if (!v)
        return JS_EXCEPTION;
    v[LEG_INPUT] = TRY(jv_to_str(cx, ARG(0)));
    return JS_UNDEFINED;
}

/**
 * Create the RegExp constructor, its prototype and the matchAll iterator.
 * @param cx (JSContext*)
 * @return (void)
 */
void js_init_regexp(JSContext* cx) {
    cx->in[I_RegExpCache] = vcell(valarray_new(cx->rt, CACHE_SIZE));
    ValArray* leg         = valarray_new(cx->rt, LEG_SIZE);
    for (int i = 0; i < LEG_SIZE; i++)
        leg->v[i] = js_int(i < LEG_CAPS + 2 ? 0 : -1);
    leg->v[LEG_TEXT] = leg->v[LEG_INPUT] = AK(empty);
    cx->in[I_RegExpLegacy]               = vcell(leg);
    JSObject* res                        = jo_new_array(cx, 0);
    jo_add(cx, res, AK(index), js_int(0), PA_WEC);
    jo_add(cx, res, AK(input), AK(empty), PA_WEC);
    jo_add(cx, res, AK(groups), JS_UNDEFINED, PA_WEC);
    cx->in[I_RegExpResult] = vcell(res);

    JSValue f = jb_class(cx, "RegExp", regexp_ctor, 2, 0, JB_CTOR, I_RegExp, I_RegExpPrototype,
                         JS_UNDEFINED, JS_UNDEFINED),
            p = cx->in[I_RegExpPrototype];
    static const JSPropDef st[] = {JS_GETTER("@@species", lib_species, 0),
                                   JS_METHOD("escape", escape, 1, 0)};
    static const JSPropDef pr[] = {
        JS_METHOD("exec", exec, 1, 0),
        JS_METHOD("test", test, 1, 0),
        JS_METHOD("toString", to_string, 0, 0),
        JS_METHOD("compile", compile, 2, 0),
        JS_GETTER("flags", get_flags, 0),
        JS_GETTER("source", get_source, 0),
        JS_METHOD("@@match", sym_match, 1, 0),
        JS_METHOD("@@matchAll", sym_match_all, 1, 0),
        JS_METHOD("@@replace", sym_replace, 2, 0),
        JS_METHOD("@@search", sym_search, 1, 0),
        JS_METHOD("@@split", sym_split, 2, 0),
    };
    JB_PROPS(cx, f, st);
    JB_PROPS(cx, p, pr);
    for (size_t i = 0; i < ARRAY_LEN(flag_defs); i++)
        js_define_props(cx, p, &(JSPropDef)JS_GETTER(flag_defs[i].name, get_flag, (i16)i), 1);
    cx->in[I_RegExpExec] = js_get(cx, p, S("exec"));
    for (int i = 1; i < 10; i++) {
        char n[3] = {'$', (char)('0' + i), 0};
        js_define_props(cx, f, &(JSPropDef)JS_GETTER(n, legacy_get, (i16)i), 1);
    }
    for (int i = 0; i < (int)ARRAY_LEN(legacy_names); i++) {
        JSPropDef d = JS_GETTER(legacy_names[i].name, legacy_get, (i16)(L_INPUT + i));
        if (!i)
            d.setter = legacy_set;
        js_define_props(cx, f, &d, 1);
        d.name = legacy_names[i].alias;
        js_define_props(cx, f, &d, 1);
    }
    JSValue ip = jb_proto(cx, I_RegExpStringIteratorPrototype, cx->in[I_IteratorPrototype]);
    static const JSPropDef it[] = {JS_METHOD("next", iter_next, 0, 0),
                                   JS_STRC("@@toStringTag", "RegExp String Iterator")};
    JB_PROPS(cx, ip, it);
}
