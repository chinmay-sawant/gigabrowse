#ifndef TOOLS_DISKIMAGE_H
#define TOOLS_DISKIMAGE_H
#include "../src/shell/shell.h"
#include "appinfo.h"
#include "icns.h"
#include "objc.h"
#include <ImageIO/ImageIO.h>
#include <math.h>
#include <removefile.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>
#undef app

#define DISK_W 640
#define DISK_H 400
#define DISK_TITLE_H 28
#define DISK_ICON 128
#define DISK_APP_X 176
#define DISK_LINK_X 464
#define DISK_ICON_Y 190
#define DISK_FOLDER ".background"
#define DISK_FILE "picture.tiff"
#define MAC_EPOCH 2082844800ll

/**
 * Return a color of 0xRRGGBB with an opacity.
 * @param hex (u32)
 * @param a (f32)
 * @return (Color)
 */
static Color ink(u32 hex, f32 a) { return col_a(col_hex(hex), a); }

/**
 * Draw what lies behind the icons: the way from the application to the folder. The ground is of a
 * middle tone, as the Finder writes the names of the icons in black or in white, depending on how
 * the Mac looks, and shows the same picture for both.
 * @param c (Canvas*) DISK_W by DISK_H points
 * @return (void)
 */
static void image_paint_ground(Canvas* c) {
    GradStop tone[] = {{0, ink(0x7a8296, 1)}, {1, ink(0x70788d, 1)}};
    Paint q         = {.kind   = PAINT_LINEAR,
                       .p0     = {0, 0},
                       .p1     = {0, DISK_H},
                       .stops  = tone,
                       .nstops = 2,
                       .xf     = MAT_ID};
    canvas_fill_rect(c, (Rect){0, 0, DISK_W, DISK_H + 200}, &q);
    const f32 from = DISK_APP_X + 78, to = DISK_LINK_X - 78, y = DISK_ICON_Y, rise = 34;
    const int dots = 9;
    for (int i = 0; i < dots - 1; i++) {
        const f32 t = (f32)i / (f32)(dots - 1), x = from + (to - from) * t,
                  h = y - rise * 4 * t * (1 - t) + 6, r = i ? 2.5f : 6;
        ui_rrect(c, (Rect){x - r, h - r, 2 * r, 2 * r}, r,
                 i ? ink(0xffffff, .35f + .5f * t) : ink(0xff7a45, 1));
    }
    Path head = {0};
    path_move(&head, to - 13, y + 6);
    path_line(&head, to, y + 6);
    path_line(&head, to, y - 7);
    q = paint_color(ink(0xffffff, .9f));
    canvas_stroke_path(c, &head,
                       &(Stroke){.width = 4, .miter = 4, .cap = CAP_ROUND, .join = JOIN_ROUND}, &q);
    path_free(&head);
}

/**
 * Draw the icon of the disk: our application on a plate that stands on an edge of its own.
 * @param c (Canvas*)
 * @param size (f32)
 * @return (void)
 */
static void image_paint_icon(Canvas* c, f32 size) {
    canvas_save(c);
    canvas_concat(c, (Mat){size / 1024, 0, 0, size / 1024, 0, 0});
    const Rect foot = {92, 640, 840, 230}, plate = {92, 170, 840, 640};
    ui_shadow(c, foot, 90, 14, 14, ink(0, .35f));
    ui_rrect(c, foot, 90, ink(0xa9afbd, 1));
    ui_rrect(c, plate, 100, ink(0xe9ecf2, 1));
    ui_border(c, plate, 100, 6, ink(0xffffff, .8f));
    ui_rrect(c, (Rect){792, 826, 72, 16}, 8, ink(0xff7a45, 1));
    canvas_concat(c, (Mat){.56f, 0, 0, .56f, 512 - 512 * .56f, 490 - 512 * .56f});
    ui_app_icon(c, 1024);
    canvas_restore(c);
}

/**
 * Draw the ground at a scale and add it to a file of several pictures.
 * @param to (CGImageDestinationRef)
 * @param scale (int)
 * @return (void)
 */
