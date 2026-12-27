#ifndef IMAGE_H
#define IMAGE_H
#include "gfx.h"

typedef struct ImageFrame {
    Surface* s;
    f32 delay_ms;
} ImageFrame;

typedef struct Image {
    int w, h;
    ImageFrame* frames;
    int nframes;
    int loops;
    f32 density;
    int orientation;
    int lent;
    bool lossy;
    bool straight;
    Buf file;
} Image;

Image* image_decode(Str data);
Image* image_decode_straight(Str data);
Image* image_decode_for(Str data, u64 owner, bool straight);
extern Image* (*image_decode_elsewhere)(Str data, u64 owner, bool straight);
void image_free(Image* im);
bool image_size(Str data, int* w, int* h);
Surface* image_unorient(const Surface* s, int orientation);

enum { IMAGE_VP8 = 1, IMAGE_AV1 };

typedef struct ImageVideo ImageVideo;
ImageVideo* image_video_new(int codec);
void image_video_free(ImageVideo* v);
bool image_video_next(ImageVideo* v, Str packet, Image** out);
const char* image_sniff(Str data);

typedef struct JpegInfo {
    int w, h, comps, orientation;
    bool rgb;
    Buf icc;
} JpegInfo;

bool jpeg_info(Str data, JpegInfo* out);
bool jpeg_samples(Str data, int transform, int* w, int* h, int* n, Buf* out);
bool png_encode(const Surface* s, Buf* out);
typedef struct PngWriter PngWriter;
PngWriter* png_writer_new(int w, int h, bool alpha, Buf* out);
void png_writer_rows(PngWriter* p, const Surface* s, int n, Buf* out);
void png_writer_free(PngWriter* p);
bool jpeg_encode(const Surface* s, int quality, Buf* out);
bool inflate_raw(Str in, Buf* out, size_t max_out);
bool inflate_zlib(Str in, Buf* out, size_t max_out);
bool inflate_gzip(Str in, Buf* out, size_t max_out);
bool brotli_decode(Str in, Buf* out, size_t max_out);
bool zstd_decode(Str in, Buf* out, size_t max_out);

typedef enum { INFLATE_RAW, INFLATE_ZLIB, INFLATE_GZIP } InflateFormat;

bool inflate_stream(Str in, InflateFormat fmt, Buf* out, size_t max_out, size_t* used);
typedef struct Inflater Inflater;
Inflater* inflater_new(InflateFormat fmt);
int inflater_feed(Inflater* z, Str in, Buf* out, bool* extra);
void inflater_free(Inflater* z);
void deflate_piece(Str in, bool last, Buf* out);
void deflate_raw(Str in, Buf* out);
void deflate_zlib(Str in, Buf* out);
void deflate_gzip(Str in, Buf* out);
#endif
