#define Point MacPoint
#define Rect MacRect
#define FontVariation MacFontVariation
#include <AudioToolbox/AudioToolbox.h>
#include <VideoToolbox/VideoToolbox.h>
#undef Point
#undef Rect
#undef FontVariation
#undef MIN
#undef MAX
#include "encode_mac.h"

typedef struct MacEncoder {
    VTCompressionSessionRef session;
    VTPixelTransferSessionRef scaler;
    void (*out)(void* ud, const MediaPacket* p);
    void* ud;
    MediaFormat* fmt;
    int w, h;
    f64 last;
} MacEncoder;

/**
 * Set a number of an encoder; what it does not know is left as it is.
 * @param s (VTCompressionSessionRef)
 * @param key (CFStringRef)
 * @param v (int)
 * @return (void)
 */
static void set_int(VTCompressionSessionRef s, CFStringRef key, int v) {
    CFNumberRef n = CFNumberCreate(NULL, kCFNumberIntType, &v);
    VTSessionSetProperty(s, key, n);
    CFRelease(n);
}

/**
 * Write the avcC of a format that the encoder made.
 * @param d (CMFormatDescriptionRef)
 * @param out (Buf*)
 * @return (bool)
 */
static bool avcc_of(CMFormatDescriptionRef d, Buf* out) {
    const u8 *sps, *pps;
    size_t ns, np;
    if (CMVideoFormatDescriptionGetH264ParameterSetAtIndex(d, 0, &sps, &ns, NULL, NULL) ||
        CMVideoFormatDescriptionGetH264ParameterSetAtIndex(d, 1, &pps, &np, NULL, NULL) || ns < 4)
        return false;
    const u8 head[] = {1, sps[1], sps[2], sps[3], 0xff, 0xe1, (u8)(ns >> 8), (u8)ns};
    const u8 mid[]  = {1, (u8)(np >> 8), (u8)np};
    buf_put(out, head, sizeof head);
    buf_put(out, sps, ns);
    buf_put(out, mid, sizeof mid);
    buf_put(out, pps, np);
    return true;
}

/**
 * A picture is coded (VTCompressionOutputCallback).
 * @param ud (void*) MacEncoder
 * @param ref (void*)
 * @param err (OSStatus)
 * @param flags (VTEncodeInfoFlags)
 * @param sample (CMSampleBufferRef)
 * @return (void)
 */
static void on_coded(void* ud, void* ref, OSStatus err, VTEncodeInfoFlags flags,
                     CMSampleBufferRef sample) {
    MacEncoder* e = ud;
    if (err || !sample || flags & kVTEncodeInfo_FrameDropped)
        return;
    CFArrayRef list = CMSampleBufferGetSampleAttachmentsArray(sample, false);
    const bool key =
        !list || !CFArrayGetCount(list) ||
        !CFDictionaryContainsKey(CFArrayGetValueAtIndex(list, 0), kCMSampleAttachmentKey_NotSync);
    CMFormatDescriptionRef desc = CMSampleBufferGetFormatDescription(sample);
    if (key && desc) {
        MediaFormat* f = media_format_new(MEDIA_VIDEO, CODEC_H264);
        f->w           = e->w;
        f->h           = e->h;
        if (avcc_of(desc, &f->config)) {
            media_format_unref(e->fmt);
            e->fmt = f;
        } else
            media_format_unref(f);
    }
    CMBlockBufferRef block = CMSampleBufferGetDataBuffer(sample);
    const size_t n         = block ? CMBlockBufferGetDataLength(block) : 0;
    char* data             = n && e->fmt ? malloc(n) : NULL;
    if (data && !CMBlockBufferCopyDataBytes(block, 0, n, data)) {
        const f64 at        = CMTimeGetSeconds(CMSampleBufferGetPresentationTimeStamp(sample));
        const MediaPacket p = {
            .fmt = e->fmt, .pts = at, .dts = at, .key = key, .data = data, .n = n};
        e->out(e->ud, &p);
    }
    free(data);
}

/**
 * MediaPlatform.picture_encoder: H.264, constrained baseline for calls and high for files, without
 * pictures that refer to later ones.
 * @param want (const MediaEncode*)
 * @param out (void (*)(void* ud, const MediaPacket* p))
 * @param ud (void*)
 * @return (void*) NULL when it cannot
 */