static void image_add_ground(CGImageDestinationRef to, int scale) {
    Surface* s = surface_new(DISK_W * scale, DISK_H * scale);
    Canvas* c  = canvas_new(s);
    canvas_concat(c, (Mat){(f32)scale, 0, 0, (f32)scale, 0, 0});
    image_paint_ground(c);
    canvas_free(c);
    CGColorSpaceRef rgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef cx =
        CGBitmapContextCreate(s->px, (size_t)s->w, (size_t)s->h, 8, (size_t)s->stride * 4, rgb,
                              (u32)kCGImageAlphaNoneSkipFirst | (u32)kCGBitmapByteOrder32Little);
    CGImageRef im      = CGBitmapContextCreateImage(cx);
    const int dpi      = 72 * scale;
    CFNumberRef n      = CFNumberCreate(NULL, kCFNumberIntType, &dpi);
    const void *keys[] = {kCGImagePropertyDPIWidth, kCGImagePropertyDPIHeight}, *v[] = {n, n};
    CFDictionaryRef d = CFDictionaryCreate(NULL, keys, v, 2, &kCFTypeDictionaryKeyCallBacks,
                                           &kCFTypeDictionaryValueCallBacks);
    CGImageDestinationAddImage(to, im, d);
    CFRelease(d);
    CFRelease(n);
    CGImageRelease(im);
    CGContextRelease(cx);
    CGColorSpaceRelease(rgb);
    surface_free(s);
}

/**
 * Write the ground for screens of one and of two pixels a point into one file.
 * @param path (const char*)
 * @return (bool)
 */
static bool image_write_ground(const char* path) {
    CFURLRef u = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8*)path,
                                                         (CFIndex)strlen(path), false);

    CGImageDestinationRef to = CGImageDestinationCreateWithURL(u, CFSTR("public.tiff"), 2, NULL);
    CFRelease(u);
    if (!to)
        return false;
    image_add_ground(to, 1);
    image_add_ground(to, 2);
    const bool ok = CGImageDestinationFinalize(to);
    CFRelease(to);
    return ok;
}

/**
 * Append a big-endian 16-bit number.
 * @param b (Buf*)
 * @param v (u32)
 * @return (void)
 */
static void put16(Buf* b, u32 v) {
    buf_putc(b, (char)(v >> 8));
    buf_putc(b, (char)v);
}

/**
 * Append a name in a field of a fixed size, its length before it.
 * @param b (Buf*)
 * @param name (const char*) ASCII
 * @param size (size_t) of the field
 * @return (void)
 */
static void put_name(Buf* b, const char* name, size_t size) {
    const size_t n = MIN(strlen(name), size - 1);
    buf_putc(b, (char)n);
    buf_put(b, name, n);
    for (size_t i = n + 1; i < size; i++)
        buf_putc(b, 0);
}

/**
 * Append a tagged field of an alias.
 * @param b (Buf*)
 * @param tag (u32)
 * @param s (Str)
 * @return (void)
 */
static void put_field(Buf* b, u32 tag, Str s) {
    put16(b, tag);
    put16(b, (u32)s.n);
    buf_puts(b, s);
    if (s.n & 1)
        buf_putc(b, 0);
}

/**
 * Append an ASCII text as UTF-16.
 * @param b (Buf*)
 * @param s (const char*)
 * @return (void)
 */
static void put_wide(Buf* b, const char* s) {
    for (; *s; s++)
        put16(b, (u8)*s);
}

/**
 * Append an alias of the picture, as it is on a disk with our name: that is how the Finder keeps
 * it. Nothing in it says where the disk was while it was made.
 * @param root (const char*) where the disk is now
 * @param out (Buf*)
 * @return (bool) false when the picture is not there
 */
