#include "printer.h"
#include <ApplicationServices/ApplicationServices.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/**
 * Copy a CFString to a C string.
 * @param s (CFStringRef) may be NULL
 * @return (char*) never NULL
 */
static char* copy_text(CFStringRef s) {
    const CFIndex cap =
        s ? CFStringGetMaximumSizeForEncoding(CFStringGetLength(s), kCFStringEncodingUTF8) + 1 : 1;
    char* out = calloc(1, (size_t)cap);
    if (!out)
        abort();
    if (s && !CFStringGetCString(s, out, cap, kCFStringEncodingUTF8))
        out[0] = 0;
    return out;
}

/**
 * List the printers that are set up on this Mac.
 * @param out (PrinterList*)
 * @return (bool)
 */
static bool list(PrinterList* out) {
    CFArrayRef all = NULL;
    *out           = (PrinterList){0};
    if (PMServerCreatePrinterList(kPMServerLocal, &all) != noErr || !all)
        return false;
    const CFIndex n = CFArrayGetCount(all);
    out->p          = calloc((size_t)n + 1, sizeof *out->p);
    for (CFIndex i = 0; out->p && i < n; i++) {
        PMPrinter p      = (PMPrinter)(uintptr_t)CFArrayGetValueAtIndex(all, i);
        out->p[out->n++] = (Printer){.id     = copy_text(PMPrinterGetID(p)),
                                     .name   = copy_text(PMPrinterGetName(p)),
                                     .chosen = PMPrinterIsDefault(p)};
    }
    CFRelease(all);
    return out->p != NULL;
}

/**
 * Find the paper of a printer that has a size, and make a page format of it.
 * @param p (PMPrinter)
 * @param job (const PrintJob*)
 * @return (PMPageFormat) or NULL: the printer decides
 */
static PMPageFormat format_for(PMPrinter p, const PrintJob* job) {
    enum { SLACK = 3 };

    CFArrayRef papers = NULL;
    PMPageFormat out  = NULL;
    if (PMPrinterGetPaperList(p, &papers) != noErr || !papers)
        return NULL;
    for (CFIndex i = 0; i < CFArrayGetCount(papers) && !out; i++) {
        PMPaper paper = (PMPaper)(uintptr_t)CFArrayGetValueAtIndex(papers, i);
        double w = 0, h = 0;
        if (PMPaperGetWidth(paper, &w) == noErr && PMPaperGetHeight(paper, &h) == noErr &&
            fabs(w - (double)job->w) < SLACK && fabs(h - (double)job->h) < SLACK &&
            PMCreatePageFormatWithPMPaper(&out, paper) != noErr)
            out = NULL;
    }
    if (out && job->landscape)
        PMSetOrientation(out, kPMLandscape, false);
    return out;
}

/**
 * Hand a file to the queue of a printer.
 * @param p (PMPrinter)
 * @param job (const PrintJob*)
 * @return (bool)
 */
static bool spool(PMPrinter p, const PrintJob* job) {
    PMPrintSettings set  = NULL;
    PMPrintSession using = NULL;
    CFStringRef title    = CFStringCreateWithCString(NULL, job->title, kCFStringEncodingUTF8);

    CFURLRef file = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8*)job->file,
                                                            (CFIndex)strlen(job->file), false);
    bool ok       = title && file && PMCreateSession(&using) == noErr &&
              PMSessionSetCurrentPMPrinter(using, p) == noErr &&
              PMCreatePrintSettings(&set) == noErr &&
              PMSessionDefaultPrintSettings(using, set) == noErr;
    if (ok) {
        PMPageFormat format = format_for(p, job);
        PMPrintSettingsSetJobName(set, title);
        PMSetCopies(set, (UInt32)job->copies, false);
        PMSetCollate(set, true);
        PMSetDuplex(set, !job->two_sided  ? kPMDuplexNone
                         : job->landscape ? kPMDuplexTumble
                                          : kPMDuplexNoTumble);
        ok = PMPrinterPrintWithFile(p, set, format, CFSTR("application/pdf"), file) == noErr;
        if (format)
            PMRelease(format);
    }
    if (set)
        PMRelease(set);
    if (using)
        PMRelease(using);
    if (file)
        CFRelease(file);
    if (title)
        CFRelease(title);
    return ok;
}

/**
 * Print a file.
 * @param job (const PrintJob*)
 * @return (bool) false: the printer is gone or refuses
 */
static bool send(const PrintJob* job) {
    CFStringRef id = CFStringCreateWithCString(NULL, job->printer, kCFStringEncodingUTF8);
    PMPrinter p    = id ? PMPrinterCreateFromPrinterID(id) : NULL;
    const bool ok  = p && spool(p, job);
    if (p)
        PMRelease(p);
    if (id)
        CFRelease(id);
    return ok;
}

/**
 * Tell whether US Letter is the paper of the country the user has set.
 * @return (bool)
 */
static bool letter(void) {
    static const char* const lands[] = {"US", "CA", "MX", "CL", "CO", "CR", "DO",
                                        "GT", "NI", "PA", "PH", "PR", "SV", "VE"};
    CFLocaleRef here                 = CFLocaleCopyCurrent();
    char* land = copy_text(here ? CFLocaleGetValue(here, kCFLocaleCountryCode) : NULL);
    bool yes   = false;
    for (size_t i = 0; i < sizeof lands / sizeof *lands; i++)
        yes |= !strcmp(land, lands[i]);
    free(land);
    if (here)
        CFRelease(here);
    return yes;
}

/**
 * Return the printing calls of this system.
 * @return (const PrinterOps*)
 */
const PrinterOps* printer_system(void) {
    static const PrinterOps ops = {.list = list, .send = send, .letter = letter};
    return &ops;
}