void* mac_picture_encoder(const MediaEncode* want, void (*out)(void* ud, const MediaPacket* p),
                          void* ud) {
    if (want->codec != CODEC_H264 || want->w < 16 || want->h < 16 || want->w > 8192 ||
        want->h > 8192)
        return NULL;
    MacEncoder* e = xcalloc(1, sizeof *e);
    *e            = (MacEncoder){.out = out, .ud = ud, .w = want->w, .h = want->h, .last = -1};
    if (VTCompressionSessionCreate(NULL, want->w, want->h, kCMVideoCodecType_H264, NULL, NULL, NULL,
                                   on_coded, e, &e->session)) {
        free(e);
        return NULL;
    }
    VTSessionSetProperty(e->session, kVTCompressionPropertyKey_RealTime, kCFBooleanTrue);
    VTSessionSetProperty(e->session, kVTCompressionPropertyKey_AllowFrameReordering,
                         kCFBooleanFalse);
    if (!want->live || VTSessionSetProperty(e->session, kVTCompressionPropertyKey_ProfileLevel,
                                            kVTProfileLevel_H264_ConstrainedBaseline_AutoLevel))
        VTSessionSetProperty(e->session, kVTCompressionPropertyKey_ProfileLevel,
                             want->live ? kVTProfileLevel_H264_Baseline_AutoLevel
                                        : kVTProfileLevel_H264_High_AutoLevel);
    if (want->live)
        set_int(e->session, kVTCompressionPropertyKey_MaxFrameDelayCount, 0);
    set_int(e->session, kVTCompressionPropertyKey_MaxKeyFrameInterval, want->live ? 3000 : 90);
    set_int(e->session, kVTCompressionPropertyKey_ExpectedFrameRate, 30);
    set_int(e->session, kVTCompressionPropertyKey_AverageBitRate, want->bits);
    VTCompressionSessionPrepareToEncodeFrames(e->session);
    return e;
}

/**
 * Make a picture that the encoder can read.
 * @param w (int)
 * @param h (int)
 * @return (CVPixelBufferRef) NULL when there is none
 */
static CVPixelBufferRef buffer_new(int w, int h) {
    CVPixelBufferRef b    = NULL;
    CFDictionaryRef empty = CFDictionaryCreate(NULL, NULL, NULL, 0, &kCFTypeDictionaryKeyCallBacks,
                                               &kCFTypeDictionaryValueCallBacks);
    const void *k[] = {kCVPixelBufferIOSurfacePropertiesKey}, *v[] = {empty};
    CFDictionaryRef d = CFDictionaryCreate(NULL, k, v, 1, &kCFTypeDictionaryKeyCallBacks,
                                           &kCFTypeDictionaryValueCallBacks);
    CVPixelBufferCreate(NULL, (size_t)w, (size_t)h, kCVPixelFormatType_32BGRA, d, &b);
    CFRelease(d);
    CFRelease(empty);
    return b;
}

/**
 * Copy a picture for the encoder.
 * @param s (const Surface*)
 * @return (CVPixelBufferRef) NULL when there is none
 */
static CVPixelBufferRef copy_in(const Surface* s) {
    CVPixelBufferRef b = buffer_new(s->w, s->h);
    if (!b || CVPixelBufferLockBaseAddress(b, 0)) {
        CVPixelBufferRelease(b);
        return NULL;
    }
    char* to          = CVPixelBufferGetBaseAddress(b);
    const size_t line = CVPixelBufferGetBytesPerRow(b);
    for (int y = 0; y < s->h; y++)
        memcpy(to + (size_t)y * line, s->px + (size_t)y * (size_t)s->stride, (size_t)s->w * 4);
    CVPixelBufferUnlockBaseAddress(b, 0);
    return b;
}

/**
 * Bring a picture to the size of the encoder, with black at the sides when its shape differs.
 * @param e (MacEncoder*)
 * @param in (CVPixelBufferRef) released
 * @return (CVPixelBufferRef) NULL when that fails
 */
