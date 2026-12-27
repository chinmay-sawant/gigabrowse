#include "release.h"
#include "linux_app.h"
#include "os.h"
#include <elf.h>
#include <link.h>
#include <stdatomic.h>
#include <stdio.h>
#include <sys/uio.h>
#include <ucontext.h>
#include <unistd.h>

#define ENTRY APP_ID ".desktop"
#define IMAGES_MAX 400
#define ADDRESS_BITS 0xffffffffffffu

typedef struct CodeImage {
    uintptr_t from, to;
    char name[40];
} CodeImage;

ReleaseInfo release_info;

static CodeImage g_images[IMAGES_MAX];
static _Atomic int g_nimages;

/**
 * Fill in the version; no server is named.
 * @return (void)
 */
void release_load(void) {
    snprintf(release_info.version, sizeof release_info.version, "%s", APP_VERSION);
}

/**
 * Note the program or a library. Of its path only the last part is kept: the rest can hold the name
 * of the user.
 * @param d (struct dl_phdr_info*)
 * @param size (size_t)
 * @param n (void*) int, how many there are
 * @return (int) not 0 when there is no room for more
 */
static int add_image(struct dl_phdr_info* d, size_t size, void* n) {
    int* at         = n;
    CodeImage* g    = &g_images[*at];
    uintptr_t first = UINTPTR_MAX, last = 0;
    for (int i = 0; i < d->dlpi_phnum; i++) {
        const ElfW(Phdr)* p = &d->dlpi_phdr[i];
        if (p->p_type == PT_LOAD) {
            first = MIN(first, (uintptr_t)p->p_vaddr);
            last  = MAX(last, (uintptr_t)(p->p_vaddr + p->p_memsz));
        }
    }
    if (first >= last)
        return 0;
    const char* slash = d->dlpi_name ? strrchr(d->dlpi_name, '/') : NULL;
    g->from           = d->dlpi_addr + first;
    g->to             = d->dlpi_addr + last;
    snprintf(g->name, sizeof g->name, "%s", !*at ? "app" : slash ? slash + 1 : d->dlpi_name);
    return ++*at == IMAGES_MAX;
}

/**
 * Learn which libraries are in memory now.
 * @return (void)
 */
