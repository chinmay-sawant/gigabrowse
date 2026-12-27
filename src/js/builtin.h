#ifndef JS_BUILTIN_H
#define JS_BUILTIN_H
#include "internal.h"
#define JS_GETTER(n, f, mg)                                                                        \
    {.name = n, .kind = JS_DEF_ACCESSOR, .attrs = JS_CONFIGURABLE, .fn = f, .magic = mg}
#define JS_STRC(n, s) {.name = n, .kind = JS_DEF_STR, .attrs = JS_CONFIGURABLE, .str = s}
#define JS_NUMC(n, v) {.name = n, .kind = JS_DEF_NUM, .attrs = 0, .num = v}

enum { JB_CTOR = NK_CTOR, JB_CTOR_ONLY = NK_CTOR_ONLY };

JSValue jb_class(JSContext* cx, const char* name, JSNative fn, int length, int magic, int kind,
                 Intrinsic ctor_slot, Intrinsic proto_slot, JSValue proto, JSValue parent);
JSValue jb_hidden(JSContext* cx, const char* name, JSNative fn, JSValue proto);
void jb_global(JSContext* cx, const char* name, JSValue v);
JSValue jb_method(JSContext* cx, JSValue obj, const char* name, JSNative fn, int length, int magic);
JSValue jb_proto(JSContext* cx, Intrinsic slot, JSValue parent);
#define JB_PROPS(cx, obj, table) js_define_props((cx), (obj), (table), ARRAY_LEN(table))
JSValue jb_incompatible(JSContext* cx, const char* method, JSValue v);
JSObject* jb_this(JSCall* c, ObjClass cls, const char* method);
JSValue lib_species(JSCall* c);
bool lib_list_from_array(JSContext* cx, JSValue v, JList* out);
bool lib_ws(u32 unit);
bool lib_array_plain(JSContext* cx, const JSObject* o);
bool lib_substitute(JSContext* cx, StrBuild* b, JSString* s, u32 pos, u32 matched,
                    const JSValue* caps, int ncaps, JSValue named, JSString* tpl, JSString* text);
int lib_is_regexp(JSContext* cx, JSValue v);
JSValue lib_regexp_new(JSContext* cx, JSValue source, JSValue flags);
int lib_collate(JSContext* cx, JSString* a, JSString* b);
JSValue lib_not_applicable(JSContext* cx, JSValue v);
#define ARG(i) js_argn(c, (i))
#endif
