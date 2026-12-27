#include "java_android.h"
#include <android/looper.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/timerfd.h>
#include <unistd.h>

#define LOCALS 64
#define POLL_MS 30
#define EMPTY 0x200B
#define TYPED_MAX 8000

typedef struct Job {
    void (*run)(JNIEnv* env, jobject activity, void* ud);
    void* ud;
    bool done;
} Job;

static struct {
    ANativeActivity* a;
    int jobs[2], timer;
    SoftSink* typed;
    jobject field;
    int round;
    u64 seen;
} g = {.jobs = {-1, -1}, .timer = -1};

static pthread_mutex_t job_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t job_done  = PTHREAD_COND_INITIALIZER;

/**
 * Forget what Java has thrown.
 * @param e (JNIEnv*)
 * @return (bool) whether there was something
 */
static bool threw(JNIEnv* e) {
    if (!(*e)->ExceptionCheck(e))
        return false;
    (*e)->ExceptionClear(e);
    return true;
}

/**
 * Find a method of an object.
 * @param e (JNIEnv*)
 * @param o (jobject) or NULL
 * @param name (const char*)
 * @param sig (const char*)
 * @return (jmethodID) NULL when there is none
 */
static jmethodID method(JNIEnv* e, jobject o, const char* name, const char* sig) {
    if (!o)
        return NULL;
    jclass k    = (*e)->GetObjectClass(e, o);
    jmethodID m = (*e)->GetMethodID(e, k, name, sig);
    (*e)->DeleteLocalRef(e, k);
    return threw(e) ? NULL : m;
}

/**
 * Call a method that returns an object.
 * @param e (JNIEnv*)
 * @param o (jobject)
 * @param name (const char*)
 * @param sig (const char*)
 * @return (jobject) or NULL
 */
static jobject ask(JNIEnv* e, jobject o, const char* name, const char* sig, ...) {
    jmethodID m = method(e, o, name, sig);
    if (!m)
        return NULL;
    va_list v;
    va_start(v, sig);
    jobject r = (*e)->CallObjectMethodV(e, o, m, v);
    va_end(v);
    return threw(e) ? NULL : r;
}

/**
 * Call a method that returns a boolean or an int.
 * @param e (JNIEnv*)
 * @param o (jobject)
 * @param name (const char*)
 * @param sig (const char*) ends in Z or I
 * @return (jint)
 */
static jint ask_int(JNIEnv* e, jobject o, const char* name, const char* sig, ...) {
    jmethodID m = method(e, o, name, sig);
    if (!m)
        return 0;
    va_list v;
    va_start(v, sig);
    const bool is_bool = sig[strlen(sig) - 1] == 'Z';
    jint r = is_bool ? (*e)->CallBooleanMethodV(e, o, m, v) : (*e)->CallIntMethodV(e, o, m, v);
    va_end(v);
    return threw(e) ? 0 : r;
}

/**
 * Call a method that returns nothing.
 * @param e (JNIEnv*)
 * @param o (jobject)
 * @param name (const char*)
 * @param sig (const char*)
 * @return (bool) false when it is not there or threw something
 */
static bool tell(JNIEnv* e, jobject o, const char* name, const char* sig, ...) {
    jmethodID m = method(e, o, name, sig);
    if (!m)
        return false;
    va_list v;
    va_start(v, sig);
    (*e)->CallVoidMethodV(e, o, m, v);
    va_end(v);
    return !threw(e);
}

/**
 * Make an object.
 * @param e (JNIEnv*)
 * @param class (const char*) with slashes
 * @param sig (const char*) of its constructor
 * @return (jobject) or NULL
 */
static jobject make(JNIEnv* e, const char* class, const char* sig, ...) {
    jclass k    = (*e)->FindClass(e, class);
    jmethodID m = k ? (*e)->GetMethodID(e, k, "<init>", sig) : NULL;
    if (threw(e) || !m)
        return NULL;
    va_list v;
    va_start(v, sig);
    jobject r = (*e)->NewObjectV(e, k, m, v);
    va_end(v);
    return threw(e) ? NULL : r;
}

