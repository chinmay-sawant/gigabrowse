#include "../src/shell/shell.h"
#include <stdio.h>

/**
 * Write a file into a directory, or print why not and exit with 1.
 * @param dir (const char*)
 * @param name (const char*)
 * @param s (Str)
 * @return (void)
 */
static void put_file(const char* dir, const char* name, Str s) {
    char path[1200];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    if (file_write(path, s))
        return;
    fprintf(stderr, "winres: cannot write %s\n", path);
    exit(1);
}

/**
 * Append the lowest n bytes of v, the lowest first.
 * @param b (Buf*)
 * @param v (u32)
 * @param n (int)
 * @return (void)
 */
static void put(Buf* b, u32 v, int n) {
    for (int i = 0; i < n; i++)
        buf_putc(b, (char)(v >> 8 * i));
}

/**
 * Append the icon as a PNG. Other programs leave less space around theirs than those of macOS, so
 * it is drawn larger.
 * @param px (int)
 * @param out (Buf*)
 * @return (bool)
 */
static bool draw(int px, Buf* out) {
    Surface* s = surface_new(px, px);
    if (!s)
        return false;
    Canvas* c = canvas_new(s);
    f32 k     = 1024.f / 880;
    f32 d     = (f32)px * (1 - k) / 2;
    canvas_concat(c, (Mat){k, 0, 0, k, d, d});
    ui_app_icon(c, (f32)px);
    canvas_free(c);
    bool ok = png_encode(s, out);
    surface_free(s);
    return ok;
}

/**
 * Write the icon in the sizes of title bars, lists, the taskbar and large tiles, at every scale of
 * a screen.
 * @param dir (const char*)
 * @return (void)
 */
static void icon(const char* dir) {
    static const int px[] = {16, 20, 24, 32, 40, 48, 64, 96, 128, 256};
    Buf file = {0}, all = {0};
    u32 at = 6 + 16 * ARRAY_LEN(px);
    put(&file, 0, 2);
    put(&file, 1, 2);
    put(&file, ARRAY_LEN(px), 2);
    for (size_t i = 0; i < ARRAY_LEN(px); i++) {
        size_t old = all.n;
        if (!draw(px[i], &all)) {
            fprintf(stderr, "winres: cannot draw the icon\n");
            exit(1);
        }
        put(&file, (u32)px[i] & 255, 1);
        put(&file, (u32)px[i] & 255, 1);
        put(&file, 0, 2);
        put(&file, 1, 2);
        put(&file, 32, 2);
        put(&file, (u32)(all.n - old), 4);
        put(&file, at + (u32)old, 4);
    }
    buf_puts(&file, buf_str(&all));
    put_file(dir, "browser.ico", buf_str(&file));
    buf_free(&all);
    buf_free(&file);
}

/**
 * Write the manifest: controls of today, sharp on every screen, paths longer than 260 characters,
 * and no question for administrator rights.
 * @param dir (const char*)
 * @return (void)
 */
static void manifest(const char* dir) {
    put_file(dir, "browser.manifest",
             S("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
               "<assembly xmlns=\"urn:schemas-microsoft-com:asm.v1\" manifestVersion=\"1.0\">\n"
               "<dependency><dependentAssembly><assemblyIdentity type=\"win32\" "
               "name=\"Microsoft.Windows.Common-Controls\" version=\"6.0.0.0\" "
               "processorArchitecture=\"*\" publicKeyToken=\"6595b64144ccf1df\" language=\"*\"/>"
               "</dependentAssembly></dependency>\n"
               "<trustInfo xmlns=\"urn:schemas-microsoft-com:asm.v3\"><security>"
               "<requestedPrivileges><requestedExecutionLevel level=\"asInvoker\" "
               "uiAccess=\"false\"/></requestedPrivileges></security></trustInfo>\n"
               "<compatibility xmlns=\"urn:schemas-microsoft-com:compatibility.v1\"><application>"
               "<supportedOS Id=\"{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}\"/>"
               "</application></compatibility>\n"
               "<application xmlns=\"urn:schemas-microsoft-com:asm.v3\"><windowsSettings>"
               "<dpiAware xmlns=\"http://schemas.microsoft.com/SMI/2005/WindowsSettings\">"
               "true/pm</dpiAware>"
               "<dpiAwareness xmlns=\"http://schemas.microsoft.com/SMI/2016/WindowsSettings\">"
               "PerMonitorV2</dpiAwareness>"
               "<longPathAware xmlns=\"http://schemas.microsoft.com/SMI/2016/WindowsSettings\">"
               "true</longPathAware>"
               "</windowsSettings></application>\n"
               "</assembly>\n"));
}

/**
 * Write the script that names the parts, with the version of the program.
 * @param dir (const char*)
 * @return (void)
 */
static void script(const char* dir) {
    int v[4] = {0};
    Buf b    = {0};
    sscanf(APP_VERSION, "%d.%d.%d.%d", &v[0], &v[1], &v[2], &v[3]);
    buf_printf(&b,
               "1 ICON \"browser.ico\"\n"
               "1 24 \"browser.manifest\"\n"
               "1 VERSIONINFO\n"
               "FILEVERSION %d,%d,%d,%d\nPRODUCTVERSION %d,%d,%d,%d\n"
               "FILEOS 0x40004\nFILETYPE 1\n"
               "BEGIN\nBLOCK \"StringFileInfo\"\nBEGIN\nBLOCK \"040904B0\"\nBEGIN\n",
               v[0], v[1], v[2], v[3], v[0], v[1], v[2], v[3]);
    static const char* const about[][2] = {
        {"FileDescription", APP_NAME}, {"FileVersion", APP_VERSION},
        {"InternalName", "browser"},   {"OriginalFilename", "browser.exe"},
        {"ProductName", APP_NAME},     {"ProductVersion", APP_VERSION}};
    for (size_t i = 0; i < ARRAY_LEN(about); i++)
        buf_printf(&b, "VALUE \"%s\", \"%s\"\n", about[i][0], about[i][1]);
    buf_puts(&b, S("END\nEND\nBLOCK \"VarFileInfo\"\nBEGIN\n"
                   "VALUE \"Translation\", 0x409, 1200\nEND\nEND\n"));
    put_file(dir, "browser.rc", buf_str(&b));
    buf_free(&b);
}

/**
 * Write the three files into the directory given.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: winres DIR\n");
        return 2;
    }
    icon(argv[1]);
    manifest(argv[1]);
    script(argv[1]);
    return 0;
}