static CVPixelBufferRef fit(MacEncoder* e, CVPixelBufferRef in) {
    if ((int)CVPixelBufferGetWidth(in) == e->w && (int)CVPixelBufferGetHeight(in) == e->h)
        return in;
    if (!e->scaler) {
        VTPixelTransferSessionCreate(NULL, &e->scaler);
        VTSessionSetProperty(e->scaler, kVTPixelTransferPropertyKey_ScalingMode,
                             kVTScalingMode_Letterbox);
    }
    CVPixelBufferRef out = buffer_new(e->w, e->h);
    if (out && (!e->scaler || VTPixelTransferSessionTransferImage(e->scaler, in, out))) {
        CVPixelBufferRelease(out);
        out = NULL;
    }
    CVPixelBufferRelease(in);
    return out;
}

/**
 * MediaPlatform.picture_encode.
 * @param enc (void*)
 * @param f (MediaFrame*)
 * @param at (f64) seconds
 * @param key (bool)
 * @return (bool)
 */
bool mac_picture_encode(void* enc, MediaFrame* f, f64 at, bool key) {
    MacEncoder* e      = enc;
    CVPixelBufferRef b = f->native ? CVPixelBufferRetain(f->native) : f->s ? copy_in(f->s) : NULL;
    if (at <= e->last)
        at = e->last + .001;
    if (b)
        b = fit(e, b);
    if (!b)
        return false;
    const void *k[] = {kVTEncodeFrameOptionKey_ForceKeyFrame}, *v[] = {kCFBooleanTrue};
    CFDictionaryRef how = key ? CFDictionaryCreate(NULL, k, v, 1, &kCFTypeDictionaryKeyCallBacks,
                                                   &kCFTypeDictionaryValueCallBacks)
                              : NULL;
    const OSStatus err  = VTCompressionSessionEncodeFrame(
        e->session, b, CMTimeMakeWithSeconds(at, 90000), kCMTimeInvalid, how, NULL, NULL);
    if (how)
        CFRelease(how);
    CVPixelBufferRelease(b);
    e->last = at;
    return !err;
}

/**
 * MediaPlatform.picture_encoder_bits.
 * @param enc (void*)
 * @param bits (int)
 * @return (void)
 */
void mac_picture_encoder_bits(void* enc, int bits) {
    set_int(((MacEncoder*)enc)->session, kVTCompressionPropertyKey_AverageBitRate, bits);
}

/**
 * MediaPlatform.picture_encoder_close: what is under way still comes out.
 * @param enc (void*)
 * @return (void)
 */
void mac_picture_encoder_close(void* enc) {
    MacEncoder* e = enc;
    VTCompressionSessionCompleteFrames(e->session, kCMTimeInvalid);
    VTCompressionSessionInvalidate(e->session);
    CFRelease(e->session);
    if (e->scaler) {
        VTPixelTransferSessionInvalidate(e->scaler);
        CFRelease(e->scaler);
    }
    media_format_unref(e->fmt);
    free(e);
}

typedef struct MacSpeaker {
    AudioConverterRef conv;
    MediaFormat* fmt;
    const f32* in;
} MacSpeaker;

enum { NO_MORE = 'nomo' };

/**
 * Give the converter the samples at hand, once.
 * @param c (AudioConverterRef)
 * @param n (UInt32*)
 * @param io (AudioBufferList*)
 * @param desc (AudioStreamPacketDescription**)
 * @param ud (void*) MacSpeaker
 * @return (OSStatus)
 */
static OSStatus feed(AudioConverterRef c, UInt32* n, AudioBufferList* io,
                     AudioStreamPacketDescription** desc, void* ud) {
    MacSpeaker* a = ud;
    if (!a->in) {
        *n = 0;
        return NO_MORE;
    }
    const UInt32 frame              = (UInt32)a->fmt->channels * (UInt32)sizeof(f32);
    *n                              = (UInt32)a->fmt->frames;
    io->mBuffers[0].mData           = (void*)a->in;
    io->mBuffers[0].mDataByteSize   = *n * frame;
    io->mBuffers[0].mNumberChannels = (UInt32)a->fmt->channels;
    a->in                           = NULL;
    return noErr;
}

