/* agents.h - programs on this computer that work with the user's pages: AI agents, by the Model
 * Context Protocol. Off until the user turns it on at about:agents. An agent sees and does in a
 * space what the user has allowed on a card, until it leaves, he stops it or the browser quits. It
 * never hears of private windows, other spaces, pages of the browser itself, passwords or cards.
 * What a page says is only ever passed on as data: rights come from the card and nowhere else.
 * agents_door.c has the connections, agents.c who may do what, agents_talk.c the protocol,
 * agents_tools.c what can be asked for, agents_ui.c the card and the sign, pages_agents.c the page
 * about:agents. */
#ifndef SHELL_AGENTS_H
#define SHELL_AGENTS_H
#include "import.h"
#include "shell.h"

/* ---- agents_door.c: connections from this computer that know the token ---- */
#define DOOR_FILE "agents-door" /* in the profile: the port and the token, for this user alone */
#define DOOR_MOST 4             /* connections at once */
#define DOOR_LINE (256 << 10)   /* bytes of one message to us */

typedef enum { DOOR_CAME, DOOR_LINE_IN, DOOR_GONE } DoorWhat;

typedef struct DoorNews {
    u32 who; /* the number of a connection, never used again */
    u8 what; /* DoorWhat */
    Buf line;
} DoorNews;

bool door_open(const Profile* p); /* false: it cannot listen, or the profile is not on disk */
void door_close(const Profile* p);
bool door_is_open(void);
bool door_next(DoorNews* out); /* the line is the caller's */
void door_say(u32 who, Str line);
void door_shut(u32 who);            /* after what was said has been sent */
int agents_bridge(const char* dir); /* the program as `--mcp`: from stdin to the browser and back */

/* ---- agents.c ---- */
enum { MAY_READ = 1, MAY_ACT = 2, MAY_OPEN = 4, MAY_ALL = 7 };

/* What an agent may do in one space. */
typedef struct AgentGrant {
    u32 space; /* agent_space_key */
    u8 may, refused;
} AgentGrant;

/* Something that can be clicked, as an agent was told of it. */
typedef struct AgentRef {
    const Node* node; /* compare only */
    u64 label;
    u8 role;
} AgentRef;

/* What an agent has read last of a tab. */
typedef struct AgentView {
    int tab;
    u32 doc;
    VEC(AgentRef) refs; /* number 1 is the first */
} AgentView;

#define AGENT_VIEWS 8

typedef struct AgentCall {
    char* id; /* as it is in JSON */
    Buf args; /* the arguments, JSON */
    const struct AgentTool* tool;
    u8 stage; /* CALL_ */
    f64 since, until;
    int tab;     /* that something was done to */
    int newest;  /* the largest Tab.id before that */
    f64 settled; /* when what was done can have shown */
    f64 look;    /* when it wants to go on */
    bool asked;  /* its question has been on the card */
} AgentCall;

enum { CALL_NEW, CALL_DONE_IT };

typedef struct Agent {
    u32 id;
    char* name; /* as it calls itself */
    bool greeted, gone;
    VEC(AgentGrant) grants;
    VEC(int) opened; /* Tab.id */
    AgentView views[AGENT_VIEWS];
    int next_view;
    VEC(AgentCall) calls;
    f64 busy;   /* now_ms(): when it did something last */
    char* what; /* and what that was, for the sign */
} Agent;

typedef struct AgentNote {
    f64 when; /* wall_ms */
    u32 space;
    char *who, *what;
    bool refused;
} AgentNote;

/* The question that the card asks. */
typedef struct AgentAsk {
    bool on;
    u32 agent, space;
    u8 want;       /* bits of MAY_ that this is about */
    u8 chosen;     /* the switches as they are */
    const Win* at; /* where it is in sight; compare only */
    f64 since;     /* now_ms(): since when */
} AgentAsk;

extern AgentAsk agent_ask;

