#include "internal.h"
#include "parser.h"
#include "debug.h"

/**
 * Run compiled code as a function in the environment env.
 * @param cx (JSContext*)
 * @param c (FnCode*)
 * @param env (Env*)
 * @return (JSValue)
 */
static JSValue run_program(JSContext* cx, FnCode* c, Env* env) {
    return vm_run_code(cx, vm_closure(cx, c, env), JS_UNDEFINED, JS_UNDEFINED, 0, NULL);
}

/**
 * Run source text as a script, or as a module with JS_EVAL_MODULE.
 * @param cx (JSContext*)
 * @param src (Str)
 * @param filename (Str)
 * @param line (int)
 * @param flags (int)
 * @return (JSValue)
 */
JSValue js_eval(JSContext* cx, Str src, Str filename, int line, int flags) {
    if (UNLIKELY(cx->halted) && js_refuse(cx))
        return JS_EXCEPTION;
    if (flags & JS_EVAL_MODULE) {
        JSValue m = TRY(js_module_compile(cx, src, filename));
        return js_module_evaluate(cx, m);
    }
    Script* s = jscript_new(cx, src, filename, line);
    FnCode* c = jc_compile(cx, s, CK_SCRIPT, flags & JS_EVAL_STRICT, NULL, false);
    return c ? run_program(cx, c, NULL) : JS_EXCEPTION;
}

/**
 * Find the nearest real script on the stack.
 * @param cx (JSContext*)
 * @return (Script*)
 */
Script* jeval_referrer(JSContext* cx) {
    JSRuntime* rt = cx->rt;
    for (Frame* f = rt->fp; f > rt->frames; f--) {
        Script* s = f->code->script;
        return s->referrer ? s->referrer : s;
    }
    return NULL;
}

/**
 * Mark a script as eval code and record the place that called eval.
 * @param cx (JSContext*)
 * @param s (Script*)
 * @return (void)
 */
static void mark_eval(JSContext* cx, Script* s) {
    JSRuntime* rt = cx->rt;
    s->is_eval    = true;
    s->referrer   = jeval_referrer(cx);
    if (rt->fp > rt->frames) {
        s->origin    = rt->fp->code;
        s->origin_pc = (u32)(rt->fp->pc - rt->fp->code->bc);
    }
}

/**
 * Allow eval as long as code of a tool runs.
 * @param rt (JSRuntime*)
 * @param begins (bool) else it ends
 * @return (void)
 */
void js_tools_eval(JSRuntime* rt, bool begins) { rt->tools += begins ? 1 : -1; }

/**
 * Ask the host whether eval is allowed; false with an EvalError pending.
 * @param cx (JSContext*)
 * @param ask (const JSEvalAsk*)
 * @return (bool)
 */
static bool may_eval(JSContext* cx, const JSEvalAsk* ask) {
    if ((cx->rt->debug && cx->rt->debug->busy) || cx->rt->tools || !cx->rt->hooks.allow_eval ||
        cx->rt->hooks.allow_eval(cx, ask))
        return true;
    if (js_has_exception(cx))
        return false;
    js_throw_error(cx, JS_EVAL_ERROR,
                   "Refused to evaluate a string as JavaScript because 'unsafe-eval' is not an "
                   "allowed source of script");
    return false;
}

/**
 * Compile and run eval code in the given scope, or globally when scope is NULL. What is no string
 * and does not stand for one is returned as it is.
 * @param cx (JSContext*)
 * @param given (JSValue)
 * @param scope (ScopeInfo*)
 * @param env (Env*)
 * @param strict (bool)
 * @return (JSValue)
 */
