#include "capture_mac.h"
#include "objc.h"
#include "livemedia.h"
#define Point MacPoint
#define Rect MacRect
#define FontVariation MacFontVariation
#include <AudioToolbox/AudioToolbox.h>
#include <CoreAudio/CoreAudio.h>
#include <CoreMedia/CoreMedia.h>
#include <CoreVideo/CoreVideo.h>
#undef Point
#undef Rect
#undef FontVariation
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <stdatomic.h>

#define NSSTRING(s) MSG(id, CLS("NSString"), "stringWithUTF8String:", (const char*)(s))
#define METHOD(c, sel, fn, types) class_addMethod(c, sel_registerName(sel), (IMP)(fn), types)

typedef struct Recording {
    CaptureWish wish;
    LiveSource* to;
    id awake;
    dispatch_queue_t queue;
    id session, output, watcher, device;
    AudioComponentInstance unit;
    AudioBufferList* list;
    f32* pcm;
    _Atomic bool over;
} Recording;

#define DISPLAY_ON (0xffffffull | 1ull << 40)

static char recording_key;

/**
 * Return the NSProcessInfo.
 * @return (id)
 */
static id process_info(void) { return MSG(id, CLS("NSProcessInfo"), "processInfo"); }

/**
 * Let the display sleep again.
 * @param r (Recording*)
 * @return (void)
 */
static void rest(Recording* r) {
    if (r->awake)
        MSG(void, process_info(), "endActivity:", r->awake);
    MSG(void, r->awake, "release");
    r->awake = NULL;
}

/**
 * Load a framework of the system.
 * @param name (const char*)
 * @return (void)
 */
static void load(const char* name) {
    char path[200];
    snprintf(path, sizeof path, "/System/Library/Frameworks/%s.framework/%s", name, name);
    dlopen(path, RTLD_LAZY | RTLD_LOCAL);
}

/**
 * Return the recording that an object of ours is about.
 * @param self (id)
 * @return (Recording*) NULL when it is over
 */
static Recording* recording_of(id self) {
    id v = objc_getAssociatedObject(self, &recording_key);
    return v ? MSG(void*, v, "pointerValue") : NULL;
}

/**
 * Make an object that the system calls for a recording.
 * @param class (id)
 * @param r (Recording*)
 * @return (id) retained
 */
static id watcher_new(id class, Recording* r) {
    id w = MSG(id, MSG(id, class, "alloc"), "init");
    objc_setAssociatedObject(w, &recording_key,
                             MSG(id, CLS("NSValue"), "valueWithPointer:", (const void*)r),
                             OBJC_ASSOCIATION_RETAIN);
    return w;
}

/**
 * MediaFrame.release: give the buffer back to the camera.
 * @param f (MediaFrame*)
 * @return (void)
 */
static void frame_release(MediaFrame* f) {
    surface_free(f->s);
    CVPixelBufferUnlockBaseAddress(f->native, kCVPixelBufferLock_ReadOnly);
    CVPixelBufferRelease(f->native);
    free(f);
}

/**
 * Pass a picture on, without a copy.
 * @param r (Recording*)
 * @param sample (CMSampleBufferRef)
 * @return (void)
 */
static void pass_picture(Recording* r, CMSampleBufferRef sample) {
    static _Atomic u64 serial = 0xd1b54a32d192ed03;
    CVPixelBufferRef b        = CMSampleBufferGetImageBuffer(sample);
    if (!b || r->over || CVPixelBufferGetPixelFormatType(b) != kCVPixelFormatType_32BGRA ||
        CVPixelBufferLockBaseAddress(b, kCVPixelBufferLock_ReadOnly))
        return;
    CVPixelBufferRetain(b);
    MediaFrame* f = xcalloc(1, sizeof *f);
    Surface* s    = xcalloc(1, sizeof *s);
    *s            = (Surface){.px     = CVPixelBufferGetBaseAddress(b),
                              .w      = (int)CVPixelBufferGetWidth(b),
                              .h      = (int)CVPixelBufferGetHeight(b),
                              .stride = (int)(CVPixelBufferGetBytesPerRow(b) / 4),
                              .frozen = true,
                              .sum    = atomic_fetch_add(&serial, 2)};
    *f            = (MediaFrame){.refs    = 1,
                                 .s       = s,
                                 .w       = s->w,
                                 .h       = s->h,
                                 .pts     = now_ms() / 1000,
                                 .native  = b,
                                 .release = frame_release};
    live_picture(r->to, f);
    media_frame_unref(f);
}

