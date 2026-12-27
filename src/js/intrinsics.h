#ifndef JS_INTRINSICS_H
#define JS_INTRINSICS_H
// clang-format off
#define INTRINSICS(X) \
    X(ObjectPrototype) X(Object) X(FunctionPrototype) X(Function) X(ArrayPrototype) X(Array) X(ErrorPrototype) X(Error) \
    X(TypeErrorPrototype) X(TypeError) X(RangeErrorPrototype) X(RangeError) X(SyntaxErrorPrototype) X(SyntaxError) \
    X(ReferenceErrorPrototype) X(ReferenceError) X(URIErrorPrototype) X(URIError) X(EvalErrorPrototype) X(EvalError) \
    X(AggregateErrorPrototype) X(AggregateError) X(SuppressedErrorPrototype) X(SuppressedError) \
    X(IteratorPrototype) X(Iterator) X(AsyncIteratorPrototype) X(ArrayIteratorPrototype) X(MapIteratorPrototype) X(SetIteratorPrototype) \
    X(StringIteratorPrototype) X(RegExpStringIteratorPrototype) X(AsyncFromSyncIteratorPrototype) X(WrapForValidIteratorPrototype) \
    X(IteratorHelperPrototype) X(GeneratorFunctionPrototype) X(GeneratorFunction) X(GeneratorPrototype) \
    X(AsyncGeneratorFunctionPrototype) X(AsyncGeneratorFunction) X(AsyncGeneratorPrototype) X(AsyncFunctionPrototype) X(AsyncFunction) \
    X(PromisePrototype) X(Promise) X(SymbolPrototype) X(Symbol) X(BooleanPrototype) X(Boolean) X(NumberPrototype) X(Number) \
    X(StringPrototype) X(String) X(BigIntPrototype) X(BigInt) X(MapPrototype) X(Map) X(SetPrototype) X(Set) X(WeakMapPrototype) X(WeakMap) \
    X(WeakSetPrototype) X(WeakSet) X(WeakRefPrototype) X(WeakRef) X(FinalizationRegistryPrototype) X(FinalizationRegistry) \
    X(RegExpPrototype) X(RegExp) X(DatePrototype) X(Date) X(Proxy) X(ArrayBufferPrototype) X(ArrayBuffer) X(SharedArrayBufferPrototype) \
    X(SharedArrayBuffer) X(DataViewPrototype) X(DataView) X(TypedArrayPrototype) X(TypedArray) \
    X(Int8ArrayPrototype) X(Uint8ArrayPrototype) X(Uint8ClampedArrayPrototype) X(Int16ArrayPrototype) X(Uint16ArrayPrototype) \
    X(Int32ArrayPrototype) X(Uint32ArrayPrototype) X(Float16ArrayPrototype) X(Float32ArrayPrototype) X(Float64ArrayPrototype) \
    X(BigInt64ArrayPrototype) X(BigUint64ArrayPrototype) X(Int8Array) X(Uint8Array) X(Uint8ClampedArray) X(Int16Array) X(Uint16Array) \
    X(Int32Array) X(Uint32Array) X(Float16Array) X(Float32Array) X(Float64Array) X(BigInt64Array) X(BigUint64Array) \
    X(DisposableStackPrototype) X(AsyncDisposableStackPrototype) X(ThrowTypeError) X(eval) X(ArrayProto_values) X(ArrayProto_toString) \
    X(ObjProto_toString) X(ArrayIteratorNext) X(GeneratorNext) X(PromiseThen) X(PromiseResolve) X(MapIteratorNext) X(SetIteratorNext) \
    X(StringProto_iterator) X(StringIteratorNext) X(AsyncGeneratorNext) X(AbstractModuleSource) \
    X(IntlFallbackSymbol) X(IntlLocalePrototype) X(IntlCollatorPrototype) X(IntlCollator) X(IntlNumberFormatPrototype) X(IntlNumberFormat) \
    X(IntlDateTimeFormatPrototype) X(IntlDateTimeFormat) X(IntlPluralRulesPrototype) X(IntlRelativeTimeFormatPrototype) \
    X(IntlListFormatPrototype) X(IntlDisplayNamesPrototype) X(IntlDurationFormatPrototype) X(IntlSegmenterPrototype) \
    X(IntlSegmentsPrototype) X(IntlSegmentIteratorPrototype) X(IntlCache) \
    X(TemporalInstantPrototype) X(TemporalZonedDateTimePrototype) X(TemporalPlainDateTimePrototype) X(TemporalPlainDatePrototype) \
    X(TemporalPlainTimePrototype) X(TemporalPlainYearMonthPrototype) X(TemporalPlainMonthDayPrototype) X(TemporalDurationPrototype) \
    X(RegExpExec) X(RegExpResult) X(RegExpLegacy) X(RegExpCache) X(CallSitePrototype) X(StackAccessor) \
    X(WasmCompileErrorPrototype) X(WasmLinkErrorPrototype) X(WasmRuntimeErrorPrototype) X(WasmModulePrototype) X(WasmInstancePrototype) \
    X(WasmMemoryPrototype) X(WasmTablePrototype) X(WasmGlobalPrototype) X(WasmTagPrototype) X(WasmExceptionPrototype) \
    X(WasmPending)
// clang-format on

typedef enum Intrinsic {

#define X(n) I_##n,
    INTRINSICS(X)
#undef X
        I_COUNT,
    I_NONE = I_COUNT
} Intrinsic;
#endif