static JSValue eval_code(JSContext* cx, JSValue given, ScopeInfo* scope, Env* env, bool strict) {
    JSValue src =
        v_obj(given) && cx->rt->hooks.eval_text ? cx->rt->hooks.eval_text(cx, given) : given;
    if (!v_str(src))
        return src;
    if (!may_eval(cx, &(JSEvalAsk){.code = src, .body = src, .argv = &given, .argc = 1}))
        return JS_EXCEPTION;
    Buf b = {0};
    jstr_to_buf(cx->rt, as_str(src), &b);
    Script* s = jscript_new(cx, buf_str(&b), S("<anonymous>"), 1);
    mark_eval(cx, s);
    buf_free(&b);
    FnCode* c = jc_compile(cx, s, CK_EVAL, strict, scope, false);
    return c ? run_program(cx, c, env) : JS_EXCEPTION;
}

/**
 * Implement indirect eval; a value that is no string is returned as it is.
 * @param cx (JSContext*)
 * @param src (JSValue)
 * @return (JSValue)
 */
JSValue jeval_indirect(JSContext* cx, JSValue src) { return eval_code(cx, src, NULL, NULL, false); }

/**
 * Implement direct eval in the caller's scope; returns a value that is no string as it is.
 * @param cx (JSContext*)
 * @param src (JSValue)
 * @param scope (ScopeInfo*)
 * @param env (Env*)
 * @param strict (bool)
 * @return (JSValue)
 */
JSValue jeval_direct(JSContext* cx, JSValue src, ScopeInfo* scope, Env* env, bool strict) {
    return eval_code(cx, src, scope, env, strict);
}

/**
 * Check that no declared name clashes with an existing one; false with an error pending.
 * @param cx (JSContext*)
 * @param d (const ValArray*)
 * @return (bool)
 */
static bool check_clashes(JSContext* cx, const ValArray* d) {
    for (u32 i = 0; i + 1 < d->h.aux; i += 2) {
        PropKey k = d->v[i];
        int kind  = js_as_int(d->v[i + 1]);
        bool lex = VK_IS_LEX(kind), clash = hash_find(cx->rt, cx->lex, k) != NULL;
        if (!clash && lex) {
            PropDesc p;
            int r = jo_get_own(cx, cx->global, k, &p);
            if (r < 0)
                return false;
            clash = r && !(p.flags & PA_C);
        }
        if (clash && kind != VK_MARK) {
            jerr_key(cx, JS_SYNTAX_ERROR, "Identifier '%s' has already been declared", k);
            return false;
        }
    }
    return true;
}

/**
 * Check that the global object can take each function and var; false with an error pending.
 * @param cx (JSContext*)
 * @param d (const ValArray*)
 * @return (bool)
 */
static bool check_declarable(JSContext* cx, const ValArray* d) {
    JSObject* g = cx->global;
    for (u32 i = 0; i + 1 < d->h.aux; i += 2) {
        PropKey k = d->v[i];
        PropDesc p;
        int kind = js_as_int(d->v[i + 1]);
        if (kind != VK_FUNC && kind != VK_VAR)
            continue;
        int r = jo_get_own(cx, g, k, &p), ext = r < 0 ? -1 : r ? 1 : jo_is_extensible(cx, g);
        if (ext < 0)
            return false;
        bool ok = r ? kind == VK_VAR || p.flags & PA_C ||
                          (!(p.flags & PA_ACC) && (p.flags & (PA_W | PA_E)) == (PA_W | PA_E))
                    : ext;
        if (!ok) {
            jerr_key(cx, JS_TYPE_ERROR,
                     r ? "Cannot redefine property: %s"
                       : "Cannot define global variable '%s', object is not extensible",
                     k);
            return false;
        }
    }
    return true;
}

/**
 * Create the global of one function, var or Annex B function; false with an error pending.
 * @param cx (JSContext*)
 * @param k (PropKey)
 * @param kind (int)
 * @param attrs (u32)
 * @return (bool)
 */
