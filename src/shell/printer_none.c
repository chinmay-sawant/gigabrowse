#include "os.h"
#include "printer.h"
#include "shell.h"

/**
 * Find no printers.
 * @param out (PrinterList*)
 * @return (bool) false
 */
static bool none(PrinterList* out) { return false; }

/**
 * Refuse a job.
 * @param job (const PrintJob*)
 * @return (bool) false
 */
static bool refuse(const PrintJob* job) { return false; }

/**
 * Tell whether the paper of the user's country is US Letter.
 * @return (bool)
 */
static bool letter(void) {
    static const char* const lands[] = {"-US", "-CA", "-MX", "-PH", "-CO", "-VE", "-CL"};
    char here[64];
    os_locale(here, sizeof here);
    for (size_t i = 0; i < ARRAY_LEN(lands); i++)
        if (strstr(here, lands[i]))
            return true;
    return false;
}

/**
 * Return what stands in for the printers.
 * @return (const PrinterOps*)
 */
const PrinterOps* printer_system(void) {
    static const PrinterOps ops = {none, refuse, letter};
    return &ops;
}