/**
 * Call a static method that returns an object.
 * @param e (JNIEnv*)
 * @param class (const char*)
 * @param name (const char*)
 * @param sig (const char*)
 * @return (jobject) or NULL
 */
static jobject ask_class(JNIEnv* e, const char* class, const char* name, const char* sig, ...) {
    jclass k    = (*e)->FindClass(e, class);
    jmethodID m = k ? (*e)->GetStaticMethodID(e, k, name, sig) : NULL;
    if (threw(e) || !m)
        return NULL;
    va_list v;
    va_start(v, sig);
    jobject r = (*e)->CallStaticObjectMethodV(e, k, m, v);
    va_end(v);
    return threw(e) ? NULL : r;
}

/**
 * Make a Java string.
 * @param e (JNIEnv*)
 * @param s (Str)
 * @return (jstring) or NULL
 */
static jstring to_java(JNIEnv* e, Str s) {
    u16* u    = xmalloc((s.n + 1) * sizeof *u);
    size_t n  = utf8_to_utf16(s, u);
    jstring r = (*e)->NewString(e, u, (jsize)n);
    free(u);
    return threw(e) ? NULL : r;
}

/**
 * Append a Java string.
 * @param e (JNIEnv*)
 * @param s (jstring) or NULL
 * @param out (Buf*)
 * @return (bool) false for NULL
 */
static bool from_java(JNIEnv* e, jstring s, Buf* out) {
    if (!s)
        return false;
    const jsize n = (*e)->GetStringLength(e, s);
    u16* u        = xmalloc(((size_t)n + 1) * sizeof *u);
    (*e)->GetStringRegion(e, s, 0, n, u);
    utf16_to_utf8(u, (size_t)n, out);
    free(u);
    return !threw(e);
}

/**
 * Append what an object says it is.
 * @param e (JNIEnv*)
 * @param o (jobject)
 * @param out (Buf*)
 * @return (bool)
 */
static bool text_of(JNIEnv* e, jobject o, Buf* out) {
    return from_java(e, ask(e, o, "toString", "()Ljava/lang/String;"), out);
}

/**
 * Return a service of the system.
 * @param e (JNIEnv*)
 * @param activity (jobject)
 * @param name (const char*)
 * @return (jobject) or NULL
 */
static jobject service(JNIEnv* e, jobject activity, const char* name) {
    return ask(e, activity, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;",
               to_java(e, str_c(name)));
}

/**
 * Run a job with room for the objects it makes.
 * @param j (Job*)
 * @return (void)
 */
static void run(Job* j) {
    JNIEnv* e = g.a ? g.a->env : NULL;
    if (e && (*e)->PushLocalFrame(e, LOCALS) == 0) {
        j->run(e, g.a->clazz, j->ud);
        threw(e);
        (*e)->PopLocalFrame(e, NULL);
    }
    pthread_mutex_lock(&job_lock);
    j->done = true;
    pthread_cond_broadcast(&job_done);
    pthread_mutex_unlock(&job_lock);
}

/**
 * Looper callback: do the jobs that wait.
 * @param fd (int)
 * @param events (int)
 * @param ud (void*)
 * @return (int) 1: go on listening
 */
static int on_jobs(int fd, int events, void* ud) {
    Job* j;
    while (read(fd, &j, sizeof(Job*)) == (ssize_t)sizeof(Job*))
        run(j);
    return 1;
}

/**
 * Do the jobs that wait now, for a callback that takes a while.
 * @return (void)
 */
void java_serve(void) { on_jobs(g.jobs[0], 0, NULL); }

/**
 * Have a job done on the thread of the user interface, and wait for that.
 * @param f (void (*)(JNIEnv*, jobject, void*)) is not called when no activity is there
 * @param ud (void*)
 * @return (void)
 */