static bool create_global(JSContext* cx, PropKey k, int kind, u32 attrs) {
    JSObject* g = cx->global;
    PropDesc p;
    int r = jo_get_own(cx, g, k, &p);
    if (r < 0)
        return false;
    if (kind == VK_FUNC) {
        PropDesc nd = !r || p.flags & PA_C ? PD_DATA(JS_UNDEFINED, attrs)
                                           : (PropDesc){.value = JS_UNDEFINED,
                                                        .get   = JS_UNDEFINED,
                                                        .set   = JS_UNDEFINED,
                                                        .flags = PD_HAS_VALUE};
        return jo_define_or_throw(cx, g, k, &nd);
    }
    if (r)
        return true;
    if (kind == VK_MARK && (hash_find(cx->rt, cx->lex, k) || jo_is_extensible(cx, g) <= 0))
        return true;
    return jo_define_or_throw(cx, g, k, &PD_DATA(JS_UNDEFINED, attrs));
}

/**
 * Implement GlobalDeclarationInstantiation and EvalDeclarationInstantiation at global level.
 * d holds (name, VarKind) pairs, with VK_MARK for an Annex B function.
 * @param cx (JSContext*)
 * @param code (FnCode*)
 * @param d (ValArray*)
 * @param is_eval (bool)
 * @return (bool)
 */
bool jglobal_declare(JSContext* cx, FnCode* code, ValArray* d, bool is_eval) {
    JSRuntime* rt = cx->rt;
    if (!cx->lex)
        cx->lex = hash_new(rt);
    if (!check_clashes(cx, d) || !check_declarable(cx, d))
        return false;
    for (u32 i = 0; i + 1 < d->h.aux; i += 2) {
        PropKey k = d->v[i];
        int kind  = js_as_int(d->v[i + 1]);
        if (VK_IS_LEX(kind)) {
            Box* b     = gc_alloc(rt, sizeof(Box), T_BOX);
            b->name    = k;
            b->h.flags = kind == VK_CONST;
            cx->lex    = hash_set(rt, cx->lex, k, vcell(b));
            jshape_new_epoch(rt);
        } else if (!create_global(cx, k, kind, PA_W | PA_E | (is_eval ? PA_C : 0)))
            return false;
    }
    return true;
}

/**
 * Compile a parenthesized function expression and return the function.
 * @param cx (JSContext*)
 * @param text (Str)
 * @param url (Str)
 * @param line (int)
 * @param scope (ScopeInfo*)
 * @param env (Env*)
 * @return (JSValue)
 */
static JSValue compile_function_text(JSContext* cx, Str text, Str url, int line, ScopeInfo* scope,
                                     Env* env) {
    Script* s = jscript_new(cx, text, url, line);
    s->line   = line;
    if (!url.n) {
        mark_eval(cx, s);
        free((char*)s->url.p);
        s->url = (Str){str_dupz(S("<anonymous>")), 11};
    }
    FnCode* c = jc_compile(cx, s, CK_FUNCTION, false, scope, false);
    return c ? run_program(cx, c, env) : JS_EXCEPTION;
}

/**
 * Text that starts a function expression of a kind, with the opening parenthesis.
 * @param ff (int)
 * @return (const char*)
 */
static const char* fn_prefix(int ff) {
    return ff & FN_ASYNC ? ff & FN_GEN ? "(async function*" : "(async function"
           : ff & FN_GEN ? "(function*"
                         : "(function";
}

/**
 * Append the text of a dynamic function in the parentheses that make it an expression.
 * @param cx (JSContext*)
 * @param ff (int)
 * @param ask (const JSEvalAsk*)
 * @param b (Buf*)
 * @return (void)
 */
static void function_text(JSContext* cx, int ff, const JSEvalAsk* ask, Buf* b) {
    buf_printf(b, "%s anonymous(", fn_prefix(ff));
    jstr_to_buf(cx->rt, as_str(ask->params), b);
    buf_puts(b, S("\n) {\n"));
    jstr_to_buf(cx->rt, as_str(ask->body), b);
    buf_puts(b, S("\n})"));
}

/**
 * Implement CreateDynamicFunction; of ask everything but the code is given.
 * @param cx (JSContext*)
 * @param ff (int)
 * @param ask (JSEvalAsk*)
 * @param nt (JSValue)
 * @return (JSValue)
 */
