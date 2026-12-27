#ifndef ENCODE_MAC_H
#define ENCODE_MAC_H
#include "media.h"
void* mac_picture_encoder(const MediaEncode* want, void (*out)(void* ud, const MediaPacket* p),
                          void* ud);
bool mac_picture_encode(void* enc, MediaFrame* f, f64 at, bool key);
void mac_picture_encoder_bits(void* enc, int bits);
void mac_picture_encoder_close(void* enc);
void* mac_sound_encoder(const MediaEncode* want);
MediaFormat* mac_sound_encoder_format(void* enc);
int mac_sound_encode(void* enc, const f32* pcm, u8* out, int cap);
void mac_sound_encoder_close(void* enc);
#endif
