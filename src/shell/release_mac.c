#define _DARWIN_C_SOURCE
#include "objc.h"
#include "release.h"
#include <Security/Security.h>
#include <dlfcn.h>
#include <libgen.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <pthread.h>
#include <stdatomic.h>
#include <spawn.h>
#include <stdio.h>
#include <sys/stdio.h>
#include <sys/sysctl.h>
#include <sys/ucontext.h>
#include <unistd.h>
extern char** environ;

ReleaseInfo release_info;

#define IMAGES_MAX 1500

typedef struct CodeImage {
    uintptr_t from, to;
    char name[40];
} CodeImage;

static CodeImage g_images[IMAGES_MAX];
static _Atomic int g_nimages;

/**
 * Copy a text from a property list; empty when it is not there or does not fit.
 * @param d (CFDictionaryRef) or NULL
 * @param key (CFStringRef)
 * @param out (char*)
 * @param cap (size_t)
 * @return (bool)
 */
static bool entry(CFDictionaryRef d, CFStringRef key, char* out, size_t cap) {
    CFTypeRef v = d ? CFDictionaryGetValue(d, key) : NULL;
    out[0]      = 0;
    if (!v || CFGetTypeID(v) != CFStringGetTypeID())
        return false;
    if (!CFStringGetCString(v, out, (CFIndex)cap, kCFStringEncodingUTF8))
        out[0] = 0;
    return out[0] != 0;
}

/**
 * Keep a server address only when it is private on the way, or on this machine for a test.
 * @param url (char*)
 * @return (void)
 */
static void https_only(char* url) {
    if (!str_starts(str_c(url), S("https://")) && !str_starts(str_c(url), S("http://127.0.0.1:")))
        url[0] = 0;
}

/**
 * Read from the running application what it is.
 * @return (void)
 */
void release_load(void) {
    release_info  = (ReleaseInfo){.version = APP_VERSION};
    CFBundleRef b = CFBundleGetMainBundle();
    CFURLRef u    = b ? CFBundleCopyBundleURL(b) : NULL;
    char id[128], key[80];
    CFDictionaryRef d = b ? CFBundleGetInfoDictionary(b) : NULL;
    if (u && entry(d, kCFBundleIdentifierKey, id, sizeof id) && !strcmp(id, APP_ID) &&
        CFURLGetFileSystemRepresentation(u, true, (UInt8*)release_info.bundle,
                                         sizeof release_info.bundle) &&
        str_ends(str_c(release_info.bundle), S(".app"))) {
        entry(d, CFSTR("CFBundleShortVersionString"), release_info.version,
              sizeof release_info.version);
        entry(d, CFSTR("ReleaseUpdateURL"), release_info.update_url,
              sizeof release_info.update_url);
        entry(d, CFSTR("ReleaseCrashURL"), release_info.crash_url, sizeof release_info.crash_url);
        entry(d, CFSTR("ReleaseListsURL"), release_info.lists_url, sizeof release_info.lists_url);
        entry(d, CFSTR("ReleaseUpdateKey"), key, sizeof key);
        release_info.has_key = hex_read(str_c(key), release_info.key, sizeof release_info.key);
        https_only(release_info.update_url);
        https_only(release_info.crash_url);
        https_only(release_info.lists_url);
    } else
        release_info.bundle[0] = 0;
    if (u)
        CFRelease(u);
}

/**
 * Return what a new version has to be signed by: the team that signed this one. NULL when nobody
 * did, as with an ad hoc signature; then the signed hash of the package has to do.
 * @return (SecRequirementRef) for the caller to release
 */
static SecRequirementRef same_team(void) {
    SecCodeRef self       = NULL;
    SecStaticCodeRef disk = NULL;
    CFDictionaryRef info  = NULL;
    SecRequirementRef r   = NULL;
    char team[64];
    if (!SecCodeCopySelf(kSecCSDefaultFlags, &self) &&
        !SecCodeCopyStaticCode(self, kSecCSDefaultFlags, &disk) &&
        !SecCodeCopySigningInformation(disk, kSecCSSigningInformation, &info) &&
        entry(info, kSecCodeInfoTeamIdentifier, team, sizeof team)) {
        CFStringRef text = CFStringCreateWithFormat(
            NULL, NULL,
            CFSTR("identifier \"" APP_ID
                  "\" and anchor apple generic and certificate leaf[subject.OU] = \"%s\""),
            team);
        if (SecRequirementCreateWithString(text, kSecCSDefaultFlags, &r))
            r = NULL;
        CFRelease(text);
    }
    if (info)
        CFRelease(info);
    if (disk)
        CFRelease(disk);
    if (self)
        CFRelease(self);
    return r;
}

/**
 * Check an application on the disk: its signature, what it is, and its version.
 * @param path (const char*)
 * @param version (const char*)
 * @return (bool)
 */