static void on_ui(void (*f)(JNIEnv*, jobject, void*), void* ud) {
    Job job = {f, ud, false}, *j = &job;
    if (g.jobs[1] < 0 || write(g.jobs[1], &j, sizeof(Job*)) != (ssize_t)sizeof(Job*))
        return;
    pthread_mutex_lock(&job_lock);
    while (!job.done)
        pthread_cond_wait(&job_done, &job_lock);
    pthread_mutex_unlock(&job_lock);
}

/**
 * Start or stop the clock by which the text is looked at.
 * @param on (bool)
 * @return (void)
 */
static void set_clock(bool on) {
    const struct timespec t = {0, on ? POLL_MS * 1000000L : 0};
    timerfd_settime(g.timer, 0, &(struct itimerspec){t, t}, NULL);
}

/**
 * Tell the browser what is in the field, if that has changed.
 * @param e (JNIEnv*)
 * @return (void)
 */
static void look(JNIEnv* e) {
    jobject text = ask(e, g.field, "getText", "()Landroid/text/Editable;");
    jstring s    = ask(e, text, "toString", "()Ljava/lang/String;");
    jclass k     = (*e)->FindClass(e, "android/view/inputmethod/BaseInputConnection");
    if (threw(e) || !s || !k)
        return;
    jint at[2];
    for (int i = 0; i < 2; i++) {
        jmethodID m =
            (*e)->GetStaticMethodID(e, k, i ? "getComposingSpanEnd" : "getComposingSpanStart",
                                    "(Landroid/text/Spannable;)I");
        at[i] = threw(e) || !m ? -1 : (*e)->CallStaticIntMethod(e, k, m, text);
        at[i] = threw(e) ? -1 : at[i];
    }
    static u16 u[TYPED_MAX];
    const jsize n = MIN((*e)->GetStringLength(e, s), TYPED_MAX);
    (*e)->GetStringRegion(e, s, 0, n, u);
    if (threw(e))
        return;
    const u64 now = str_hash(str_n((const char*)u, (size_t)n * sizeof *u)) ^ (u64)(u32)at[0] << 32 ^
                    (u64)(u32)at[1] << 1;
    if (now == g.seen)
        return;
    g.seen          = now;
    const jsize off = n && u[0] == EMPTY;
    g.typed(n ? u + off : NULL, (size_t)(n - off), at[0] - off, at[1] - off, g.round);
}

/**
 * Looper callback: the clock of the keyboard.
 * @param fd (int)
 * @param events (int)
 * @param ud (void*)
 * @return (int) 1
 */
static int on_clock(int fd, int events, void* ud) {
    u64 times;
    if (read(fd, &times, sizeof times) < 0 || !g.a || !g.field)
        return 1;
    JNIEnv* e = g.a->env;
    if ((*e)->PushLocalFrame(e, LOCALS) == 0) {
        look(e);
        threw(e);
        (*e)->PopLocalFrame(e, NULL);
    }
    return 1;
}

typedef struct Keyboard {
    bool on;
    SoftKind kind;
    int round;
} Keyboard;

/**
 * Make the field that input methods write into. The window belongs to our own drawing, so Android
 * never shows it.
 * @param e (JNIEnv*)
 * @param activity (jobject)
 * @return (void)
 */
static void make_field(JNIEnv* e, jobject activity) {
    enum { NEVER = 8 };

    jobject f = make(e, "android/widget/EditText", "(Landroid/content/Context;)V", activity);
    tell(e, f, "setImportantForAutofill", "(I)V", NEVER);
    tell(e, f, "setImportantForContentCapture", "(I)V", NEVER);
    jobject at = make(e, "android/view/ViewGroup$LayoutParams", "(II)V", 1, 1);
    if (f && at &&
        tell(e, activity, "addContentView",
             "(Landroid/view/View;Landroid/view/ViewGroup$LayoutParams;)V", f, at))
        g.field = (*e)->NewGlobalRef(e, f);
}

/**
 * Job: show the keyboard for a new text, or hide it.
 * @param e (JNIEnv*)
 * @param activity (jobject)
 * @param ud (void*) a Keyboard
 * @return (void)
 */
