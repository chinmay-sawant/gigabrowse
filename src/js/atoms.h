#ifndef JS_ATOMS_H
#define JS_ATOMS_H
// clang-format off
#define KEYWORDS(Y)                                                                                \
    Y(break_, "break") Y(case_, "case") Y(catch_, "catch") Y(class_, "class") Y(const_, "const")   \
    Y(continue_, "continue") Y(debugger_, "debugger") Y(default_, "default") Y(delete_, "delete")  \
    Y(do_, "do") Y(else_, "else") Y(enum_, "enum") Y(export_, "export") Y(extends_, "extends")     \
    Y(false_, "false") Y(finally_, "finally") Y(for_, "for") Y(function_, "function")              \
    Y(if_, "if") Y(import_, "import") Y(in_, "in") Y(instanceof_, "instanceof") Y(new_, "new")     \
    Y(null_, "null") Y(return_, "return") Y(super_, "super") Y(switch_, "switch")                  \
    Y(this_, "this") Y(throw_, "throw") Y(true_, "true") Y(try_, "try") Y(typeof_, "typeof")       \
    Y(var_, "var") Y(void_, "void") Y(while_, "while") Y(with_, "with") Y(yield_, "yield")         \
    Y(let_, "let") Y(static_, "static") Y(await_, "await") Y(implements_, "implements")            \
    Y(interface_, "interface") Y(package_, "package") Y(private_, "private")                       \
    Y(protected_, "protected") Y(public_, "public")
// clang-format on
// clang-format off
#define ATOMS(X, Y)                                                                                \
    X(async) X(of) X(get) X(set) X(accessor) X(from) X(as) X(target) X(meta) X(eval) X(arguments)  \
    X(constructor) X(prototype) X(length) X(name) X(message) X(stack) X(cause) X(errors) X(error)  \
    X(suppressed) X(toString) X(valueOf) X(toLocaleString) X(toJSON) X(value) X(done) X(next)      \
    X(writable) X(enumerable) X(configurable) X(callee) X(caller) X(index) X(input) X(groups)      \
    X(indices) X(raw) X(lastIndex) X(source) X(flags) X(exec) X(global) X(unicode) X(sticky)       \
    X(hasIndices) X(ignoreCase) X(multiline) X(dotAll) X(unicodeSets) X(resolve) X(reject)         \
    X(promise) X(then) X(status) X(reason) X(fulfilled) X(rejected) X(proxy) X(revoke) X(join)     \
    X(concat) X(size) X(has) X(add) X(keys) X(values) X(entries) X(forEach) X(isArray) X(type)     \
    X(using) X(json) X(url) X(anonymous) X(undefined) X(object) X(boolean) X(number) X(string)     \
    X(symbol) X(bigint) X(Infinity) X(NaN) X(globalThis) X(Object) X(Function) X(Array) X(Error)   \
    X(Symbol) X(Promise) X(getPrototypeOf) X(setPrototypeOf) X(isExtensible) X(preventExtensions)  \
    X(getOwnPropertyDescriptor) X(defineProperty) X(deleteProperty) X(ownKeys) X(apply)            \
    X(construct) X(buffer) X(byteLength) X(byteOffset) X(maxByteLength) X(stackTraceLimit)         \
    X(prepareStackTrace) X(with) X(copyWithin) X(fill) X(find) X(findIndex) X(findLast)            \
    X(findLastIndex) X(flat) X(flatMap) X(includes) X(toReversed) X(toSorted) X(toSpliced)         \
    X(assertType) X(defaultv) Y(empty, "") Y(proto, "__proto__") Y(use_strict, "use strict")       \
    Y(new_target, "new.target") Y(v_home, "%home") Y(v_func, "%func")                              \
    Y(star_default, "*default*") Y(star, "*") Y(dflt, "default") Y(comma, ",") Y(anon_fn, "")      \
    Y(fields_init, "<instance_members_" "initializer>") Y(static_init, "<static_initializer>")     \
    Y(obj_Object, "[object Object]") Y(v_ns, "*namespace*") Y(v_dispose, "%dispose")
// clang-format on
// clang-format off
#define SYMBOLS(X) \
    X(iterator) X(asyncIterator) X(hasInstance) X(toPrimitive) X(toStringTag) X(species) X(isConcatSpreadable) X(unscopables) \
    X(match) X(matchAll) X(replace) X(search) X(split) X(dispose) X(asyncDispose) X(errorStack)
// clang-format on

typedef enum AtomId {

#define X(n) A_##n,
#define Y(n, s) A_##n,
    A_none,
    KEYWORDS(Y) ATOMS(X, Y)
#undef X
#undef Y
#define X(n) SYM_##n,
        SYMBOLS(X)
#undef X
            ATOM_COUNT
} AtomId;
#endif