/**
 * Pass sound on as it was asked for: 48 kHz, one channel.
 * @param r (Recording*)
 * @param sample (CMSampleBufferRef)
 * @return (void)
 */
static void pass_sound(Recording* r, CMSampleBufferRef sample) {
    CMBlockBufferRef block = CMSampleBufferGetDataBuffer(sample);
    const size_t n         = block ? CMBlockBufferGetDataLength(block) / sizeof(f32) : 0;
    f32* pcm               = n ? xmalloc(n * sizeof(f32)) : NULL;
    if (pcm && !r->over && !CMBlockBufferCopyDataBytes(block, 0, n * sizeof(f32), pcm))
        live_sound(r->to, pcm, (int)n, 1);
    free(pcm);
}

/**
 * AVCaptureVideoDataOutput and AVCaptureAudioDataOutput have something, on the queue.
 * @param self (id)
 * @param cmd (SEL)
 * @param output (id)
 * @param sample (CMSampleBufferRef)
 * @param connection (id)
 * @return (void)
 */
static void on_sample(id self, SEL cmd, id output, CMSampleBufferRef sample, id connection) {
    UNUSED(cmd);
    UNUSED(output);
    UNUSED(connection);
    Recording* r = recording_of(self);
    if (r && r->wish.what == PERM_MICROPHONE)
        pass_sound(r, sample);
    else if (r)
        pass_picture(r, sample);
}

/**
 * Return a dictionary of two entries.
 * @param k (const char* const*)
 * @param v (id const*)
 * @param n (unsigned long)
 * @return (id) autoreleased
 */
static id dictionary(const char* const* k, id const* v, unsigned long n) {
    id keys[8];
    for (unsigned long i = 0; i < n; i++)
        keys[i] = NSSTRING(k[i]);
    return MSG(id, CLS("NSDictionary"), "dictionaryWithObjects:forKeys:count:", (id const*)v,
               (id const*)keys, n);
}

/**
 * Return a number as an object.
 * @param v (int)
 * @return (id)
 */
static id number(int v) { return MSG(id, CLS("NSNumber"), "numberWithInt:", v); }

/**
 * Read the size and the most pictures a second of a format of a camera.
 * @param format (id) AVCaptureDeviceFormat
 * @return (LiveFit)
 */
static LiveFit mode_of(id format) {
    const CMVideoDimensions d = CMVideoFormatDescriptionGetDimensions(
        MSG(CMVideoFormatDescriptionRef, format, "formatDescription"));
    LiveFit mode = {d.width, d.height, 0};
    id ranges    = MSG(id, format, "videoSupportedFrameRateRanges");
    for (unsigned long i = 0; i < MSG(unsigned long, ranges, "count"); i++)
        mode.fps = MAX(mode.fps, MSG(f64, MSG(id, ranges, "objectAtIndex:", i), "maxFrameRate"));
    return mode;
}

/**
 * List the modes of a camera, each size once.
 * @param device (void*) AVCaptureDevice
 * @param out (CaptureDevice*)
 * @return (void)
 */
void mac_modes(void* device, CaptureDevice* out) {
    id formats = MSG(id, (id)device, "formats");
    for (unsigned long i = 0; i < MSG(unsigned long, formats, "count"); i++) {
        const LiveFit mode = mode_of(MSG(id, formats, "objectAtIndex:", i));
        int at             = 0;
        while (at < out->n_modes && (out->modes[at].w != mode.w || out->modes[at].h != mode.h))
            at++;
        if (at == CAPTURE_MODES)
            continue;
        if (at == out->n_modes)
            out->modes[out->n_modes++] = mode;
        out->modes[at].fps = MAX(out->modes[at].fps, mode.fps);
    }
}