bool release_good(const char* path, const char* version) {
    char id[128] = "", have[32] = "";
    SecStaticCodeRef code = NULL;
    SecRequirementRef by  = NULL;
    CFURLRef u            = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8*)path,
                                                                    (CFIndex)strlen(path), true);
    CFDictionaryRef d     = u ? CFBundleCopyInfoDictionaryInDirectory(u) : NULL;
    entry(d, kCFBundleIdentifierKey, id, sizeof id);
    entry(d, CFSTR("CFBundleShortVersionString"), have, sizeof have);
    bool ok = !strcmp(id, APP_ID) && !strcmp(have, version) &&
              !SecStaticCodeCreateWithPath(u, kSecCSDefaultFlags, &code);
    if (ok) {
        by = same_team();
        ok = !SecStaticCodeCheckValidity(
            code, kSecCSStrictValidate | kSecCSCheckAllArchitectures | kSecCSCheckNestedCode, by);
    }
    if (by)
        CFRelease(by);
    if (code)
        CFRelease(code);
    if (d)
        CFRelease(d);
    if (u)
        CFRelease(u);
    return ok;
}

/**
 * Exchange two folders in one step, so that there is no moment without either.
 * @param a (const char*)
 * @param b (const char*)
 * @return (bool)
 */
bool release_swap(const char* a, const char* b) { return !renamex_np(a, b, RENAME_SWAP); }

/**
 * Start a program that lives on without this one, and that answers for itself when the system asks
 * the user for a permission.
 * @param program (const char*)
 * @param argv (char* const*)
 * @return (int) -1 on failure
 */
int release_spawn(const char* program, char* const* argv) {
    pid_t pid = -1;
    posix_spawnattr_t a;
    posix_spawnattr_init(&a);
    posix_spawnattr_setflags(&a, POSIX_SPAWN_SETSID | POSIX_SPAWN_CLOEXEC_DEFAULT);
    posix_spawn_file_actions_t f;
    posix_spawn_file_actions_init(&f);
    for (int fd = 0; fd < 3; fd++)
        posix_spawn_file_actions_addinherit_np(&f, fd);
    int (*disclaim)(posix_spawnattr_t*, int) = (int (*)(posix_spawnattr_t*, int))dlsym(
        RTLD_DEFAULT, "responsibility_spawnattrs_setdisclaim");
    if (disclaim)
        disclaim(&a, 1);
    if (posix_spawn(&pid, program, &f, &a, argv, environ))
        pid = -1;
    posix_spawn_file_actions_destroy(&f);
    posix_spawnattr_destroy(&a);
    return pid;
}

/**
 * Note a library when it is loaded. Of its path only the last part is kept: the rest can hold the
 * name of the user.
 * @param head (const struct mach_header*)
 * @param slide (intptr_t)
 * @return (void)
 */
static void image_added(const struct mach_header* head, intptr_t slide) {
    int at = atomic_load(&g_nimages);
    if (at >= IMAGES_MAX || head->magic != MH_MAGIC_64)
        return;
    const char* p = (const char*)((const struct mach_header_64*)head + 1);
    uintptr_t end = (uintptr_t)head;
    for (u32 i = 0; i < head->ncmds; i++) {
        const struct load_command* c       = (const struct load_command*)p;
        const struct segment_command_64* s = (const struct segment_command_64*)p;
        if (c->cmd == LC_SEGMENT_64 && !strcmp(s->segname, "__TEXT"))
            end = (uintptr_t)(s->vmaddr + (u64)slide + s->vmsize);
        p += c->cmdsize;
    }
    CodeImage* g = &g_images[at];
    Dl_info info;
    *g = (CodeImage){(uintptr_t)head, end, "library"};
    if (head->filetype == MH_EXECUTE)
        snprintf(g->name, sizeof g->name, "app");
    else if (dladdr(head, &info) && info.dli_fname) {
        const char* slash = strrchr(info.dli_fname, '/');
        snprintf(g->name, sizeof g->name, "%s", slash ? slash + 1 : info.dli_fname);
    }
    atomic_store(&g_nimages, at + 1);
}

/**
 * Learn which libraries are in memory, from now on also of those that are loaded later.
 * @return (void)
 */
void release_images(void) {
    static bool once;
    if (!once)
        _dyld_register_func_for_add_image(image_added);
    once = true;
}

/**
 * Name the library that an address is in. Safe inside a signal.
 * @param at (uintptr_t)
 * @param offset (u64*) from its beginning, which is the same in every run
 * @return (const char*) or NULL
 */
const char* release_image(uintptr_t at, u64* offset) {
    for (int i = 0, n = atomic_load(&g_nimages); i < n; i++)
        if (at >= g_images[i].from && at < g_images[i].to) {
            *offset = at - g_images[i].from;
            return g_images[i].name;
        }
    return NULL;
}