static void do_keyboard(JNIEnv* e, jobject activity, void* ud) {
    enum { TEXT = 1, NUMBER = 2, PHONE = 3, LINES = 0x20000, SENTENCES = 0x4000 };

    enum { SIGNED = 0x1000, DECIMAL = 0x2000, URI = 0x10, EMAIL = 0x20, SECRET = 0x80 };

    enum { GO = 2, NO_FULL = 0x2000000, NO_EXTRACT = 0x10000000, NO_LEARNING = 0x1000000 };

    static const int types[] = {
        [SOFT_TEXT] = TEXT | SENTENCES, [SOFT_LINES] = TEXT | LINES | SENTENCES,
        [SOFT_ADDRESS] = TEXT | URI,    [SOFT_EMAIL] = TEXT | EMAIL,
        [SOFT_PHONE] = PHONE,           [SOFT_NUMBER] = NUMBER | SIGNED | DECIMAL,
        [SOFT_PASSWORD] = TEXT | SECRET};
    const Keyboard* k = ud;
    jobject manager   = service(e, activity, "input_method");
    if (!k->on) {
        set_clock(false);
        jobject token = ask(e, g.field, "getWindowToken", "()Landroid/os/IBinder;");
        if (token)
            ask_int(e, manager, "hideSoftInputFromWindow", "(Landroid/os/IBinder;I)Z", token, 0);
        return;
    }
    if (!g.field)
        make_field(e, activity);
    g.round = k->round;
    g.seen  = 0;
    tell(e, g.field, "setImeOptions", "(I)V", GO | NO_FULL | NO_EXTRACT | NO_LEARNING);
    if (ask_int(e, g.field, "getInputType", "()I") != types[k->kind])
        tell(e, g.field, "setInputType", "(I)V", types[k->kind]);
    tell(e, g.field, "setText", "(Ljava/lang/CharSequence;)V", to_java(e, S("\xE2\x80\x8B")));
    tell(e, g.field, "setSelection", "(I)V", 1);
    ask_int(e, g.field, "requestFocus", "()Z");
    tell(e, manager, "restartInput", "(Landroid/view/View;)V", g.field);
    ask_int(e, manager, "showSoftInput", "(Landroid/view/View;I)Z", g.field, 0);
    look(e);
    set_clock(true);
}

/**
 * Show the keyboard on the screen for a new text, or hide it.
 * @param on (bool)
 * @param kind (SoftKind)
 * @param round (int) comes back with what is typed
 * @return (void)
 */
void java_keyboard(bool on, SoftKind kind, int round) {
    on_ui(do_keyboard, &(Keyboard){on, kind, round});
}

/**
 * Tell what a key types, by the layout of its keyboard.
 * @param ev (const AInputEvent*)
 * @param types (u32*) with the modifier keys that are held
 * @param plain (u32*) without
 * @return (void)
 */
void java_key_text(const AInputEvent* ev, u32* types, u32* plain) {
    enum { DEAD = 0x80000000u, SHIFT = AMETA_SHIFT_ON | AMETA_CAPS_LOCK_ON | AMETA_ALT_RIGHT_ON };

    *types = *plain = 0;
    if (!g.a)
        return;
    JNIEnv* e = g.a->env;
    if ((*e)->PushLocalFrame(e, LOCALS) != 0)
        return;
    jobject map    = ask_class(e, "android/view/KeyCharacterMap", "load",
                               "(I)Landroid/view/KeyCharacterMap;", AInputEvent_getDeviceId(ev));
    const int code = AKeyEvent_getKeyCode(ev), meta = AKeyEvent_getMetaState(ev);
    *types = (u32)ask_int(e, map, "get", "(II)I", code, meta & SHIFT);
    *plain = (u32)ask_int(e, map, "get", "(II)I", code, meta & AMETA_SHIFT_ON);
    *types &= ~DEAD;
    *plain &= ~DEAD;
    (*e)->PopLocalFrame(e, NULL);
}