/**
 * Set the rate of a camera to what is wished, as near as the range of its format allows. A rate
 * outside of the range would end the process.
 * @param device (id) AVCaptureDevice, locked
 * @param format (id) AVCaptureDeviceFormat
 * @param fps (f64)
 * @return (void)
 */
static void choose_rate(id device, id format, f64 fps) {
    id ranges = MSG(id, format, "videoSupportedFrameRateRanges"), best = NULL;
    for (unsigned long i = 0; i < MSG(unsigned long, ranges, "count"); i++) {
        id range = MSG(id, ranges, "objectAtIndex:", i);
        if (!best || MSG(f64, range, "maxFrameRate") > MSG(f64, best, "maxFrameRate"))
            best = range;
    }
    if (!best)
        return;
    CMTime each;
    if (fps >= MSG(f64, best, "maxFrameRate"))
        each = MSG_BIG(CMTime, best, "minFrameDuration");
    else if (fps <= MSG(f64, best, "minFrameRate"))
        each = MSG_BIG(CMTime, best, "maxFrameDuration");
    else
        each = CMTimeMake(1000000, (int32_t)(fps * 1000000));
    MSG(void, device, "setActiveVideoMinFrameDuration:", each);
    MSG(void, device, "setActiveVideoMaxFrameDuration:", each);
}

/**
 * Put a camera into the mode that covers what is wished, and have its pictures come at that size.
 * The device has to be locked, and on macOS stays so until its session runs.
 * @param r (Recording*)
 * @param wish (const CaptureWish*)
 * @return (void)
 */
static void choose_mode(Recording* r, const CaptureWish* wish) {
    CaptureDevice has = {0};
    mac_modes(r->device, &has);
    const LiveFit need = {wish->w ? wish->w : 640, wish->h ? wish->h : 480,
                          wish->fps > 0 ? wish->fps : 30};
    const int at       = live_mode_pick(has.modes, has.n_modes, &need);
    if (at < 0)
        return;
    id formats = MSG(id, r->device, "formats"), format = NULL;
    for (unsigned long i = 0; !format && i < MSG(unsigned long, formats, "count"); i++) {
        id one             = MSG(id, formats, "objectAtIndex:", i);
        const LiveFit mode = mode_of(one);
        if (mode.w == has.modes[at].w && mode.h == has.modes[at].h && mode.fps >= has.modes[at].fps)
            format = one;
    }
    static const char* const k[] = {"PixelFormatType", "Width", "Height"};
    id v[] = {number(kCVPixelFormatType_32BGRA), number(has.modes[at].w), number(has.modes[at].h)};
    MSG(void, r->device, "setActiveFormat:", format);
    choose_rate(r->device, format, need.fps);
    MSG(void, r->output, "setVideoSettings:", dictionary(k, v, 3));
}

/**
 * Make the session of a camera, or of a microphone as it is; on the queue.
 * @param r (Recording*)
 * @return (bool)
 */