/**
 * Write the setup that files need for the packets: OpusHead, or an AudioSpecificConfig.
 * @param f (MediaFormat*)
 * @return (void)
 */
static void describe(MediaFormat* f) {
    const u8 ch = (u8)f->channels;
    if (f->codec == CODEC_OPUS) {
        buf_puts(&f->config, S("OpusHead"));
        const u8 rest[] = {1, ch, 0x38, 1, 0x80, 0xbb, 0, 0, 0, 0, 0};
        buf_put(&f->config, rest, sizeof rest);
    } else {
        const int rate = f->rate == 48000 ? 3 : 4;
        const u8 asc[] = {(u8)(2 << 3 | rate >> 1), (u8)((rate & 1) << 7 | ch << 3)};
        buf_put(&f->config, asc, sizeof asc);
    }
}

/**
 * MediaPlatform.sound_encoder.
 * @param want (const MediaEncode*)
 * @return (void*) NULL when it cannot
 */
void* mac_sound_encoder(const MediaEncode* want) {
    const bool opus = want->codec == CODEC_OPUS;
    if ((!opus && want->codec != CODEC_AAC) || want->channels < 1 || want->channels > 2 ||
        (want->rate != 48000 && (opus || want->rate != 44100)))
        return NULL;
    MacSpeaker* a    = xcalloc(1, sizeof *a);
    a->fmt           = media_format_new(MEDIA_AUDIO, want->codec);
    a->fmt->rate     = want->rate;
    a->fmt->channels = want->channels;
    a->fmt->frames   = opus ? 960 : 1024;
    describe(a->fmt);
    const UInt32 ch = (UInt32)want->channels, frame = ch * (UInt32)sizeof(f32);
    const AudioStreamBasicDescription pcm = {.mSampleRate = want->rate,
                                             .mFormatID   = kAudioFormatLinearPCM,
                                             .mFormatFlags =
                                                 kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked,
                                             .mBytesPerPacket   = frame,
                                             .mFramesPerPacket  = 1,
                                             .mBytesPerFrame    = frame,
                                             .mChannelsPerFrame = ch,
                                             .mBitsPerChannel   = 32};

    const AudioStreamBasicDescription coded = {.mSampleRate = want->rate,
                                               .mFormatID =
                                                   opus ? kAudioFormatOpus : kAudioFormatMPEG4AAC,
                                               .mFramesPerPacket  = (UInt32)a->fmt->frames,
                                               .mChannelsPerFrame = ch};
    if (AudioConverterNew(&pcm, &coded, &a->conv)) {
        media_format_unref(a->fmt);
        free(a);
        return NULL;
    }
    const UInt32 bits = (UInt32)want->bits;
    AudioConverterSetProperty(a->conv, kAudioConverterEncodeBitRate, sizeof bits, &bits);
    return a;
}

/**
 * MediaPlatform.sound_encoder_format.
 * @param enc (void*)
 * @return (MediaFormat*) borrowed
 */
MediaFormat* mac_sound_encoder_format(void* enc) { return ((MacSpeaker*)enc)->fmt; }

/**
 * MediaPlatform.sound_encode.
 * @param enc (void*)
 * @param pcm (const f32*) one packet
 * @param out (u8*)
 * @param cap (int)
 * @return (int)
 */
int mac_sound_encode(void* enc, const f32* pcm, u8* out, int cap) {
    MacSpeaker* a = enc;
    a->in         = pcm;
    UInt32 n      = 1;
    AudioStreamPacketDescription desc;
    AudioBufferList list = {1, {{(UInt32)a->fmt->channels, (UInt32)cap, out}}};
    const OSStatus err   = AudioConverterFillComplexBuffer(a->conv, feed, a, &n, &list, &desc);
    if (err && err != NO_MORE)
        return -1;
    return n ? (int)desc.mDataByteSize : 0;
}

/**
 * MediaPlatform.sound_encoder_close.
 * @param enc (void*)
 * @return (void)
 */
void mac_sound_encoder_close(void* enc) {
    MacSpeaker* a = enc;
    AudioConverterDispose(a->conv);
    media_format_unref(a->fmt);
    free(a);
}
