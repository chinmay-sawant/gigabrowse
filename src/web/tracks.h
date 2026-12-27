#ifndef WEB_TRACKS_H
#define WEB_TRACKS_H
#include "livemedia.h"
#include "permissions.h"

typedef struct TrackLink {
    int refs;
    WebInbox* in;
    struct Track* t;
    bool told;
    bool withdrawn;
} TrackLink;

typedef struct Track {
    WebTarget t;
    u8 what;
    bool video, enabled, ended, muted, live;
    char id[40], device[80], label[80];
    CaptureWish wish;
    LiveSource* src;
    TrackLink* link;
    u32 ear;
    struct AudioPipe* pipe;
    u32 pipe_ear;
    JSValue constraints;
    JSValue opening;
} Track;

typedef struct Stream {
    WebTarget t;
    char id[40];
    JSValue tracks;
} Stream;

void web_track_unpipe(Track* t);
void web_media_id(char out[40]);
Track* web_track_new(Web* w, bool video, LiveSource* from);
Track* web_track_of(Web* w, WebIfaceId id, size_t size, bool video, LiveSource* from);
void web_track_trace(JSTracer* t, void* p);
void web_track_done(JSRuntime* rt, void* p);
void web_track_end(Web* w, Track* t);
void web_track_mute(Web* w, Track* t, bool on);
void web_track_opened(Web* w, Track* t);
void web_track_lost(Web* w, Track* t);
Stream* web_stream_new(Web* w);
void web_stream_add(Web* w, Stream* s, Track* t);
void web_stream_remove(Web* w, Stream* s, const Track* t);
Track* web_stream_track(Web* w, const Stream* s, u32 i);
bool web_records(const Web* w);
void web_tell_capture(Web* w);
void web_site_device(Web* w, const char* device, char out[40]);
JSValue web_track_settings(Web* w, const Track* t);
JSValue web_track_abilities(Web* w, const Track* t);
JSValue web_track_constrain(WCall* w, Track* t);
#endif