typedef struct Texts {
    Str a, b;
    Buf* out;
    bool secret, ok;
} Texts;

/**
 * Job: append the text of the clipboard.
 * @param e (JNIEnv*)
 * @param activity (jobject)
 * @param ud (void*) a Texts
 * @return (void)
 */
static void do_clip_read(JNIEnv* e, jobject activity, void* ud) {
    Texts* t = ud;
    jobject clips =
        ask(e, service(e, activity, "clipboard"), "getPrimaryClip", "()Landroid/content/ClipData;");
    if (ask_int(e, clips, "getItemCount", "()I") < 1)
        return;
    jobject item = ask(e, clips, "getItemAt", "(I)Landroid/content/ClipData$Item;", 0);
    jobject text = ask(e, item, "coerceToText",
                       "(Landroid/content/Context;)Ljava/lang/CharSequence;", activity);
    t->ok        = text && text_of(e, text, t->out) && t->out->n > 0;
}

/**
 * Append the text of the clipboard. Android gives it only to the program in front.
 * @param out (Buf*)
 * @return (bool) false when there is none
 */
bool java_clip_read(Buf* out) {
    Texts t = {.out = out};
    on_ui(do_clip_read, &t);
    return t.ok;
}

/**
 * Job: put a text on the clipboard.
 * @param e (JNIEnv*)
 * @param activity (jobject)
 * @param ud (void*) a Texts
 * @return (void)
 */
static void do_clip_write(JNIEnv* e, jobject activity, void* ud) {
    const Texts* t = ud;
    jstring text   = to_java(e, t->a);
    jobject clip =
        ask_class(e, "android/content/ClipData", "newPlainText",
                  "(Ljava/lang/CharSequence;Ljava/lang/CharSequence;)Landroid/content/ClipData;",
                  to_java(e, S("")), text);
    if (t->secret) {
        jobject about = ask(e, clip, "getDescription", "()Landroid/content/ClipDescription;");
        jobject more  = make(e, "android/os/PersistableBundle", "()V");
        tell(e, more, "putBoolean", "(Ljava/lang/String;Z)V",
             to_java(e, S("android.content.extra.IS_SENSITIVE")), JNI_TRUE);
        tell(e, about, "setExtras", "(Landroid/os/PersistableBundle;)V", more);
    }
    if (clip)
        tell(e, service(e, activity, "clipboard"), "setPrimaryClip",
             "(Landroid/content/ClipData;)V", clip);
}

/**
 * Put a text on the clipboard.
 * @param s (Str)
 * @param secret (bool)
 * @return (void)
 */
void java_clip_write(Str s, bool secret) {
    on_ui(do_clip_write, &(Texts){.a = s, .secret = secret});
}

/**
 * Make an intent.
 * @param e (JNIEnv*)
 * @param action (const char*)
 * @return (jobject) or NULL
 */
static jobject intent(JNIEnv* e, const char* action) {
    return make(e, "android/content/Intent", "(Ljava/lang/String;)V", to_java(e, str_c(action)));
}

/**
 * Add a text to an intent.
 * @param e (JNIEnv*)
 * @param i (jobject)
 * @param name (const char*)
 * @param text (Str)
 * @return (void)
 */
static void put_extra(JNIEnv* e, jobject i, const char* name, Str text) {
    ask(e, i, "putExtra", "(Ljava/lang/String;Ljava/lang/String;)Landroid/content/Intent;",
        to_java(e, str_c(name)), to_java(e, text));
}

/**
 * Job: let the user choose whom to give an address.
 * @param e (JNIEnv*)
 * @param activity (jobject)
 * @param ud (void*) a Texts
 * @return (void)
 */
