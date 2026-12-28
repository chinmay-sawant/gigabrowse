#define _POSIX_C_SOURCE 200809L
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

enum { SIZE_LIMIT = 1000, BINARY_COST = 100, SHOWN = 20, NO_HEADING = -2, OTHER_HEAD = -1 };

typedef enum Level { LEVEL_OK, LEVEL_WARN, LEVEL_FAIL } Level;

typedef struct Check {
    const char* base;
    const char* head;
    const char* labels;
    bool owner;
    bool failed;
} Check;

typedef struct Lines {
    FILE* f;
    char* text;
    size_t cap;
} Lines;

static const char* const sections[] = {"Summary", "Testing", "Linked issue", "AI assistance",
                                       "Breaking changes"};
#define SECTIONS (sizeof sections / sizeof *sections)
#define COUNT(a) (sizeof(a) / sizeof *(a))

/**
 * Print the result of one check and remember a failure.
 * @param c (Check*)
 * @param level (Level)
 * @param name (const char*)
 * @param text (const char*)
 * @return (void)
 */
static void say(Check* c, Level level, const char* name, const char* text) {
    static const char* const words[] = {"ok", "warn", "FAIL"};
    printf("%-4s %s: %s\n", words[level], name, text);
    c->failed |= level == LEVEL_FAIL;
}

/**
 * Tell whether a name is in a list that commas or lines separate.
 * @param list (const char*)
 * @param name (const char*)
 * @return (bool)
 */
static bool listed(const char* list, const char* name) {
    const size_t n = strlen(name);
    for (const char* p = list; *p;) {
        const size_t len = strcspn(p, ",\n");
        if (len == n && !strncmp(p, name, n))
            return true;
        p += len + (p[len] != 0);
    }
    return false;
}

/**
 * Tell whether a maintainer waives a rule: the owner does, and so does a label.
 * @param c (const Check*)
 * @param label (const char*)
 * @return (bool)
 */
static bool waived(const Check* c, const char* label) {
    return c->owner || listed(c->labels, label);
}

/**
 * Tell whether a text ends with one of the endings.
 * @param text (const char*)
 * @param endings (const char* const*)
 * @param n (size_t)
 * @return (bool)
 */
static bool ends_with_any(const char* text, const char* const* endings, size_t n) {
    const size_t len = strlen(text);
    for (size_t i = 0; i < n; i++) {
        const size_t m = strlen(endings[i]);
        if (len >= m && !strcmp(text + len - m, endings[i]))
            return true;
    }
    return false;
}

/**
 * Run git in this folder on the changes from base to head and open what it prints.
 * @param c (const Check*)
 * @param args (const char*) what goes before the range
 * @param paths (const char*) what goes after it
 * @return (Lines)
 */
static Lines git(const Check* c, const char* args, const char* paths) {
    char command[512];
    snprintf(command, sizeof command, "git -c core.quotePath=false %s %s...%s %s", args, c->base,
             c->head, paths);
    return (Lines){.f = popen(command, "r")};
}

/**
 * Read the next line of a pipe, whatever its length, without its line end.
 * @param in (Lines*)
 * @return (bool) false at the end
 */
static bool next_line(Lines* in) {
    if (!in->f || getline(&in->text, &in->cap, in->f) < 0)
        return false;
    in->text[strcspn(in->text, "\r\n")] = 0;
    return true;
}

/**
 * Close a pipe and free its line.
 * @param in (Lines*)
 * @return (void)
 */
static void end_lines(Lines* in) {
    if (in->f)
        pclose(in->f);
    free(in->text);
}

/**
 * Tell whether a file is made by a tool or is an asset: it does not count as a change to read.
 * @param path (const char*)
 * @return (bool)
 */
static bool generated(const char* path) {
    static const char* const endings[] = {"_data.c", "_tables.c",      "_gen.c",
                                          "_uca.c",  "date_tznames.h", "unicode/tables.c"};
    return !strncmp(path, "assets/", 7) || !strncmp(path, "third_party/", 12) ||
           ends_with_any(path, endings, COUNT(endings));
}

