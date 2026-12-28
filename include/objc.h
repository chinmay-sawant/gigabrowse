#ifndef SHELL_OBJC_H
#define SHELL_OBJC_H
#define Point MacPoint
#define Rect MacRect
#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <objc/message.h>
#include <objc/runtime.h>
#undef Point
#undef Rect
#define T_(x) __typeof__(x)
#define MSG0(F, R, o, s) ((R (*)(id, SEL))F)((id)(o), sel_registerName(s))
#define MSG1(F, R, o, s, a) ((R (*)(id, SEL, T_(a)))F)((id)(o), sel_registerName(s), a)
#define MSG2(F, R, o, s, a, b) ((R (*)(id, SEL, T_(a), T_(b)))F)((id)(o), sel_registerName(s), a, b)
#define MSG3(F, R, o, s, a, b, c)                                                                  \
    ((R (*)(id, SEL, T_(a), T_(b), T_(c)))F)((id)(o), sel_registerName(s), a, b, c)
#define MSG4(F, R, o, s, a, b, c, d)                                                               \
    ((R (*)(id, SEL, T_(a), T_(b), T_(c), T_(d)))F)((id)(o), sel_registerName(s), a, b, c, d)
#define MSG(R, o, ...) MSG_X(objc_msgSend, R, o, __VA_ARGS__)
#define MSG_X(F, R, o, s, ...)                                                                     \
    PICKN_(__VA_ARGS__ __VA_OPT__(, ) MSG4, MSG3, MSG2, MSG1, MSG0)(F, R, o,                       \
                                                                    s __VA_OPT__(, ) __VA_ARGS__)
#define PICKN_(a, b, c, d, N, ...) N
#ifdef __x86_64__
#define MSG_BIG(R, o, ...) MSG_X(objc_msgSend_stret, R, o, __VA_ARGS__)
#else
#define MSG_BIG(R, o, ...) MSG_X(objc_msgSend, R, o, __VA_ARGS__)
#endif
#define MSG_RECT(o, ...) MSG_BIG(CGRect, o, __VA_ARGS__)
#define CLS(n) ((id)objc_getClass(n))
#define NEW(n) MSG(id, MSG(id, CLS(n), "alloc"), "init")
void* objc_autoreleasePoolPush(void);
void objc_autoreleasePoolPop(void* p);

typedef struct NSRange_ {
    unsigned long location, length;
} NSRange_;

#define NOT_FOUND ((unsigned long)INT64_MAX)
#endif