static bool image_alias(const char* root, Buf* out) {
    char path[1400];
    struct stat disk, folder, file;
    snprintf(path, sizeof path, "%s/" DISK_FOLDER, root);
    if (stat(root, &disk) || stat(path, &folder))
        return false;
    snprintf(path, sizeof path, "%s/" DISK_FOLDER "/" DISK_FILE, root);
    if (stat(path, &file))
        return false;
    const u32 born = (u32)(disk.st_birthtimespec.tv_sec + MAC_EPOCH),
              made = (u32)(file.st_birthtimespec.tv_sec + MAC_EPOCH);
    Buf a = {0}, f = {0};
    put16(&a, 0);
    put_name(&a, APP_NAME, 28);
    put32(&a, born);
    buf_puts(&a, S("H+"));
    put16(&a, 5);
    put32(&a, (u32)folder.st_ino);
    put_name(&a, DISK_FILE, 64);
    put32(&a, (u32)file.st_ino);
    put32(&a, made);
    for (int i = 0; i < 8; i++)
        buf_putc(&a, 0);
    put16(&a, 0xffff);
    put16(&a, 0xffff);
    for (int i = 0; i < 16; i++)
        buf_putc(&a, 0);
    put_field(&a, 0, S(DISK_FOLDER));
    put32(&f, (u32)folder.st_ino);
    put_field(&a, 1, buf_str(&f));
    put_field(&a, 2, S(APP_NAME ":" DISK_FOLDER ":" DISK_FILE));
    f.n = 0;
    put16(&f, sizeof DISK_FILE - 1);
    put_wide(&f, DISK_FILE);
    put_field(&a, 14, buf_str(&f));
    f.n = 0;
    put16(&f, sizeof APP_NAME - 1);
    put_wide(&f, APP_NAME);
    put_field(&a, 15, buf_str(&f));
    put_field(&a, 18, S("/" DISK_FOLDER "/" DISK_FILE));
    put_field(&a, 19, S("/Volumes/" APP_NAME));
    put16(&a, 0xffff);
    put16(&a, 0);
    put32(out, 0);
    put16(out, (u32)a.n + 8);
    put16(out, 2);
    buf_puts(out, buf_str(&a));
    buf_free(&a);
    buf_free(&f);
    return true;
}

/**
 * Append a dictionary as a binary property list.
 * @param d (CFDictionaryRef) released here
 * @param out (Buf*)
 * @return (void)
 */
static void put_plist(CFDictionaryRef d, Buf* out) {
    CFDataRef data = CFPropertyListCreateData(NULL, d, kCFPropertyListBinaryFormat_v1_0, 0, NULL);
    buf_put(out, CFDataGetBytePtr(data), (size_t)CFDataGetLength(data));
    CFRelease(data);
    CFRelease(d);
}

/**
 * Append the beginning of a record: which file it is about, what it says, and its type.
 * @param b (Buf*)
 * @param name (const char*)
 * @param what (const char*) four letters
 * @param type (const char*) four letters
 * @return (void)
 */
static void put_record(Buf* b, const char* name, const char* what, const char* type) {
    put32(b, (u32)strlen(name));
    put_wide(b, name);
    buf_put(b, what, 4);
    buf_put(b, type, 4);
}

/**
 * Append where the icon of a file is.
 * @param b (Buf*)
 * @param name (const char*)
 * @param x (u32) its middle, in points
 * @param y (u32)
 * @return (void)
 */
static void put_place(Buf* b, const char* name, u32 x, u32 y) {
    put_record(b, name, "Iloc", "blob");
    put32(b, 16);
    put32(b, x);
    put32(b, y);
    put32(b, 0xffffffff);
    put32(b, 0xffff0000);
}

/**
 * Append a record that holds a property list.
 * @param b (Buf*)
 * @param what (const char*)
 * @param d (CFDictionaryRef) released here
 * @return (void)
 */
static void put_look(Buf* b, const char* what, CFDictionaryRef d) {
    Buf list = {0};
    put_plist(d, &list);
    put_record(b, ".", what, "blob");
    put32(b, (u32)list.n);
    buf_puts(b, buf_str(&list));
    buf_free(&list);
}

/**
 * Return how the window is: where, how large, and without bars.
 * @return (CFDictionaryRef)
 */
static CFDictionaryRef window_look(void) {
    static const char* const off[] = {
        "ContainerShowSidebar", "PreviewPaneVisibility", "ShowPathbar", "ShowSidebar",
        "ShowStatusBar",        "ShowTabView",           "ShowToolbar"};
    CFMutableDictionaryRef d = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks,
                                                         &kCFTypeDictionaryValueCallBacks);
    CFStringRef at = CFStringCreateWithFormat(NULL, NULL, CFSTR("{{%d, %d}, {%d, %d}}"), 240, 260,
                                              DISK_W, DISK_H + DISK_TITLE_H);
    CFDictionarySetValue(d, CFSTR("WindowBounds"), at);
    CFRelease(at);
    for (size_t i = 0; i < ARRAY_LEN(off); i++) {
        CFStringRef k = CFStringCreateWithCString(NULL, off[i], kCFStringEncodingUTF8);
        CFDictionarySetValue(d, k, kCFBooleanFalse);
        CFRelease(k);
    }
    return d;
}

/**
 * Return how the icons are: large, where they were put, over the picture.
 * @param alias (Str) of the picture
 * @return (CFDictionaryRef)
 */