static bool open_device(Recording* r) {
    static Class class;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
      class = objc_allocateClassPair((Class)CLS("NSObject"), "CBRecorder", 0);
      METHOD(class, "captureOutput:didOutputSampleBuffer:fromConnection:", on_sample, "v@:@^v@");
      objc_registerClassPair(class);
    });
    const bool sound = r->wish.what == PERM_MICROPHONE;
    id device = MSG(id, CLS("AVCaptureDevice"), "deviceWithUniqueID:", NSSTRING(r->wish.device));
    id input = device ? MSG(id, CLS("AVCaptureDeviceInput"), "deviceInputWithDevice:error:", device,
                            (id*)NULL)
                      : NULL;
    if (!input)
        return false;
    r->device  = MSG(id, device, "retain");
    r->session = NEW("AVCaptureSession");
    r->output  = NEW(sound ? "AVCaptureAudioDataOutput" : "AVCaptureVideoDataOutput");
    r->watcher = watcher_new((id)class, r);
    if (sound) {
        static const char* const k[] = {"AVFormatIDKey",
                                        "AVSampleRateKey",
                                        "AVNumberOfChannelsKey",
                                        "AVLinearPCMBitDepthKey",
                                        "AVLinearPCMIsFloatKey",
                                        "AVLinearPCMIsBigEndianKey",
                                        "AVLinearPCMIsNonInterleaved"};
        id v[]                       = {number(kAudioFormatLinearPCM),
                                        number(LIVE_RATE),
                                        number(1),
                                        number(32),
                                        number(1),
                                        number(0),
                                        number(0)};
        MSG(void, r->output, "setAudioSettings:", dictionary(k, v, 7));
    } else {
        MSG(void, r->output, "setAlwaysDiscardsLateVideoFrames:", (BOOL)YES);
    }
    MSG(void, r->output, "setSampleBufferDelegate:queue:", r->watcher, r->queue);
    if (!MSG(BOOL, r->session, "canAddInput:", input) ||
        !MSG(BOOL, r->session, "canAddOutput:", r->output))
        return false;
    MSG(void, r->session, "addInput:", input);
    MSG(void, r->session, "addOutput:", r->output);
    const bool locked = !sound && MSG(BOOL, device, "lockForConfiguration:", (id*)NULL);
    if (!sound && !locked)
        return false;
    if (locked)
        choose_mode(r, &r->wish);
    MSG(void, r->session, "startRunning");
    if (locked)
        MSG(void, device, "unlockForConfiguration");
    return MSG(BOOL, r->session, "isRunning");
}

enum { MAX_FRAMES = 8192 };

/**
 * The voice processing has sound (AURenderCallback).
 * @param ud (void*) Recording
 * @param flags (AudioUnitRenderActionFlags*)
 * @param at (const AudioTimeStamp*)
 * @param bus (UInt32)
 * @param n (UInt32)
 * @param io (AudioBufferList*)
 * @return (OSStatus)
 */
static OSStatus on_voice(void* ud, AudioUnitRenderActionFlags* flags, const AudioTimeStamp* at,
                         UInt32 bus, UInt32 n, AudioBufferList* io) {
    UNUSED(io);
    Recording* r         = ud;
    AudioBufferList list = {1, {{1, n * (UInt32)sizeof(f32), r->pcm}}};
    if (n > MAX_FRAMES || r->over)
        return noErr;
    const OSStatus err = AudioUnitRender(r->unit, flags, at, bus, n, &list);
    if (!err)
        live_sound(r->to, r->pcm, (int)n, 1);
    return err;
}

/**
 * The voice processing wants something to play: nothing (AURenderCallback).
 * @param ud (void*)
 * @param flags (AudioUnitRenderActionFlags*)
 * @param at (const AudioTimeStamp*)
 * @param bus (UInt32)
 * @param n (UInt32)
 * @param io (AudioBufferList*)
 * @return (OSStatus)
 */
static OSStatus on_silence(void* ud, AudioUnitRenderActionFlags* flags, const AudioTimeStamp* at,
                           UInt32 bus, UInt32 n, AudioBufferList* io) {
    UNUSED(ud);
    UNUSED(at);
    UNUSED(bus);
    UNUSED(n);
    for (UInt32 i = 0; io && i < io->mNumberBuffers; i++)
        memset(io->mBuffers[i].mData, 0, io->mBuffers[i].mDataByteSize);
    *flags |= kAudioUnitRenderAction_OutputIsSilence;
    return noErr;
}

/**
 * Return the number that Core Audio has for a device.
 * @param name (const char*)
 * @return (AudioDeviceID) 0 when it is gone
 */