static void do_share(JNIEnv* e, jobject activity, void* ud) {
    const Texts* t = ud;
    jobject i      = intent(e, "android.intent.action.SEND");
    ask(e, i, "setType", "(Ljava/lang/String;)Landroid/content/Intent;",
        to_java(e, S("text/plain")));
    put_extra(e, i, "android.intent.extra.TEXT", t->a);
    if (t->b.n)
        put_extra(e, i, "android.intent.extra.SUBJECT", t->b);
    jobject ask_whom = ask_class(
        e, "android/content/Intent", "createChooser",
        "(Landroid/content/Intent;Ljava/lang/CharSequence;)Landroid/content/Intent;", i, NULL);
    jobject us      = ask(e, activity, "getComponentName", "()Landroid/content/ComponentName;");
    jobjectArray no = us ? (*e)->NewObjectArray(e, 1, (*e)->GetObjectClass(e, us), us) : NULL;
    if (no)
        ask(e, ask_whom, "putExtra",
            "(Ljava/lang/String;[Landroid/os/Parcelable;)Landroid/content/Intent;",
            to_java(e, S("android.intent.extra.EXCLUDE_COMPONENTS")), no);
    if (ask_whom)
        tell(e, activity, "startActivity", "(Landroid/content/Intent;)V", ask_whom);
}

/**
 * Show the sheet of the system for sharing an address.
 * @param url (Str)
 * @param title (Str)
 * @return (void)
 */
void java_share(Str url, Str title) { on_ui(do_share, &(Texts){.a = url, .b = title}); }

/**
 * Make an intent to see an address.
 * @param e (JNIEnv*)
 * @param url (Str)
 * @return (jobject) or NULL
 */
static jobject view_of(JNIEnv* e, Str url) {
    jobject uri = ask_class(e, "android/net/Uri", "parse", "(Ljava/lang/String;)Landroid/net/Uri;",
                            to_java(e, url));
    jobject i   = uri ? intent(e, "android.intent.action.VIEW") : NULL;
    ask(e, i, "setData", "(Landroid/net/Uri;)Landroid/content/Intent;", uri);
    ask(e, i, "addCategory", "(Ljava/lang/String;)Landroid/content/Intent;",
        to_java(e, S("android.intent.category.BROWSABLE")));
    return i;
}

/**
 * Job: open an address in the program it is for.
 * @param e (JNIEnv*)
 * @param activity (jobject)
 * @param ud (void*) a Texts
 * @return (void)
 */
static void do_view(JNIEnv* e, jobject activity, void* ud) {
    jobject i = view_of(e, ((const Texts*)ud)->a);
    if (i)
        tell(e, activity, "startActivity", "(Landroid/content/Intent;)V", i);
}

/**
 * Open an address in the program it is for.
 * @param url (const char*)
 * @return (void)
 */
void java_view(const char* url) { on_ui(do_view, &(Texts){.a = str_c(url)}); }

/**
 * Job: show the folder for downloads.
 * @param e (JNIEnv*)
 * @param activity (jobject)
 * @param ud (void*)
 * @return (void)
 */
static void do_downloads(JNIEnv* e, jobject activity, void* ud) {
    jobject i = intent(e, "android.intent.action.VIEW_DOWNLOADS");
    if (i)
        tell(e, activity, "startActivity", "(Landroid/content/Intent;)V", i);
}

/**
 * Show the folder for downloads in the program that the system has for it. (To hand a file over
 * takes a provider, which has to be a class in Java.)
 * @return (void)
 */
void java_downloads(void) { on_ui(do_downloads, NULL); }

/**
 * Job: find that program.
 * @param e (JNIEnv*)
 * @param activity (jobject)
 * @param ud (void*) a Texts
 * @return (void)
 */
static void do_viewer(JNIEnv* e, jobject activity, void* ud) {
    Texts* t    = ud;
    jobject all = ask(e, activity, "getPackageManager", "()Landroid/content/pm/PackageManager;");
    jobject who =
        ask(e, all, "resolveActivity",
            "(Landroid/content/Intent;I)Landroid/content/pm/ResolveInfo;", view_of(e, t->a), 0);
    jobject name = ask(e, who, "loadLabel",
                       "(Landroid/content/pm/PackageManager;)Ljava/lang/CharSequence;", all);
    t->ok        = name && text_of(e, name, t->out);
}

