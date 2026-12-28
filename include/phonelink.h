#ifndef PHONELINK_H
#define PHONELINK_H
#include "base.h"

enum {
    PHONE_PROTOCOL = 8,
    PHONE_UDP      = 1716,
    PHONE_TCP_LAST = 1764,
    PHONE_ID_LEAST = 32,
    PHONE_ID_MOST  = 38,
    PHONE_NAME     = 32 * 4,
    PHONE_KEY      = 8,
    PHONE_PROOF_N  = 32,
    PHONE_CERT     = 4096,
    PHONE_PUBLIC   = 1024,
    PHONE_URL      = 8192,
    PHONE_TEXT     = 64 << 10,
    PHONE_HOST     = 256,
    PHONE_CODE     = 12,
    PHONE_BYTES    = 32 << 10,
    PHONE_DATAGRAM = 8192,
    PHONE_CONNS    = 8
};

typedef enum PhoneGift {
    GIFT_PAGE,
    GIFT_TEXT,
    GIFT_CLIP,
    GIFT_NOTE,
    GIFT_FILE,
    GIFT_LARGE,
    GIFT__N
} PhoneGift;

typedef enum PhoneStep {
    STEP_NONE,
    STEP_COMMIT,
    STEP_ANSWER,
    STEP_REVEAL,
    STEP_YES,
    STEP__N
} PhoneStep;

typedef enum PhoneWhat {
    PHONE_BEGIN,
    PHONE_HEAR,
    PHONE_OPEN,
    PHONE_GO,
    PHONE_TRUST,
    PHONE_IN,
    PHONE_ASK,
    PHONE_PROVE,
    PHONE_SEND,
    PHONE_CLOSE,
    PHONE_FOUND,
    PHONE_HELLO,
    PHONE_UP,
    PHONE_OUT,
    PHONE_ASKED,
    PHONE_PROOF,
    PHONE_GOT,
    PHONE_OVER,
    PHONE__N
} PhoneWhat;

#define PHONE_NEWS PHONE_FOUND

typedef struct PhoneMsg {
    u32 what, conn;
    u32 n, port;
    u64 time;
    bool on;
    Str id, name, key, cert, open;
    Str text, link, code, host, frame;
    Str data;
} PhoneMsg;

typedef struct PhoneTalk PhoneTalk;

PhoneTalk* phone_talk_new(void (*tell)(void* ud, const PhoneMsg* m), void* ud);
void phone_talk_do(PhoneTalk* t, const PhoneMsg* m);
void phone_talk_free(PhoneTalk* t);
void phone_talk_ready(void);

bool phone_own_new(Buf* id, Buf* key, Buf* cert);
bool phone_open_half(Str cert, Buf* out);
void phone_compare(Str open, Str other, u64 time, char out[PHONE_KEY + 1]);
void phone_announce(Str id, Str name, u16 port, Buf* out);

typedef enum { PROOF_NONE, PROOF_BEGUN, PROOF_ANSWERED, PROOF_SHOWN } PhoneProofAt;

typedef struct PhoneProof {
    PhoneProofAt at;
    bool crossed;
    u8 mine[PHONE_PROOF_N], peer[PHONE_PROOF_N];
    u8 nonce[PHONE_PROOF_N], commit[PHONE_PROOF_N];
    char key[PHONE_KEY + 1];
} PhoneProof;

void phone_proof_new(PhoneProof* p, Str cert, Str peer);
bool phone_proof_begin(PhoneProof* p, u8 out[PHONE_PROOF_N]);
bool phone_proof_take(PhoneProof* p, PhoneStep step, Str data, PhoneStep* reply,
                      u8 out[PHONE_PROOF_N]);
void phone_proof_end(PhoneProof* p);

bool phone_id_ok(Str id);
void phone_name_clean(Str name, Buf* out);

typedef enum PhoneKind {
    PACKET_OTHER,
    PACKET_IDENTITY,
    PACKET_PAIR,
    PACKET_STEP,
    PACKET_GIFT
} PhoneKind;

typedef struct PhonePacket {
    PhoneKind kind;
    Str id, name, target;
    int version, target_version;
    int port;
    bool ours;
    bool pair;
    u64 time;
    PhoneStep step;
    u8 proof[PHONE_PROOF_N];
    PhoneGift gift;
    Str text, link, code, host, frame, from;
} PhonePacket;

bool phone_packet_read(Arena* a, Str line, bool open, PhonePacket* out);

typedef struct PhoneIdentity {
    Str id, name;
    u16 port;
    Str target;
    bool whole;
} PhoneIdentity;

void phone_put_identity(Buf* out, const PhoneIdentity* who);
void phone_put_pair(Buf* out, bool on, u64 time);
void phone_put_step(Buf* out, PhoneStep step, Str data);
void phone_put_page(Buf* out, Str url);
#endif
