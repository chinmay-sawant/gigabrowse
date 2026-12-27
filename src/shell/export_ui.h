#ifndef SHELL_EXPORT_UI_H
#define SHELL_EXPORT_UI_H
#include "export.h"
#include "window_priv.h"

typedef enum {
    EXPORT_COPY_TEXT,
    EXPORT_COPY_PAGE,
    EXPORT_SAVE_PAGE,
    EXPORT_COPY_TABLE,
    EXPORT_SAVE_CSV,
    EXPORT_SAVE_JSON
} ExportJob;

bool export_can(const Tab* t);
void export_run(Win* w, ExportJob job);
f64 export_pump(f64 now);
void export_told(void* ud, Page* from, HostTopic what, Str bytes, Buf* out);
void export_end(void);
#endif
