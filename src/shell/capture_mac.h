#ifndef CAPTURE_MAC_H
#define CAPTURE_MAC_H
#include "shell.h"
void mac_modes(void* device, CaptureDevice* out);
void* mac_record(const CaptureWish* wish, struct LiveSource* to);
void mac_resize(void* recording, const CaptureWish* wish);
void mac_stop(void* recording);
int mac_record_missing(void);
#endif
