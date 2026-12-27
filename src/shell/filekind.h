#ifndef FILEKIND_H
#define FILEKIND_H
#include "base.h"

typedef enum {
    FK_PLAIN,
    FK_APP,
    FK_INSTALLER,
    FK_DISK,
    FK_PROGRAM,
    FK_SCRIPT,
    FK_WINDOWS,
    FK_LINUX,
    FK_JAVA,
    FK_ANDROID,
    FK_MACRO,
    FK_SHORTCUT,
    FK_PROFILE,
    FK_LOCKED,
    FK__N
} FileKind;

typedef enum { TRICK_NONE, TRICK_NAME, TRICK_CONTENT, TRICK__N } FileTrick;

typedef struct FileVerdict {
    u8 kind;
    bool inside;
    u8 trick;
} FileVerdict;

FileVerdict file_judge(const char* path, Str sent, Str name);
bool cp_is_gap(u32 cp);
bool name_hides(Str name);
void file_words(FileVerdict v, Buf* out);
const char* file_hint(FileVerdict v);
#endif