/**
 * Append the name of the program that opens an address.
 * @param url (const char*)
 * @param name (Buf*)
 * @return (bool) false when there is none
 */
bool java_viewer(const char* url, Buf* name) {
    Texts t = {.a = str_c(url), .out = name};
    on_ui(do_viewer, &t);
    return t.ok;
}

/**
 * Return what carries the bars of the system.
 * @param e (JNIEnv*)
 * @param activity (jobject)
 * @return (jobject) or NULL
 */
static jobject decor(JNIEnv* e, jobject activity) {
    return ask(e, ask(e, activity, "getWindow", "()Landroid/view/Window;"), "getDecorView",
               "()Landroid/view/View;");
}

enum {
    HIDE_BOTTOM = 0x2,
    HIDE_TOP    = 0x4,
    DARK_BOTTOM = 0x10,
    STICKY      = 0x1000,
    DARK_TOP    = 0x2000,
    HIDE_ALL    = HIDE_BOTTOM | HIDE_TOP | STICKY,
    DARK_SIGNS  = DARK_BOTTOM | DARK_TOP
};

typedef struct Flags {
    int set, clear;
} Flags;

/**
 * Job: change how the bars of the system look.
 * @param e (JNIEnv*)
 * @param activity (jobject)
 * @param ud (void*) a Flags
 * @return (void)
 */
static void do_flags(JNIEnv* e, jobject activity, void* ud) {
    const Flags* f = ud;
    jobject v      = decor(e, activity);
    const jint was = ask_int(e, v, "getSystemUiVisibility", "()I");
    tell(e, v, "setSystemUiVisibility", "(I)V", (was & ~f->clear) | f->set);
}

/**
 * Hide the bars of the system, or show them.
 * @param on (bool)
 * @return (void)
 */
void java_full_screen(bool on) { on_ui(do_flags, &(Flags){on ? HIDE_ALL : 0, on ? 0 : HIDE_ALL}); }

/**
 * Tell the system whether its bars are over something dark. Their color is ours: the surface goes
 * on below them.
 * @param dark (bool)
 * @return (void)
 */
void java_bars(bool dark) {
    on_ui(do_flags, &(Flags){dark ? 0 : DARK_SIGNS, dark ? DARK_SIGNS : 0});
}

/**
 * Job: allow pictures of the window, or not.
 * @param e (JNIEnv*)
 * @param activity (jobject)
 * @param ud (void*) a bool
 * @return (void)
 */
static void do_secret(JNIEnv* e, jobject activity, void* ud) {
    enum { SECURE = 0x2000 };

    jobject w = ask(e, activity, "getWindow", "()Landroid/view/Window;");
    tell(e, w, *(const bool*)ud ? "addFlags" : "clearFlags", "(I)V", SECURE);
}

/**
 * Keep pictures of the window from being taken, or allow them again.
 * @param on (bool)
 * @return (void)
 */
void java_secret(bool on) { on_ui(do_secret, &on); }

/**
 * Job: let the program before come to the front.
 * @param e (JNIEnv*)
 * @param activity (jobject)
 * @param ud (void*)
 * @return (void)
 */
static void do_to_back(JNIEnv* e, jobject activity, void* ud) {
    ask_int(e, activity, "moveTaskToBack", "(Z)Z", JNI_TRUE);
}

/**
 * Let the program before come to the front.
 * @return (void)
 */
void java_to_back(void) { on_ui(do_to_back, NULL); }

/**
 * Job: end the activity.
 * @param e (JNIEnv*)
 * @param activity (jobject)
 * @param ud (void*)
 * @return (void)
 */
static void do_finish(JNIEnv* e, jobject activity, void* ud) {
    tell(e, activity, "finishAndRemoveTask", "()V");
}

/**
 * End the activity.
 * @return (void)
 */
void java_finish(void) { on_ui(do_finish, NULL); }