static CFDictionaryRef icons_look(Str alias) {
    static const struct {
        const char* key;
        f64 v;
        bool whole;
    } numbers[] = {{"backgroundType", 2, true},       {"viewOptionsVersion", 1, true},
                   {"backgroundColorRed", 1, false},  {"backgroundColorGreen", 1, false},
                   {"backgroundColorBlue", 1, false}, {"gridOffsetX", 0, false},
                   {"gridOffsetY", 0, false},         {"gridSpacing", 100, false},
                   {"iconSize", DISK_ICON, false},    {"scrollPositionX", 0, false},
                   {"scrollPositionY", 0, false},     {"textSize", 13, false}};

    CFMutableDictionaryRef d = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks,
                                                         &kCFTypeDictionaryValueCallBacks);
    for (size_t i = 0; i < ARRAY_LEN(numbers); i++) {
        const f64 real  = numbers[i].v;
        const int whole = (int)real;
        CFStringRef k   = CFStringCreateWithCString(NULL, numbers[i].key, kCFStringEncodingUTF8);
        CFNumberRef n   = numbers[i].whole ? CFNumberCreate(NULL, kCFNumberIntType, &whole)
                                           : CFNumberCreate(NULL, kCFNumberDoubleType, &real);
        CFDictionarySetValue(d, k, n);
        CFRelease(n);
        CFRelease(k);
    }
    CFDataRef a = CFDataCreate(NULL, (const UInt8*)alias.p, (CFIndex)alias.n);
    CFDictionarySetValue(d, CFSTR("backgroundImageAlias"), a);
    CFRelease(a);
    CFDictionarySetValue(d, CFSTR("arrangeBy"), CFSTR("none"));
    CFDictionarySetValue(d, CFSTR("labelOnBottom"), kCFBooleanTrue);
    CFDictionarySetValue(d, CFSTR("showIconPreview"), kCFBooleanTrue);
    CFDictionarySetValue(d, CFSTR("showItemInfo"), kCFBooleanFalse);
    return d;
}

/**
 * Append zeros up to a size.
 * @param b (Buf*)
 * @param n (size_t)
 * @return (void)
 */
static void pad_to(Buf* b, size_t n) {
    while (b->n < n)
        buf_putc(b, 0);
}

enum { TREE_AT = 32, TABLE_AT = 2048, LEAF_AT = 4096, LEAF_SIZE = 4096 };

/**
 * Append the table of the blocks and of what is free between them.
 * @param b (Buf*)
 * @return (void)
 */
static void put_table(Buf* b) {
    const size_t from = b->n;
    put32(b, 3);
    put32(b, 0);
    put32(b, TABLE_AT | 11);
    put32(b, TREE_AT | 5);
    put32(b, LEAF_AT | 12);
    pad_to(b, from + 8 + 256 * 4);
    put32(b, 1);
    buf_puts(b, S("\4DSDB"));
    put32(b, 1);
    for (u32 power = 0; power < 32; power++) {
        const bool free_one = power > 5 && power < 31 && power != 11 && power != 12;
        put32(b, free_one);
        if (free_one)
            put32(b, 1u << power);
    }
}

/**
 * Write the file for the Finder at the root of a disk.
 * @param root (const char*)
 * @param app (const char*) the name of the application there
 * @return (bool)
 */
static bool image_write_places(const char* root, const char* app) {
    Buf alias = {0}, leaf = {0}, all = {0};
    char path[1400];
    if (!image_alias(root, &alias))
        return false;
    put32(&leaf, 0);
    put32(&leaf, 6);
    put_look(&leaf, "bwsp", window_look());
    put_look(&leaf, "icvp", icons_look(buf_str(&alias)));
    put_record(&leaf, ".", "vSrn", "long");
    put32(&leaf, 1);
    put_place(&leaf, DISK_FOLDER, DISK_W + 300, DISK_ICON_Y);
    const bool first = strcasecmp(app, "Applications") < 0;
    if (first)
        put_place(&leaf, app, DISK_APP_X, DISK_ICON_Y);
    put_place(&leaf, "Applications", DISK_LINK_X, DISK_ICON_Y);
    if (!first)
        put_place(&leaf, app, DISK_APP_X, DISK_ICON_Y);
    put32(&all, 1);
    buf_puts(&all, S("Bud1"));
    put32(&all, TABLE_AT);
    put32(&all, 2048);
    put32(&all, TABLE_AT);
    pad_to(&all, 4 + TREE_AT);
    put32(&all, 2);
    put32(&all, 0);
    put32(&all, 6);
    put32(&all, 1);
    put32(&all, LEAF_SIZE);
    pad_to(&all, 4 + TABLE_AT);
    put_table(&all);
    pad_to(&all, 4 + LEAF_AT);
    buf_puts(&all, buf_str(&leaf));
    pad_to(&all, 4 + LEAF_AT + LEAF_SIZE);
    snprintf(path, sizeof path, "%s/.DS_Store", root);
    const bool ok = leaf.n <= LEAF_SIZE && file_write(path, buf_str(&all));
    buf_free(&alias);
    buf_free(&leaf);
    buf_free(&all);
    return ok;
}

