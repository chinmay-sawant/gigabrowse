#include "liar.h"
#include "phonelink.h"
#include "../fake_phone.h"
#include "../test.h"
#include <fcntl.h>
#include <signal.h>
#include <sys/socket.h>

static PhoneBox* box;
static int ours = -1;
static int ups, gifts, words;
static bool alive;
static Buf last;

/**
 * Take the news of the child.
 * @param ud (void*)
 * @param m (const PhoneMsg*)
 * @return (void)
 */
static void tell(void* ud, const PhoneMsg* m) {
    words++;
    if (m->what == PHONE_OUT && ours >= 0)
        os_send(ours, m->data.p, m->data.n);
    else if (m->what == PHONE_HELLO)
        phonebox_do(box, &(PhoneMsg){.what = PHONE_GO, .conn = m->conn});
    else if (m->what == PHONE_UP) {
        ups++;
        phonebox_do(box, &(PhoneMsg){.what = PHONE_TRUST, .conn = m->conn, .on = true});
    } else if (m->what == PHONE_GOT) {
        gifts++;
        last.n = 0;
        buf_puts(&last, m->n == GIFT_NOTE ? m->code : m->text);
    }
}

/**
 * Bring bytes to the child and news back.
 * @return (void)
 */
static void turn(void) {
    char b[4096];
    const ptrdiff_t n = ours < 0 ? 0 : os_recv(ours, b, sizeof b);
    if (n > 0)
        phonebox_do(box, &(PhoneMsg){.what = PHONE_IN, .conn = 1, .data = str_n(b, (size_t)n)});
    alive = phonebox_look(box);
    if (n <= 0)
        os_sleep(1);
}

/**
 * Open a child that knows who this computer is.
 * @param id (Str)
 * @param key (Str)
 * @param cert (Str)
 * @return (bool)
 */
static bool open_box(Str id, Str key, Str cert) {
    box = phonebox_open(tell, NULL);
    if (box)
        phonebox_do(
            box, &(PhoneMsg){
                     .what = PHONE_BEGIN, .id = id, .name = S("Desk"), .key = key, .cert = cert});
    return box != NULL;
}

/**
 * Let a phone connect and send.
 * @param f (FakePhone*)
 * @param id (const char*) of this computer
 * @return (void)
 */
static void phone_sends(FakePhone* f, const char* id) {
    int s[2];
    const int was = gifts, were = ups;
    CHECK(!socketpair(AF_UNIX, SOCK_STREAM, 0, s));
    fcntl(s[0], F_SETFL, O_NONBLOCK);
    fcntl(s[1], F_SETFL, O_NONBLOCK);
    ours = s[0];
    phonebox_do(box, &(PhoneMsg){.what = PHONE_OPEN, .conn = 1});
    CHECK(fake_dialled(f, s[1], id));
    CHECK(fake_send(f, "share.request", "{\"url\":\"https://a.example/\"}"));
    CHECK(fake_send(f, "notification", "{\"title\":\"Bank\",\"text\":\"Your code is 482913\"}"));
    for (const f64 end = now_ms() + 5000; gifts < was + 2 && now_ms() < end;)
        turn();
    CHECK(alive && ups == were + 1 && gifts == was + 2);
    CHECK_STR(buf_str(&last), S("482913"));
    phonebox_do(box, &(PhoneMsg){.what = PHONE_CLOSE, .conn = 1});
    os_sock_close(ours);
    ours = -1;
    for (int i = 0; i < 20; i++)
        turn();
}

typedef struct Browser Browser;

typedef struct End {
    Browser* of;
    struct End* other;
    PhoneProof proof;
    bool up, ours, shown, yes, wrong;
} End;

struct Browser {
    PhoneBox* box;
    Buf id, key, cert;
    End ends[2];
};

/**
 * Send a step over an end.
 * @param e (End*)
 * @param step (PhoneStep)
 * @param data (const u8*)
 * @return (void)
 */
static void end_says(End* e, PhoneStep step, const u8* data) {
    phonebox_do(e->of->box, &(PhoneMsg){.what = PHONE_PROVE,
                                        .conn = (u32)(e - e->of->ends) + 1,
                                        .n    = step,
                                        .data = str_n((const char*)data, data ? 32 : 0)});
}

/**
 * Take the news of a child, as phones.c does.
 * @param ud (void*) Browser*
 * @param m (const PhoneMsg*)
 * @return (void)
 */
static void end_news(void* ud, const PhoneMsg* m) {
    Browser* b = ud;
    if (m->conn < 1 || m->conn > 2)
        return;
    End* e = &b->ends[m->conn - 1];
    if (m->what == PHONE_OUT && e->other)
        phonebox_do(e->other->of->box, &(PhoneMsg){.what = PHONE_IN,
                                                   .conn = (u32)(e->other - e->other->of->ends) + 1,
                                                   .data = m->data});
    else if (m->what == PHONE_HELLO)
        phonebox_do(b->box, &(PhoneMsg){.what = PHONE_GO, .conn = m->conn});
    else if (m->what == PHONE_UP) {
        e->up   = true;
        e->ours = m->n;
        phone_proof_new(&e->proof, buf_str(&b->cert), m->cert);
        phonebox_do(b->box, &(PhoneMsg){.what = PHONE_TRUST, .conn = m->conn});
    } else if (m->what == PHONE_PROOF) {
        u8 out[PHONE_PROOF_N];
        PhoneStep reply;
        if (!phone_proof_take(&e->proof, (PhoneStep)m->n, m->data, &reply, out))
            e->wrong = true;
        else if (reply)
            end_says(e, reply, out);
        e->shown = e->proof.at == PROOF_SHOWN;
        e->yes |= !e->wrong && m->n == STEP_YES;
    }
}