/**
 * Check that the change is small enough to read. A binary file counts as BINARY_COST lines.
 * @param c (Check*)
 * @return (void)
 */
static void check_size(Check* c) {
    char text[256];
    long total = 0;
    Lines in   = git(c, "diff --numstat", "");
    while (next_line(&in)) {
        long added = 0, removed = 0;
        int at = 0;
        if (sscanf(in.text, "%ld %ld %n", &added, &removed, &at) == 2 && !generated(in.text + at))
            total += added + removed;
        else if (!strncmp(in.text, "-\t-\t", 4) && !generated(in.text + 4))
            total += BINARY_COST;
    }
    end_lines(&in);
    snprintf(text, sizeof text, "%ld changed lines, the limit is %d", total, SIZE_LIMIT);
    if (total <= SIZE_LIMIT)
        say(c, LEVEL_OK, "size", text);
    else if (waived(c, "size-ok"))
        say(c, LEVEL_WARN, "size", text);
    else {
        strcat(text, ": split it, or ask a maintainer for the size-ok label");
        say(c, LEVEL_FAIL, "size", text);
    }
}

/**
 * Check that the text a change adds in documents holds no em dash.
 * @param c (Check*)
 * @return (void)
 */
static void check_dashes(Check* c) {
    char path[512] = "", text[64];
    int at = 0, found = 0;
    bool header = false;
    Lines in    = git(c, "diff -U0", "-- '*.md' '*.yml' '*.txt'");
    while (next_line(&in)) {
        const char* line = in.text;
        if (!strncmp(line, "diff --git", 10))
            header = true;
        else if (header && !strncmp(line, "+++ ", 4))
            snprintf(path, sizeof path, "%s", line + (line[4] && line[5] == '/' ? 6 : 4));
        else if (!strncmp(line, "@@", 2)) {
            header = false;
            at     = atoi(strchr(line, '+') ? strchr(line, '+') + 1 : "0");
        } else if (!header && line[0] == '+') {
            if (strstr(line, "\xE2\x80\x94") && found++ < SHOWN)
                printf("     %s:%d\n", path, at);
            at++;
        }
    }
    end_lines(&in);
    snprintf(text, sizeof text, "%d lines with an em dash", found);
    say(c, found ? LEVEL_FAIL : LEVEL_OK, "dashes", text);
}

/**
 * Tell whether a path is a program or an archive that somebody else built.
 * @param path (const char*)
 * @return (bool)
 */
static bool prebuilt(const char* path) {
    static const char* const endings[] = {".a",  ".so",  ".dylib", ".dll", ".lib",
                                          ".o",  ".exe", ".zip",   ".tar", ".tgz",
                                          ".gz", ".xz",  ".bz2",   ".7z",  ".jar"};
    return ends_with_any(path, endings, COUNT(endings));
}

/**
 * Tell whether a line that the Makefile gains links a library or fetches from the net.
 * @param line (const char*)
 * @return (bool)
 */
static bool new_library(const char* line) {
    if (line[0] != '+' || !strncmp(line, "+++", 3))
        return false;
    for (const char* p = strstr(line, " -l"); p; p = strstr(p + 1, " -l"))
        if (isalpha((unsigned char)p[3]))
            return true;
    return strstr(line, "https://") != NULL;
}

/**
 * Check that a change brings no new dependency: no downloaded code, no archive, no library.
 * @param c (Check*)
 * @return (void)
 */