/**
 * Put the picture and the icon into a folder that a disk is made of.
 * @param dir (const char*)
 * @return (bool)
 */
static bool image_dress(const char* dir) {
    char path[1400];
    Buf icon = {0};
    snprintf(path, sizeof path, "%s/" DISK_FOLDER, dir);
    if (mkdir(path, 0755))
        return false;
    snprintf(path, sizeof path, "%s/" DISK_FOLDER "/" DISK_FILE, dir);
    bool ok = image_write_ground(path) && icns_make(image_paint_icon, &icon);
    snprintf(path, sizeof path, "%s/.VolumeIcon.icns", dir);
    ok = ok && file_write(path, buf_str(&icon));
    buf_free(&icon);
    return ok;
}

/**
 * Give the disk at a place its icon and the places of what is on it.
 * @param root (const char*) where it is mounted
 * @param app (const char*) the name of the application there
 * @return (bool)
 */
static bool image_arrange(const char* root, const char* app) {
    u8 info[32] = {[8] = 4};
    return image_write_places(root, app) &&
           !setxattr(root, XATTR_FINDERINFO_NAME, info, sizeof info, 0, 0);
}

/**
 * Make a disk image with an application, the folder it is to be dragged to, and a window that
 * shows how. The disk is made twice: once to be written to, as only a mounted disk can be arranged,
 * and then packed. Nothing of it is seen on the screen meanwhile.
 * @param app (const char*)
 * @param out (const char*)
 * @param dry (bool) run only says what it would do
 * @param run (bool (*)(void* ud, char* const* args)) runs a program of the system
 * @param ud (void*) for run
 * @return (bool)
 */
static bool disk_make(const char* app, const char* out, bool dry,
                      bool (*run)(void* ud, char* const* args), void* ud) {
    char dir[1100], app_to[1300], link[1300], all[1200], disk[1200], at[1200];
    const char* slash = strrchr(app, '/');
    const char* name  = slash ? slash + 1 : app;
    snprintf(dir, sizeof dir, "%s.XXXXXX", out);
    if (!mkdtemp(dir))
        return false;
    snprintf(all, sizeof all, "%s/all", dir);
    snprintf(at, sizeof at, "%s/at", dir);
    snprintf(disk, sizeof disk, "%s/disk.dmg", dir);
    snprintf(app_to, sizeof app_to, "%s/%s", all, name);
    snprintf(link, sizeof link, "%s/Applications", all);
    bool ok = !mkdir(all, 0755) && !mkdir(at, 0755) && image_dress(all) &&
              !symlink("/Applications", link) &&
              run(ud, (char*[]){"/usr/bin/ditto", (char*)app, app_to, NULL}) &&
              run(ud, (char*[]){"/usr/bin/hdiutil", "create", "-quiet", "-volname", APP_NAME,
                                "-srcfolder", all, "-fs", "HFS+", "-format", "UDRW", disk, NULL}) &&
              run(ud, (char*[]){"/usr/bin/hdiutil", "attach", "-quiet", "-nobrowse", "-noautoopen",
                                "-mountpoint", at, disk, NULL});
    if (ok) {
        ok = dry || image_arrange(at, name);
        ok = run(ud, (char*[]){"/usr/bin/hdiutil", "detach", "-quiet", at, NULL}) && ok;
    }
    ok = ok && run(ud, (char*[]){"/usr/bin/hdiutil", "convert", "-quiet", disk, "-format", "ULFO",
                                 "-ov", "-o", (char*)out, NULL});
    removefile(dir, NULL, REMOVEFILE_RECURSIVE);
    return ok;
}
#endif