/**
 * List where the thread that crashed was, innermost call first. Safe inside a signal: it reads only
 * the stack of the thread, within its bounds.
 * @param context (void*) as signal handlers get it
 * @param out (uintptr_t*)
 * @param max (int)
 * @return (int)
 */
int release_frames(void* context, uintptr_t* out, int max) {
    const ucontext_t* u = context;
#ifdef __aarch64__
    uintptr_t pc = arm_thread_state64_get_pc(u->uc_mcontext->__ss),
              fp = arm_thread_state64_get_fp(u->uc_mcontext->__ss),
              lr = arm_thread_state64_get_lr(u->uc_mcontext->__ss);
#else
    uintptr_t pc = u->uc_mcontext->__ss.__rip, fp = u->uc_mcontext->__ss.__rbp, lr = 0;
#endif
    uintptr_t top = (uintptr_t)pthread_get_stackaddr_np(pthread_self());
    uintptr_t low = top - pthread_get_stacksize_np(pthread_self());
    int n         = 0;
    u64 offset;
    out[n++] = pc;
    if (lr && !release_image(pc, &offset))
        out[n++] = lr;
    while (n < max && fp >= low && fp + 16 <= top && !(fp & 7)) {
        const uintptr_t* frame = (const uintptr_t*)fp;
        uintptr_t to           = frame[1] & 0x7fffffffffff;
        if (!to || frame[0] <= fp)
            break;
        out[n++] = to;
        fp       = frame[0];
    }
    return n;
}

/**
 * Name the function of ours that holds an address of a report.
 * @param offset (u64)
 * @return (const char*) or NULL
 */
const char* release_symbol(u64 offset) {
    Dl_info info;
    const char* head = (const char*)_dyld_get_image_header(0);
    return dladdr(head + offset, &info) && info.dli_fbase == head ? info.dli_sname : NULL;
}

/**
 * Write the number that the linker gave to this build.
 * @param out (char[33])
 * @return (void)
 */
void release_build(char out[33]) {
    const struct mach_header_64* h = (const struct mach_header_64*)_dyld_get_image_header(0);
    const char* p                  = (const char*)(h + 1);
    out[0]                         = 0;
    for (u32 i = 0; i < h->ncmds; i++) {
        const struct uuid_command* c = (const struct uuid_command*)p;
        for (int k = 0; c->cmd == LC_UUID && k < 16; k++)
            snprintf(out + 2 * k, 3, "%02x", c->uuid[k]);
        p += c->cmdsize;
    }
}

/**
 * Name the system and the kind of processor.
 * @param out (char*)
 * @param cap (size_t)
 * @return (void)
 */
void release_system(char* out, size_t cap) {
    char v[32] = "";
    size_t n   = sizeof v;
    sysctlbyname("kern.osproductversion", v, &n, NULL, 0);
    snprintf(out, cap, "macOS %s, %s", v, strchr(notice_platform(), '-') + 1);
}

/**
 * Tell whether web addresses from other applications come here.
 * @return (int) -1 when they cannot, as the bare program runs
 */
int release_is_default(void) {
    if (!release_info.bundle[0])
        return -1;
    void* pool = objc_autoreleasePoolPush();
    id url     = MSG(id, CLS("NSURL"), "URLWithString:",
                     MSG(id, CLS("NSString"), "stringWithUTF8String:", "https://example.org/"));
    id ours =
        MSG(id, MSG(id, CLS("NSWorkspace"), "sharedWorkspace"), "URLForApplicationToOpenURL:", url);
    id bundle = ours ? MSG(id, CLS("NSBundle"), "bundleWithURL:", ours) : NULL;
    id name   = bundle ? MSG(id, bundle, "bundleIdentifier") : NULL;
    int yes   = name && !strcmp(MSG(const char*, name, "UTF8String"), APP_ID);
    objc_autoreleasePoolPop(pool);
    return yes;
}

/**
 * Ask the system to open web addresses with this application; it puts the question to the user.
 * @return (void)
 */
void release_make_default(void) {
    if (!release_info.bundle[0])
        return;
    void* pool = objc_autoreleasePoolPush();
    id ours =
        MSG(id, CLS("NSURL"), "fileURLWithPath:",
            MSG(id, CLS("NSString"), "stringWithUTF8String:", (const char*)release_info.bundle));
    MSG(void, MSG(id, CLS("NSWorkspace"), "sharedWorkspace"),
        "setDefaultApplicationAtURL:toOpenURLsWithScheme:completionHandler:", ours,
        MSG(id, CLS("NSString"), "stringWithUTF8String:", "http"), (id)NULL);
    objc_autoreleasePoolPop(pool);
}