static AudioDeviceID device_number(const char* name) {
    AudioDeviceID found = 0;
    UInt32 size         = sizeof found;
    CFStringRef uid     = CFStringCreateWithCString(NULL, name, kCFStringEncodingUTF8);
    const AudioObjectPropertyAddress ask = {kAudioHardwarePropertyTranslateUIDToDevice,
                                            kAudioObjectPropertyScopeGlobal,
                                            kAudioObjectPropertyElementMain};
    if (!uid ||
        AudioObjectGetPropertyData(kAudioObjectSystemObject, &ask, sizeof uid, &uid, &size, &found))
        found = 0;
    if (uid)
        CFRelease(uid);
    return found;
}

/**
 * Open a microphone through the voice processing of the system; on the queue.
 * @param r (Recording*)
 * @return (bool) false: it has to be taken as it is
 */
static bool open_voice(Recording* r) {
    const AudioComponentDescription want  = {kAudioUnitType_Output,
                                             kAudioUnitSubType_VoiceProcessingIO,
                                             kAudioUnitManufacturer_Apple, 0, 0};
    const AudioStreamBasicDescription pcm = {.mSampleRate = LIVE_RATE,
                                             .mFormatID   = kAudioFormatLinearPCM,
                                             .mFormatFlags =
                                                 kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked,
                                             .mBytesPerPacket   = sizeof(f32),
                                             .mFramesPerPacket  = 1,
                                             .mBytesPerFrame    = sizeof(f32),
                                             .mChannelsPerFrame = 1,
                                             .mBitsPerChannel   = 32};
    const AURenderCallbackStruct heard = {on_voice, r}, played = {on_silence, r};
    const AUVoiceIOOtherAudioDuckingConfiguration loud = {false,
                                                          kAUVoiceIOOtherAudioDuckingLevelMin};
    const AudioDeviceID device                         = device_number(r->wish.device);
    AudioComponent c                                   = AudioComponentFindNext(NULL, &want);
    if (!device || !c || AudioComponentInstanceNew(c, &r->unit))
        return false;
    r->pcm = xcalloc(MAX_FRAMES, sizeof *r->pcm);
    AudioUnitSetProperty(r->unit, kAUVoiceIOProperty_OtherAudioDuckingConfiguration,
                         kAudioUnitScope_Global, 0, &loud, sizeof loud);
    if (AudioUnitSetProperty(r->unit, kAudioOutputUnitProperty_CurrentDevice,
                             kAudioUnitScope_Global, 1, &device, sizeof device) ||
        AudioUnitSetProperty(r->unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 1,
                             &pcm, sizeof pcm) ||
        AudioUnitSetProperty(r->unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0,
                             &pcm, sizeof pcm) ||
        AudioUnitSetProperty(r->unit, kAudioOutputUnitProperty_SetInputCallback,
                             kAudioUnitScope_Global, 1, &heard, sizeof heard) ||
        AudioUnitSetProperty(r->unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input,
                             0, &played, sizeof played) ||
        AudioUnitInitialize(r->unit) || AudioOutputUnitStart(r->unit)) {
        AudioComponentInstanceDispose(r->unit);
        r->unit = NULL;
        return false;
    }
    return true;
}

static Recording* picking;

/**
 * SCStreamOutput: a picture, on the queue.
 * @param self (id)
 * @param cmd (SEL)
 * @param stream (id)
 * @param sample (CMSampleBufferRef)
 * @param type (long) 0: of the screen
 * @return (void)
 */
static void on_screen(id self, SEL cmd, id stream, CMSampleBufferRef sample, long type) {
    UNUSED(cmd);
    UNUSED(stream);
    Recording* r = recording_of(self);
    if (r && type == 0)
        pass_picture(r, sample);
}

/**
 * SCStreamDelegate: it is over, because the user stopped it from the menu bar or the window closed.
 * @param self (id)
 * @param cmd (SEL)
 * @param stream (id)
 * @param error (id)
 * @return (void)
 */