static void check_deps(Check* c) {
    char text[64];
    int found = 0;
    Lines in  = git(c, "diff --name-status --diff-filter=ACR", "");
    while (next_line(&in)) {
        const char* path = strrchr(in.text, '\t');
        if (path && (!strncmp(path + 1, "third_party/", 12) || prebuilt(path + 1)) &&
            found++ < SHOWN)
            printf("     added %s\n", path + 1);
    }
    end_lines(&in);
    in = git(c, "diff -U0", "-- Makefile");
    while (next_line(&in))
        if (new_library(in.text) && found++ < SHOWN)
            printf("     Makefile %s\n", in.text);
    end_lines(&in);
    snprintf(text, sizeof text, "%d new libraries or downloads", found);
    if (!found)
        say(c, LEVEL_OK, "deps", text);
    else if (waived(c, "deps-ok"))
        say(c, LEVEL_WARN, "deps", text);
    else
        say(c, LEVEL_FAIL, "deps", "a maintainer has to say yes with the deps-ok label");
}

/**
 * Remove the html comments of a text, in place.
 * @param s (char*)
 * @return (void)
 */
static void strip_comments(char* s) {
    char* out = s;
    while (*s) {
        if (strncmp(s, "<!--", 4)) {
            *out++ = *s++;
            continue;
        }
        const char* end = strstr(s + 4, "-->");
        s               = end ? (char*)end + 3 : s + strlen(s);
    }
    *out = 0;
}

/**
 * Tell which of the required sections a line opens.
 * @param line (const char*)
 * @return (int) the number of the section, OTHER_HEAD for another heading, NO_HEADING for text
 */
static int heading(const char* line) {
    if (strncmp(line, "## ", 3))
        return NO_HEADING;
    for (size_t i = 0; i < SECTIONS; i++) {
        const size_t n = strlen(sections[i]);
        if (!strncasecmp(line + 3, sections[i], n) && !line[3 + n + strspn(line + 3 + n, " \t")])
            return (int)i;
    }
    return OTHER_HEAD;
}

/**
 * Check that the description of a pull request has each section, with something in it.
 * @param c (Check*)
 * @param body (const char*)
 * @return (void)
 */
static void check_body(Check* c, const char* body) {
    bool filled[SECTIONS] = {false};
    char* text            = strdup(body);
    int open = OTHER_HEAD, bad = 0;
    char note[64];
    strip_comments(text);
    for (char* line = strtok(text, "\n"); line; line = strtok(NULL, "\n")) {
        line[strcspn(line, "\r")] = 0;
        const int h               = heading(line);
        if (h != NO_HEADING)
            open = h;
        else if (open >= 0 && line[strspn(line, " \t")])
            filled[open] = true;
    }
    free(text);
    for (size_t i = 0; i < SECTIONS; i++)
        if (!filled[i] && ++bad)
            printf("     empty or missing: ## %s\n", sections[i]);
    snprintf(note, sizeof note, "%d sections empty or missing", bad);
    say(c, bad ? LEVEL_FAIL : LEVEL_OK, "description", note);
}

/**
 * Tell whether a name is fit to give to git: no space, no quote, no leading dash.
 * @param s (const char*)
 * @return (bool)
 */
static bool safe_ref(const char* s) {
    if (!*s || *s == '-' || strlen(s) > 100)
        return false;
    for (; *s; s++)
        if (!isalnum((unsigned char)*s) && !strchr("._/~^-", *s))
            return false;
    return true;
}

/**
 * Check the rules for a pull request: prcheck BASE HEAD, run in the clone. The environment gives
 * PR_LABELS (comma list), PR_OWNER (1 for the owner) and PR_BODY (the description).
 * @param argc (int)
 * @param argv (char**)
 * @return (int) 0 when every rule holds, 1 when one fails, 2 for a wrong call
 */
int main(int argc, char** argv) {
    if (argc != 3 || !safe_ref(argv[1]) || !safe_ref(argv[2])) {
        fputs("usage: prcheck BASE HEAD\n", stderr);
        return 2;
    }
    const char *labels = getenv("PR_LABELS"), *owner = getenv("PR_OWNER"),
               *body = getenv("PR_BODY");
    Check c          = {.base   = argv[1],
                        .head   = argv[2],
                        .labels = labels ? labels : "",
                        .owner  = owner && !strcmp(owner, "1")};
    check_size(&c);
    check_dashes(&c);
    check_deps(&c);
    if (body)
        check_body(&c, body);
    return c.failed;
}