/**
 * Start a browser with a new certificate.
 * @param b (Browser*)
 * @return (void)
 */
static void browser_new(Browser* b) {
    *b = (Browser){.ends = {{.of = b}, {.of = b}}};
    CHECK(phone_own_new(&b->id, &b->key, &b->cert));
    CHECK((b->box = phonebox_open(end_news, b)) != NULL);
    phonebox_do(b->box, &(PhoneMsg){.what = PHONE_BEGIN,
                                    .id   = buf_str(&b->id),
                                    .name = S("Desk"),
                                    .key  = buf_str(&b->key),
                                    .cert = buf_str(&b->cert)});
}

/**
 * Let all browsers run until something is so.
 * @param all (Browser*) three
 * @param is (const bool*)
 * @return (bool)
 */
static bool all_run(Browser* all, const bool* is) {
    for (const f64 end = now_ms() + 5000; !*is && now_ms() < end; os_sleep(1))
        for (int i = 0; i < 3; i++)
            CHECK(phonebox_look(all[i].box));
    return *is;
}

/**
 * Connect two ends, and wait until both sides have proven who they are.
 * @param all (Browser*)
 * @param from (End*) dials
 * @param to (End*)
 * @return (void)
 */
static void end_dials(Browser* all, End* from, End* to) {
    from->other = to;
    to->other   = from;
    phonebox_do(to->of->box, &(PhoneMsg){.what = PHONE_OPEN, .conn = (u32)(to - to->of->ends) + 1});
    phonebox_do(from->of->box, &(PhoneMsg){.what = PHONE_OPEN,
                                           .conn = (u32)(from - from->of->ends) + 1,
                                           .on   = true,
                                           .id   = buf_str(&to->of->id)});
    CHECK(all_run(all, &from->up) && all_run(all, &to->up) && from->ours && to->ours);
}

/**
 * Pair over a connection, up to the yes of both.
 * @param all (Browser*)
 * @param from (End*) begins
 * @param to (End*)
 * @return (void)
 */
static void end_pairs(Browser* all, End* from, End* to) {
    u8 commit[PHONE_PROOF_N];
    CHECK(phone_proof_begin(&from->proof, commit));
    end_says(from, STEP_COMMIT, commit);
    CHECK(all_run(all, &from->shown) && all_run(all, &to->shown));
    CHECK_STR(str_c(from->proof.key), str_c(to->proof.key));
    end_says(from, STEP_YES, NULL);
    end_says(to, STEP_YES, NULL);
    CHECK(all_run(all, &from->yes) && all_run(all, &to->yes) && !from->wrong && !to->wrong);
}

/**
 * Two browsers pair, whichever has dialled, and one between two others is seen by what they show.
 * @return (void)
 */
static void two_browsers(void) {
    Browser b[3];
    for (int i = 0; i < 3; i++)
        browser_new(&b[i]);
    end_dials(b, &b[0].ends[0], &b[1].ends[0]);
    end_pairs(b, &b[1].ends[0], &b[0].ends[0]);
    end_dials(b, &b[0].ends[1], &b[2].ends[0]);
    end_dials(b, &b[2].ends[1], &b[1].ends[1]);
    end_pairs(b, &b[0].ends[1], &b[2].ends[0]);
    end_pairs(b, &b[2].ends[1], &b[1].ends[1]);
    CHECK(strcmp(b[0].ends[1].proof.key, b[1].ends[1].proof.key) != 0);
    for (int i = 0; i < 3; i++) {
        phonebox_close(b[i].box);
        buf_free(&b[i].id);
        buf_free(&b[i].key);
        buf_free(&b[i].cert);
    }
}

/**
 * Return a text for a child that lies.
 * @param name (const char*)
 * @return (Str)
 */
static Str words_of(const char* name) {
    if (!strcmp(name, "id"))
        return liar_rnd(50) ? S("aaaaaaaabbbbccccddddeeeeeeeeeeee") : S("../x");
    return liar_rnd(50) ? S("482913") : S("a b");
}

/**
 * Be the child, or test.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    const SbWork works[] = {{SB_PHONE, &phones_protocol,
                             is_liar(argv[0]) ? lying_child : phones_run, phone_talk_ready}};
    Buf id = {0}, key = {0}, cert = {0};
    FakePhone phone[2];
    liar_protocol = &phones_protocol;
    liar_text     = words_of;
    if (argc == 2 && !strncmp(argv[1], "--sandbox", 9))
        return sandbox_child_main(argc, argv, works, ARRAY_LEN(works));
    signal(SIGPIPE, SIG_IGN);
    CHECK(phone_own_new(&id, &key, &cert));
    fake_new(&phone[0], "aaaaaaaabbbbccccddddeeeeeeeeeeee", "Pixel", true, turn);
    fake_new(&phone[1], "bbbbbbbbbbbbccccddddeeeeeeeeeeee", "iPhone", false, turn);
    CHECK(use_own_copy(argv[0]));
    CHECK(phones_install());
    CHECK(open_box(buf_str(&id), buf_str(&key), buf_str(&cert)));
    buf_putc(&id, 0);
    phone_sends(&phone[0], id.p);
    phone_sends(&phone[1], id.p);
    phonebox_close(box);
    two_browsers();
    CHECK(use_liars(argv[0]));
    for (int i = 0; i < 6; i++) {
        words = 0;
        CHECK(open_box(S("x"), S("y"), S("z")));
        for (const f64 end = now_ms() + 3000; alive && now_ms() < end;)
            turn();
        printf("  a liar was believed %d times\n", words);
        phonebox_close(box);
        alive = true;
    }
    fake_free(&phone[0]);
    fake_free(&phone[1]);
    buf_free(&id);
    buf_free(&key);
    buf_free(&cert);
    buf_free(&last);
    TEST_DONE();
}