static void on_screen_over(id self, SEL cmd, id stream, id error) {
    UNUSED(cmd);
    UNUSED(stream);
    UNUSED(error);
    Recording* r = recording_of(self);
    if (r && !r->over)
        live_over(r->to);
}

/**
 * Begin to record what the user picked; on the queue.
 * @param r (Recording*)
 * @param filter (id) SCContentFilter
 * @return (void)
 */
static void open_screen(Recording* r, id filter) {
    const CGRect box = MSG_RECT(filter, "contentRect");
    const f32 dpr    = MSG(f32, filter, "pointPixelScale");
    f64 w = box.size.width * (f64)dpr, h = box.size.height * (f64)dpr;
    const f64 k = MIN(MIN(1, (r->wish.w ? r->wish.w : 1920) / MAX(w, 1)),
                      (r->wish.h ? r->wish.h : 1200) / MAX(h, 1));
    id how      = NEW("SCStreamConfiguration");
    MSG(void, how, "setWidth:", (size_t)MAX((long)(w * k) & ~1L, 16));
    MSG(void, how, "setHeight:", (size_t)MAX((long)(h * k) & ~1L, 16));
    MSG(void, how, "setPixelFormat:", (OSType)kCVPixelFormatType_32BGRA);
    MSG(void, how, "setMinimumFrameInterval:",
        CMTimeMake(1, r->wish.fps > 0 ? (int)CLAMP(r->wish.fps, 1, 60) : 30));
    MSG(void, how, "setQueueDepth:", (long)6);
    r->session = MSG(id, MSG(id, CLS("SCStream"), "alloc"),
                     "initWithFilter:configuration:delegate:", filter, how, r->watcher);
    MSG(void, how, "release");
    if (!r->session || !MSG(BOOL, r->session, "addStreamOutput:type:sampleHandlerQueue:error:",
                            r->watcher, (long)0, r->queue, (id*)NULL)) {
        live_over(r->to);
        return;
    }
    LiveSource* to    = live_ref(r->to);
    void (^begun)(id) = ^(id error) {
      if (error)
          live_over(to);
      live_unref(to);
    };
    MSG(void, r->session, "startCaptureWithCompletionHandler:", begun);
}

/**
 * Close the picker.
 * @param self (id) the observer
 * @return (Recording*) what it was open for, or NULL
 */
static Recording* picked(id self) {
    Recording* r = picking;
    id picker    = MSG(id, CLS("SCContentSharingPicker"), "sharedPicker");
    MSG(void, picker, "removeObserver:", self);
    MSG(void, picker, "setActive:", (BOOL)NO);
    picking = NULL;
    return r;
}

/**
 * SCContentSharingPickerObserver: the user picked something. From any thread.
 * @param self (id)
 * @param cmd (SEL)
 * @param picker (id)
 * @param filter (id)
 * @param stream (id)
 * @return (void)
 */
static void on_picked(id self, SEL cmd, id picker, id filter, id stream) {
    UNUSED(cmd);
    UNUSED(picker);
    UNUSED(stream);
    MSG(id, filter, "retain");
    dispatch_async(dispatch_get_main_queue(), ^{
      Recording* r = picked(self);
      if (r)
          dispatch_async(r->queue, ^{
            open_screen(r, filter);
            MSG(void, filter, "release");
          });
      else
          MSG(void, filter, "release");
    });
}

/**
 * SCContentSharingPickerObserver: the user closed the picker.
 * @param self (id)
 * @param cmd (SEL)
 * @param picker (id)
 * @param stream (id)
 * @return (void)
 */
static void on_not_picked(id self, SEL cmd, id picker, id stream) {
    UNUSED(cmd);
    UNUSED(picker);
    UNUSED(stream);
    dispatch_async(dispatch_get_main_queue(), ^{
      Recording* r = picked(self);
      if (r)
          live_over(r->to);
    });
}

/**
 * SCContentSharingPickerObserver: the picker did not open.
 * @param self (id)
 * @param cmd (SEL)
 * @param error (id)
 * @return (void)
 */
