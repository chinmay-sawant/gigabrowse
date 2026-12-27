#include "builtin.h"

/**
 * Implement Symbol(description), which refuses new.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue symbol_ctor(JSCall* c) {
    JSContext* cx = c->cx;
    if (!js_is_undefined(c->new_target))
        return jerr_type(cx, "Symbol is not a constructor");
    JSValue d   = js_is_undefined(ARG(0)) ? JS_UNDEFINED : TRY(jv_to_str(cx, ARG(0)));
    JSSymbol* s = gc_alloc(cx->rt, sizeof *s, T_SYMBOL);
    s->desc     = d;
    return vcell(s);
}

/**
 * Implement Symbol.for with the registry shared by all realms of the runtime.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue symbol_for(JSCall* c) {
    JSContext* cx = c->cx;
    JSValue k     = TRY(jv_to_str(cx, ARG(0)));
    HashTab* t    = cx->rt->symbol_registry;
    if (!t)
        t = cx->rt->symbol_registry = hash_new(cx->rt);
    JSValue v = hash_get(cx->rt, t, k);
    if (v)
        return v;
    JSSymbol* s             = gc_alloc(cx->rt, sizeof *s, T_SYMBOL);
    s->kind                 = SYM_REGISTERED;
    s->desc                 = k;
    cx->rt->symbol_registry = hash_set(cx->rt, t, k, vcell(s));
    return vcell(s);
}

/**
 * Implement Symbol.keyFor.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue key_for(JSCall* c) {
    if (!js_is_symbol(ARG(0)))
        return jerr_value(c->cx, JS_TYPE_ERROR, "%s is not a symbol", ARG(0));
    return as_sym(ARG(0))->kind == SYM_REGISTERED ? as_sym(ARG(0))->desc : JS_UNDEFINED;
}

/**
 * Implement ThisSymbolValue; m names the method in the TypeError.
 * @param c (JSCall*)
 * @param m (const char*)
 * @return (JSValue)
 */
static JSValue this_symbol(JSCall* c, const char* m) {
    if (js_is_symbol(c->this_val))
        return c->this_val;
    if (v_class(c->this_val, C_SYMBOL))
        return as_box(c->this_val)->v;
    return jb_incompatible(c->cx, m, c->this_val);
}

/**
 * Implement Symbol.prototype.toString.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue sym_to_string(JSCall* c) {
    JSContext* cx = c->cx;
    JSValue s = TRY(this_symbol(c, "Symbol.prototype.toString")), d = as_sym(s)->desc;
    JSValue r = TRY(jstr_concat(cx, as_str(CSTR("Symbol(")), as_str(v_str(d) ? d : AK(empty))));
    return jstr_concat(cx, as_str(r), as_str(CSTR(")")));
}

/**
 * Implement Symbol.prototype.valueOf and [Symbol.toPrimitive].
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue sym_value_of(JSCall* c) { return this_symbol(c, "Symbol.prototype.valueOf"); }

/**
 * Implement the getter Symbol.prototype.description.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue sym_description(JSCall* c) {
    JSValue s = this_symbol(c, "Symbol.prototype.description");
    return s == JS_EXCEPTION ? s : as_sym(s)->desc;
}

/**
 * Implement Boolean as a conversion, and as a wrapper object with new.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue boolean_ctor(JSCall* c) {
    JSValue b = js_bool(jv_truthy(ARG(0)));
    if (js_is_undefined(c->new_target))
        return b;
    JSContext* cx = c->cx;
    JSValue p     = TRY(jo_create_from_ctor(cx, c->new_target, I_BooleanPrototype));
    return jo_wrap_primitive(cx, C_BOOLEAN, b, p);
}

/**
 * Implement Boolean.prototype.valueOf and toString.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue boolean_value(JSCall* c) {
    JSContext* cx = c->cx;
    JSValue v     = v_class(c->this_val, C_BOOLEAN) ? as_box(c->this_val)->v : c->this_val;
    if (!js_is_bool(v))
        return jb_incompatible(
            cx, c->magic ? "Boolean.prototype.toString" : "Boolean.prototype.valueOf", v);
    return !c->magic ? v : v == JS_TRUE ? AK(true_) : AK(false_);
}

/**
 * Install Symbol with the well-known symbols, and Boolean.
 * @param cx (JSContext*)
 * @return (void)
 */
void lib_symbol(JSContext* cx) {
    JSValue f = jb_class(cx, "Symbol", symbol_ctor, 0, 0, JB_CTOR, I_Symbol, I_SymbolPrototype,
                         JS_UNDEFINED, JS_UNDEFINED),
            p = cx->in[I_SymbolPrototype];
    static const JSPropDef st[] = {JS_METHOD("for", symbol_for, 1, 0),
                                   JS_METHOD("keyFor", key_for, 1, 0)};
    static const JSPropDef pr[] = {JS_METHOD("toString", sym_to_string, 0, 0),
                                   JS_METHOD("valueOf", sym_value_of, 0, 0),
                                   JS_GETTER("description", sym_description, 0),
                                   JS_STRC("@@toStringTag", "Symbol"),
                                   {.name   = "@@toPrimitive",
                                    .kind   = JS_DEF_METHOD,
                                    .attrs  = JS_CONFIGURABLE,
                                    .fn     = sym_value_of,
                                    .length = 1}};
    JB_PROPS(cx, f, st);
    for (int i = SYM_iterator; i < SYM_errorStack; i++) {
        Str n = js_str_atomic(cx, as_sym(cx->rt->atoms[i])->desc);
        js_define(cx, f, str_sub(n, 7, n.n), cx->rt->atoms[i], 0);
    }
    JB_PROPS(cx, p, pr);
    static const JSPropDef bo[] = {JS_METHOD("toString", boolean_value, 0, 1),
                                   JS_METHOD("valueOf", boolean_value, 0, 0)};
    p = jo_wrap_primitive(cx, C_BOOLEAN, JS_FALSE, cx->in[I_ObjectPrototype]);
    jb_class(cx, "Boolean", boolean_ctor, 1, 0, JB_CTOR, I_Boolean, I_BooleanPrototype, p,
             JS_UNDEFINED);
    JB_PROPS(cx, p, bo);
}