void agents_begin(void);     /* opens the door if the user wants that */
void agents_end(void);       /* closes it, and forgets everything */
void agents_switch(bool on); /* for the user */
f64 agents_pump(f64 now);
void agents_stop(void); /* all of them, at once; none can ask again for a while */
bool agents_muted(void);
void agents_unmute(void);
void agents_forget(void); /* the log */
size_t agents_count(void);
Agent* agent_at(size_t i);
Agent* agent_by(u32 id); /* or NULL */
void agent_drop(u32 id); /* ends its connection, and all its rights at once */
bool agent_has_right(const Agent* a);
bool agents_any(void);                  /* one has a right in some space */
bool agent_on_tab(const Tab* t);        /* one has touched it a moment ago */
const AgentNote* agents_log(size_t* n); /* the oldest first */
u32 agent_space_key(int space);
int agent_space_of(u32 key);             /* or -1 */
u8 agent_may(const Agent* a, int space); /* nothing while the space is shut */

/* Whether it may do something, asking the user when he has not been asked. */
typedef enum { ASK_YES, ASK_WAIT, ASK_NO } AskEnd;

const char* agent_rights(u8 may);
AskEnd agent_want(Agent* a, int space, u8 want, const char** why);
int agent_space_last(const Agent* a); /* that it was allowed into last, or -1 */
void agent_answer(bool yes);
void agent_note(Agent* a, int space, bool refused, const char* fmt, ...) PRINTF_LIKE(4, 5);
Tab* agent_tab(const Agent* a, int id); /* one it may hear of, or NULL */
bool agent_can_see(const Tab* t);       /* it is of a kind that agents may be told of */

/* ---- agents_talk.c ---- */
#define TOOL_MS 20e3 /* for a call, once it is allowed */

void agent_heard(Agent* a, Str line);
void agent_step(Agent* a, f64 now, f64* next); /* goes on with its calls */
void agent_calls_free(Agent* a);

/* ---- agents_tools.c ---- */
typedef enum { TOOL_WAITS, TOOL_DONE, TOOL_FAILED } ToolEnd;

typedef struct AgentTool {
    const char *name, *title, *about;
    const char* schema; /* the properties of its arguments, JSON */
    const char* need;   /* names that must be there, JSON */
    u8 may;
    /* out: what is told of it; page: what a page says, kept apart from that */
    ToolEnd (*run)(Agent* a, AgentCall* c, const Json* args, Buf* out, Buf* page);
} AgentTool;

const AgentTool* agent_tools(size_t* n);
/* The space that a call is about, or -1 with the reason. */
int agent_target(const Agent* a, const Json* args, const char** why);
/* agents_talk.c: why agents are refused something; they are told all in English */
extern const char agent_told_locked[], agent_told_refused[], agent_told_stopped[];
void agent_line(Buf* out, Str s, size_t most); /* a text of a page or a program, on one line */

/* ---- agents_ui.c: the items are AgentItem of shell.h ---- */
void agents_layout(Win* w, Geom* g);
Rect agents_drawn(const Win* w); /* the sign */
HitId agents_hit(const Win* w, f32 x, f32 y);
void agents_press(Win* w, int item);
void agents_name(int item, Buf* out);
const char* agents_role(int item);
bool agents_chosen(int item);
f64 agents_sign_due(f64 now); /* when the sign says something else by itself */
void agents_paint_card(Win* w, Canvas* c, const Theme* t);
void agents_paint_sign(Win* w, Canvas* c, const Theme* t);
void agents_paint_dot(Canvas* c, const Theme* t, const Tab* tab, f32 x, f32 y);

/* ---- pages_agents.c ---- */
struct Doc;
struct Query;
void page_agents(Profile* p, const struct Query* q, bool act, struct Doc* o);
void agents_settings(Profile* p, struct Doc* o); /* the line in the settings */
void agents_refresh(void);                       /* the open pages about:agents, after a change */
#endif