static void on_no_picker(id self, SEL cmd, id error) { on_not_picked(self, cmd, NULL, error); }

/**
 * Open the picker of macOS for screens, windows and applications; on the main thread.
 * @param r (Recording*)
 * @return (bool)
 */
static bool pick_screen(Recording* r) {
    static id class, observer;
    load("ScreenCaptureKit");
    if (!CLS("SCContentSharingPicker") || picking)
        return false;
    if (!class) {
        Class c = objc_allocateClassPair((Class)CLS("NSObject"), "CBScreen", 0);
        METHOD(c, "stream:didOutputSampleBuffer:ofType:", on_screen, "v@:@^vq");
        METHOD(c, "stream:didStopWithError:", on_screen_over, "v@:@@");
        METHOD(c, "contentSharingPicker:didUpdateWithFilter:forStream:", on_picked, "v@:@@@");
        METHOD(c, "contentSharingPicker:didCancelForStream:", on_not_picked, "v@:@@");
        METHOD(c, "contentSharingPickerStartDidFailWithError:", on_no_picker, "v@:@");
        class_addProtocol(c, objc_getProtocol("SCContentSharingPickerObserver"));
        class_addProtocol(c, objc_getProtocol("SCStreamOutput"));
        class_addProtocol(c, objc_getProtocol("SCStreamDelegate"));
        objc_registerClassPair(c);
        class    = (id)c;
        observer = NEW("CBScreen");
    }
    r->watcher = watcher_new(class, r);
    picking    = r;
    id picker  = MSG(id, CLS("SCContentSharingPicker"), "sharedPicker");
    id how     = MSG(id, NEW("SCContentSharingPickerConfiguration"), "autorelease");
    MSG(void, how, "setAllowedPickerModes:", 1UL | 1UL << 2 | 1UL << 4);
    MSG(void, picker, "setDefaultConfiguration:", how);
    MSG(void, picker, "addObserver:", observer);
    MSG(void, picker, "setActive:", (BOOL)YES);
    MSG(void, picker, "present");
    return true;
}

/**
 * Services.record.
 * @param wish (const CaptureWish*)
 * @param to (LiveSource*)
 * @return (void*) Recording, or NULL
 */
void* mac_record(const CaptureWish* wish, LiveSource* to) {
    Recording* r = xcalloc(1, sizeof *r);
    r->wish      = *wish;
    r->to        = live_ref(to);
    r->queue     = dispatch_queue_create("recording", NULL);
    if (wish->what != PERM_MICROPHONE)
        r->awake = MSG(id,
                       MSG(id, process_info(), "beginActivityWithOptions:reason:", DISPLAY_ON,
                           NSSTRING("A page records")),
                       "retain");
    if (wish->what == PERM_SCREEN) {
        if (pick_screen(r))
            return r;
        dispatch_release(r->queue);
        live_unref(r->to);
        rest(r);
        free(r);
        return NULL;
    }
    load("AVFoundation");
    dispatch_async(r->queue, ^{
      void* pool    = objc_autoreleasePoolPush();
      const bool ok = r->over ||
                      (r->wish.what == PERM_MICROPHONE && !r->wish.raw && open_voice(r)) ||
                      open_device(r);
      if (!ok)
          live_over(r->to);
      objc_autoreleasePoolPop(pool);
    });
    return r;
}

/**
 * Services.resize.
 * @param recording (void*)
 * @param wish (const CaptureWish*)
 * @return (void)
 */
void mac_resize(void* recording, const CaptureWish* wish) {
    Recording* r           = recording;
    const CaptureWish more = *wish;
    if (r->wish.what != PERM_CAMERA)
        return;
    dispatch_async(r->queue, ^{
      void* pool = objc_autoreleasePoolPush();
      if (r->session && MSG(BOOL, r->device, "lockForConfiguration:", (id*)NULL)) {
          choose_mode(r, &more);
          MSG(void, r->device, "unlockForConfiguration");
      }
      objc_autoreleasePoolPop(pool);
    });
}