JSValue jc_dynamic_function(JSContext* cx, int ff, JSEvalAsk* ask, JSValue nt) {
    JSValue params = ask->params;
    Buf b          = {0};
    if (cx->rt->hooks.allow_eval) {
        function_text(cx, ff, ask, &b);
        ask->code = vcell(jstr_utf8(cx->rt, str_sub(buf_str(&b), 1, b.n - 1)));
        b.n       = 0;
        if (!may_eval(cx, ask)) {
            buf_free(&b);
            return JS_EXCEPTION;
        }
    }
    if (jstr_len(as_str(params))) {
        buf_printf(&b, "%s anonymous(", fn_prefix(ff));
        jstr_to_buf(cx->rt, as_str(params), &b);
        buf_puts(&b, S("\n) {\n})"));
        JSValue r = compile_function_text(cx, buf_str(&b), S(""), 1, NULL, NULL);
        buf_free(&b);
        if (r == JS_EXCEPTION)
            return r;
    }
    function_text(cx, ff, ask, &b);
    JSValue f = compile_function_text(cx, buf_str(&b), S(""), 1, NULL, NULL);
    buf_free(&b);
    if (f == JS_EXCEPTION || !v_obj(nt))
        return f;
    Intrinsic d   = ff & FN_ASYNC
                        ? ff & FN_GEN ? I_AsyncGeneratorFunctionPrototype : I_AsyncFunctionPrototype
                    : ff & FN_GEN ? I_GeneratorFunctionPrototype
                                  : I_FunctionPrototype;
    JSValue proto = TRY(jo_create_from_ctor(cx, nt, d));
    jshape_set_proto(cx->rt, as_obj(f), proto);
    return f;
}

/**
 * Compile a function in the environment that nested `with` statements would leave behind.
 * The first scope is the outermost one.
 * @param cx (JSContext*)
 * @param name (Str)
 * @param params (const Str*)
 * @param nparams (int)
 * @param body (Str)
 * @param filename (Str)
 * @param line (int)
 * @param scopes (const JSValue*)
 * @param nscopes (int)
 * @return (JSValue)
 */
JSValue js_compile_function_in(JSContext* cx, Str name, const Str* params, int nparams, Str body,
                               Str filename, int line, const JSValue* scopes, int nscopes) {
    ScopeInfo* info = NULL;
    Env* env        = NULL;
    for (int i = 0; i < nscopes; i++) {
        ScopeInfo* si = gc_alloc(cx->rt, sizeof(ScopeInfo), T_SCOPEINFO);
        si->parent    = info;
        si->kind      = SC_WITH;
        si->has_env   = true;
        info          = si;
        Env* e        = gc_alloc(cx->rt, sizeof(Env) + sizeof(JSValue), T_ENV);
        e->h.aux      = 1;
        e->parent     = env;
        e->v[0]       = scopes[i];
        env           = e;
    }
    Buf b = {0};
    buf_puts(&b, S("(function "));
    buf_puts(&b, name);
    buf_putc(&b, '(');
    for (int i = 0; i < nparams; i++) {
        if (i)
            buf_puts(&b, S(", "));
        buf_puts(&b, params[i]);
    }
    buf_puts(&b, S(") {\n"));
    buf_puts(&b, body);
    buf_puts(&b, S("\n})"));
    JSValue f = compile_function_text(cx, buf_str(&b), filename.n ? filename : S("<anonymous>"),
                                      line - 1, info, env);
    buf_free(&b);
    return f;
}

/**
 * Compile a function from the texts of its parameters and body.
 * @param cx (JSContext*)
 * @param name (Str)
 * @param params (const Str*)
 * @param nparams (int)
 * @param body (Str)
 * @param filename (Str)
 * @param line (int)
 * @return (JSValue)
 */
JSValue js_compile_function(JSContext* cx, Str name, const Str* params, int nparams, Str body,
                            Str filename, int line) {
    return js_compile_function_in(cx, name, params, nparams, body, filename, line, NULL, 0);
}