void release_images(void) {
    int n = 0;
    if (atomic_load(&g_nimages))
        return;
    dl_iterate_phdr(add_image, &n);
    atomic_store(&g_nimages, n);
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
 * List where the thread that crashed was, innermost call first. Safe inside a signal: the kernel
 * copies the stack, so that a broken one ends the list and nothing else.
 * @param context (void*) as signal handlers get it
 * @param out (uintptr_t*)
 * @param max (int)
 * @return (int)
 */
int release_frames(void* context, uintptr_t* out, int max) {
    const ucontext_t* u = context;
#ifdef __aarch64__
    uintptr_t pc = u->uc_mcontext.pc, fp = u->uc_mcontext.regs[29], lr = u->uc_mcontext.regs[30];
#else
    uintptr_t pc = (uintptr_t)u->uc_mcontext.gregs[REG_RIP],
              fp = (uintptr_t)u->uc_mcontext.gregs[REG_RBP], lr = 0;
#endif
    const pid_t self = getpid();
    int n            = 0;
    u64 offset;
    out[n++] = pc;
    if (lr && !release_image(pc, &offset))
        out[n++] = lr & ADDRESS_BITS;
    while (n < max && fp && !(fp & 7)) {
        uintptr_t frame[2] = {0};
        struct iovec to = {frame, sizeof frame}, from = {(void*)fp, sizeof frame};
        if (process_vm_readv(self, &to, 1, &from, 1, 0) != sizeof frame || !frame[1])
            break;
        out[n++] = frame[1] & ADDRESS_BITS;
        if (frame[0] <= fp)
            break;
        fp = frame[0];
    }
    return n;
}

/**
 * Know no function: names are in the file of symbols, not in the program.
 * @param offset (u64)
 * @return (const char*)
 */
const char* release_symbol(u64 offset) { return NULL; }

/**
 * Write the number that the linker gave to the program, which comes first of all.
 * @param d (struct dl_phdr_info*)
 * @param size (size_t)
 * @param out (void*) char[33]
 * @return (int) 1: look no further
 */
static int read_build(struct dl_phdr_info* d, size_t size, void* out) {
    for (int i = 0; i < d->dlpi_phnum; i++) {
        const ElfW(Phdr)* p = &d->dlpi_phdr[i];
        const char* at      = (const char*)(d->dlpi_addr + p->p_vaddr);
        const char* end     = at + p->p_memsz;
        while (p->p_type == PT_NOTE && at + sizeof(ElfW(Nhdr)) < end) {
            const ElfW(Nhdr)* h = (const ElfW(Nhdr)*)at;
            const char* name    = at + sizeof *h;
            const u8* number    = (const u8*)name + ((h->n_namesz + 3u) & ~3u);
            if (h->n_type == NT_GNU_BUILD_ID && h->n_namesz == 4 && !memcmp(name, "GNU", 4)) {
                for (u32 k = 0; k < MIN(h->n_descsz, 16u); k++)
                    snprintf((char*)out + 2 * k, 3, "%02x", number[k]);
                return 1;
            }
            at = (const char*)number + ((h->n_descsz + 3u) & ~3u);
        }
    }
    return 1;
}

/**
 * Write what tells this build from others.
 * @param out (char[33])
 * @return (void)
 */
void release_build(char out[33]) {
    snprintf(out, 33, "0");
    dl_iterate_phdr(read_build, out);
}

/**
 * Name the system and the kind of processor.
 * @param out (char*)
 * @param cap (size_t)
 * @return (void)
 */
void release_system(char* out, size_t cap) {
    Buf b = {0};
    os_describe(&b);
    snprintf(out, cap, STR_FMT, STR_ARG(buf_str(&b)));
    buf_free(&b);
}

/**
 * Call a function with each folder of a list, until it is content.
 * @param list (const char*) with colons
 * @param look (bool (*)(const char*, int*))
 * @param out (int*)
 * @return (bool) whether it was
 */
static bool each_folder(const char* list, bool (*look)(const char*, int*), int* out) {
    char dir[1024];
    while (list && *list) {
        const size_t n = strcspn(list, ":");
        snprintf(dir, sizeof dir, "%.*s", (int)MIN(n, sizeof dir), list);
        if (dir[0] == '/' && n < sizeof dir && look(dir, out))
            return true;
        list += n + (list[n] == ':');
    }
    return false;
}

/**
 * Return a folder of the user, or what is meant when it is not set.
 * @param name (const char*) of the variable
 * @param below (const char*) the home folder
 * @param out (char*) 1024 bytes
 * @return (const char*) out
 */
static const char* own_folder(const char* name, const char* below, char* out) {
    const char* set = getenv(name);
    if (set && *set == '/')
        snprintf(out, 1024, "%s", set);
    else
        snprintf(out, 1024, "%s/%s", os_folder(OS_HOME), below);
    return out;
}

/**
 * Return a list of folders, or what is meant when it is not set.
 * @param name (const char*) of the variable
 * @param usual (const char*)
 * @return (const char*)
 */
static const char* folders(const char* name, const char* usual) {
    const char* set = getenv(name);
    return set && *set ? set : usual;
}

/**
 * Append the name that the entry of a program has, in English.
 * @param path (const char*) of the entry
 * @param name (Buf*)
 * @return (bool) false when there is no such program
 */
static bool entry_name(const char* path, Buf* name) {
    Buf b      = {0};
    bool found = false, in = false, gone = false;
    Str left = file_read(path, &b) ? buf_str(&b) : S("");
    while (left.n) {
        const ptrdiff_t end = str_find_ch(left, '\n');
        const Str line      = str_trim(end < 0 ? left : str_sub(left, 0, (size_t)end));
        left                = end < 0 ? S("") : str_sub(left, (size_t)end + 1, left.n);
        if (line.n && line.p[0] == '[')
            in = str_eq(line, S("[Desktop Entry]"));
        else if (in && !found && str_starts(line, S("Name="))) {
            buf_puts(name, str_cut(str_sub(line, 5, line.n), 60));
            found = line.n > 5;
        } else if (in && str_eq(line, S("Hidden=true")))
            gone = true;
    }
    buf_free(&b);
    return found && !gone;
}

/**
 * Find the program that the desktop has for the addresses of a scheme.
 * @param scheme (Str)
 * @param name (Buf*) gets what it is called
 * @return (bool) false when there is none
 */
bool desktop_program(Str scheme, Buf* name) {
    char type[80], dir[1024];
    Buf out = {0};
    OsChild c;
    int code = -1;
    snprintf(type, sizeof type, "x-scheme-handler/%.*s", (int)MIN(scheme.n, 50), scheme.p);
    const char* const argv[] = {"xdg-mime", "query", "default", type, NULL};
    if (!os_spawn(argv, true, &c))
        return false;
    buf_reserve(&out, 512);
    ptrdiff_t n = os_read(c.out, out.p, 500);
    if (!os_child_done(&c, 3000, &code)) {
        os_child_kill(&c);
        os_child_done(&c, 1000, &code);
    }
    out.n           = (size_t)MAX(n, 0);
    const Str entry = str_trim(buf_str(&out));
    bool found      = false;
    if (code == 0 && str_ends(entry, S(".desktop")) && str_find_ch(entry, '/') < 0) {
        Buf dirs = {0};
        buf_printf(&dirs, "%s:%s", own_folder("XDG_DATA_HOME", ".local/share", dir),
                   folders("XDG_DATA_DIRS", "/usr/local/share:/usr/share"));
        for (Str left = buf_str(&dirs); left.n && !found;) {
            const ptrdiff_t end = str_find_ch(left, ':');
            Buf path            = {0};
            buf_puts(&path, end < 0 ? left : str_sub(left, 0, (size_t)end));
            buf_printf(&path, "/applications/" STR_FMT, STR_ARG(entry));
            buf_putc(&path, 0);
            left  = end < 0 ? S("") : str_sub(left, (size_t)end + 1, left.n);
            found = entry_name(path.p, name);
            buf_free(&path);
        }
        buf_free(&dirs);
    }
    buf_free(&out);
    return found;
}

/**
 * Tell whether our entry for menus is in a folder of the data folders.
 * @param dir (const char*)
 * @param out (int*) set to 1
 * @return (bool)
 */
static bool has_entry(const char* dir, int* out) {
    char path[1200];
    snprintf(path, sizeof path, "%s/applications/" ENTRY, dir);
    *out = os_exists(path);
    return *out;
}

/**
 * Look in one list for the program that opens web pages.
 * @param path (const char*)
 * @param out (int*) 1 when it is ours, else 0
 * @return (bool) false when the list does not say
 */
static bool read_list(const char* path, int* out) {
    Buf b      = {0};
    bool said  = false;
    bool there = file_read(path, &b), in = false;
    Str left = there ? buf_str(&b) : S("");
    while (left.n && !said) {
        const ptrdiff_t end = str_find_ch(left, '\n');
        const Str line      = str_trim(end < 0 ? left : str_sub(left, 0, (size_t)end));
        left                = end < 0 ? S("") : str_sub(left, (size_t)end + 1, left.n);
        if (line.n && line.p[0] == '[')
            in = str_eq(line, S("[Default Applications]"));
        else if (in && str_starts(line, S("x-scheme-handler/https="))) {
            const Str who         = str_sub(line, 23, line.n);
            const ptrdiff_t first = str_find_ch(who, ';');
            said                  = who.n > 0;
            *out = str_eq(first < 0 ? who : str_sub(who, 0, (size_t)first), S(ENTRY));
        }
    }
    buf_free(&b);
    return said;
}

/**
 * Look in the lists of a folder: that of the desktop goes before the common one.
 * @param dir (const char*)
 * @param out (int*)
 * @return (bool)
 */
static bool read_lists(const char* dir, int* out) {
    char path[1300];
    const char* desks = getenv("XDG_CURRENT_DESKTOP");
    while (desks && *desks) {
        const size_t n = strcspn(desks, ":");
        char desk[60];
        snprintf(desk, sizeof desk, "%.*s", (int)MIN(n, sizeof desk), desks);
        for (char* p = desk; *p; p++)
            *p = *p >= 'A' && *p <= 'Z' ? (char)(*p | 32) : *p == '/' ? '_' : *p;
        snprintf(path, sizeof path, "%s/%s-mimeapps.list", dir, desk);
        if (read_list(path, out))
            return true;
        desks += n + (desks[n] == ':');
    }
    snprintf(path, sizeof path, "%s/mimeapps.list", dir);
    return read_list(path, out);
}

/**
 * Tell whether links of other programs open here.
 * @return (int) 1 yes, 0 no, -1: the desktop does not know us, as we are not installed
 */
int release_is_default(void) {
    char dir[1024];
    int is            = 0;
    const char* datas = folders("XDG_DATA_DIRS", "/usr/local/share:/usr/share");
    if (!has_entry(own_folder("XDG_DATA_HOME", ".local/share", dir), &is) &&
        !each_folder(datas, has_entry, &is))
        return -1;
    is = 0;
    if (!read_lists(own_folder("XDG_CONFIG_HOME", ".config", dir), &is))
        each_folder(folders("XDG_CONFIG_DIRS", "/etc/xdg"), read_lists, &is);
    return is;
}

/**
 * Have the links of other programs open here. The desktop may ask the user once more.
 * @return (void)
 */
void release_make_default(void) {
    const char* const argv[] = {"xdg-settings", "set", "default-web-browser", ENTRY, NULL};
    OsChild c;
    int code = 0;
    if (release_is_default() || !os_spawn(argv, false, &c))
        return;
    if (!os_child_done(&c, 5000, &code)) {
        os_child_kill(&c);
        os_child_done(&c, 1000, &code);
    } else if (code)
        LOGI("default", "xdg-settings ends with %d", code);
}