/**
 * Services.stop: no picture or sound comes any more; the device itself is closed a moment later.
 * @param recording (void*)
 * @return (void)
 */
void mac_stop(void* recording) {
    Recording* r    = recording;
    const bool film = r->wish.what == PERM_SCREEN;
    r->over         = true;
    rest(r);
    void (^end)(void) = ^{
      void* pool = objc_autoreleasePoolPush();
      if (r->unit) {
          AudioOutputUnitStop(r->unit);
          AudioUnitUninitialize(r->unit);
          AudioComponentInstanceDispose(r->unit);
      }
      if (r->session && film) {
          void (^done)(id) = ^(id error) {
            UNUSED(error);
          };
          MSG(void, r->session, "stopCaptureWithCompletionHandler:", done);
      } else if (r->session) {
          MSG(void, r->output, "setSampleBufferDelegate:queue:", (id)NULL, (dispatch_queue_t)NULL);
          MSG(void, r->session, "stopRunning");
      }
      if (r->watcher)
          objc_setAssociatedObject(r->watcher, &recording_key, NULL, OBJC_ASSOCIATION_RETAIN);
      MSG(void, r->session, "release");
      MSG(void, r->output, "release");
      MSG(void, r->device, "release");
      MSG(void, r->watcher, "release");
      live_unref(r->to);
      free(r->pcm);
      dispatch_release(r->queue);
      dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), dispatch_get_main_queue(), ^{
        free(r);
      });
      objc_autoreleasePoolPop(pool);
    };
    if (film)
        dispatch_async(dispatch_get_main_queue(), ^{
          if (picking == r)
              picking = NULL;
          dispatch_async(r->queue, end);
        });
    else
        dispatch_async(r->queue, end);
}

/**
 * Count what this macOS lacks of the classes and methods used above.
 * @return (int)
 */
int mac_record_missing(void) {
    static const struct {
        const char *class, *method;
        bool own;
    } all[] = {{"AVCaptureDevice", "deviceWithUniqueID:", true},
               {"AVCaptureDeviceInput", "deviceInputWithDevice:error:", true},
               {"AVCaptureDevice", "lockForConfiguration:", false},
               {"AVCaptureDevice", "setActiveFormat:", false},
               {"AVCaptureDevice", "setActiveVideoMinFrameDuration:", false},
               {"AVCaptureDevice", "setActiveVideoMaxFrameDuration:", false},
               {"AVCaptureVideoDataOutput", "setSampleBufferDelegate:queue:", false},
               {"AVCaptureAudioDataOutput", "setAudioSettings:", false},
               {"SCContentSharingPicker", "sharedPicker", true},
               {"SCContentSharingPicker", "present", false},
               {"SCContentSharingPicker", "setDefaultConfiguration:", false},
               {"SCContentSharingPickerConfiguration", "setAllowedPickerModes:", false},
               {"SCContentFilter", "contentRect", false},
               {"SCContentFilter", "pointPixelScale", false},
               {"SCStreamConfiguration", "setMinimumFrameInterval:", false},
               {"SCStreamConfiguration", "setPixelFormat:", false},
               {"SCStream", "initWithFilter:configuration:delegate:", false},
               {"SCStream", "addStreamOutput:type:sampleHandlerQueue:error:", false},
               {"SCStream", "startCaptureWithCompletionHandler:", false}};

    int missing = 0;
    load("AVFoundation");
    load("ScreenCaptureKit");
    for (size_t i = 0; i < ARRAY_LEN(all); i++) {
        Class c        = (Class)CLS(all[i].class);
        const SEL name = sel_registerName(all[i].method);
        const bool has = c && (all[i].own ? class_getClassMethod(c, name) != NULL
                                          : class_getInstanceMethod(c, name) != NULL);
        if (!has)
            LOGE("record", "no %s %s", all[i].class, all[i].method);
        missing += !has;
    }
    return missing;
}