/**
 * Read a number out of an object.
 * @param e (JNIEnv*)
 * @param o (jobject) or NULL
 * @param name (const char*)
 * @return (jint) 0 when it is not there
 */
static jint field_int(JNIEnv* e, jobject o, const char* name) {
    if (!o)
        return 0;
    jfieldID f = (*e)->GetFieldID(e, (*e)->GetObjectClass(e, o), name, "I");
    return threw(e) || !f ? 0 : (*e)->GetIntField(e, o, f);
}

/**
 * Read what the user has set about the screen. (AConfiguration goes on to say what was so when the
 * activity began.)
 * @param a (ANativeActivity*)
 * @param dark (bool*)
 * @return (int) dots per inch; 0 when that is not known
 */
int java_screen(ANativeActivity* a, bool* dark) {
    enum { NIGHT_MASK = 0x30, NIGHT_YES = 0x20 };

    JNIEnv* e = a->env;
    if ((*e)->PushLocalFrame(e, LOCALS) != 0)
        return 0;
    jobject all    = ask(e, a->clazz, "getResources", "()Landroid/content/res/Resources;");
    jobject c      = ask(e, all, "getConfiguration", "()Landroid/content/res/Configuration;");
    *dark          = (field_int(e, c, "uiMode") & NIGHT_MASK) == NIGHT_YES;
    const jint dpi = field_int(e, c, "densityDpi");
    (*e)->PopLocalFrame(e, NULL);
    return dpi;
}

/**
 * Append the address or the text that an activity was started with.
 * @param a (ANativeActivity*)
 * @param out (Buf*)
 * @return (bool) false when there is none
 */
bool java_intent(ANativeActivity* a, Buf* out) {
    JNIEnv* e = a->env;
    if ((*e)->PushLocalFrame(e, LOCALS) != 0)
        return false;
    jobject i = ask(e, a->clazz, "getIntent", "()Landroid/content/Intent;");
    bool has  = from_java(e, ask(e, i, "getDataString", "()Ljava/lang/String;"), out);
    if (!has)
        has = from_java(e,
                        ask(e, i, "getStringExtra", "(Ljava/lang/String;)Ljava/lang/String;",
                            to_java(e, S("android.intent.extra.TEXT"))),
                        out);
    if (!has)
        has = from_java(e,
                        ask(e, i, "getStringExtra", "(Ljava/lang/String;)Ljava/lang/String;",
                            to_java(e, S("query"))),
                        out);
    (*e)->PopLocalFrame(e, NULL);
    return has && out->n > 0;
}

/**
 * Drop the field of an activity that is no longer there.
 * @param e (JNIEnv*)
 * @return (void)
 */
static void drop_field(JNIEnv* e) {
    set_clock(false);
    if (g.field)
        (*e)->DeleteGlobalRef(e, g.field);
    g.field = NULL;
}

/**
 * Take calls for an activity from now on; an earlier one ends.
 * @param a (ANativeActivity*)
 * @param typed (SoftSink*)
 * @return (void)
 */
void java_start(ANativeActivity* a, SoftSink* typed) {
    if (g.a) {
        drop_field(g.a->env);
        ANativeActivity_finish(g.a);
    } else if (g.timer < 0) {
        ALooper* l = ALooper_forThread();
        g.timer    = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
        if (pipe2(g.jobs, O_NONBLOCK | O_CLOEXEC) || g.timer < 0)
            abort();
        ALooper_addFd(l, g.jobs[0], ALOOPER_POLL_CALLBACK, ALOOPER_EVENT_INPUT, on_jobs, NULL);
        ALooper_addFd(l, g.timer, ALOOPER_POLL_CALLBACK, ALOOPER_EVENT_INPUT, on_clock, NULL);
    }
    g.a     = a;
    g.typed = typed;
}

/**
 * Take no more calls for an activity that ends.
 * @param a (const ANativeActivity*)
 * @return (void)
 */
void java_end(const ANativeActivity* a) {
    if (g.a != a)
        return;
    drop_field(a->env);
    g.a = NULL;
}
