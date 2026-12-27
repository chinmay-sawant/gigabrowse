#ifndef WEB_FORMS_H
#define WEB_FORMS_H
#include "event.h"

enum {
    VF_MISSING = 1,
    VF_TYPE    = 2,
    VF_PATTERN = 4,
    VF_LONG    = 8,
    VF_SHORT   = 16,
    VF_UNDER   = 32,
    VF_OVER    = 64,
    VF_STEP    = 128,
    VF_BAD     = 256,
    VF_CUSTOM  = 512
};

bool web_will_validate(Element* e);
u16 web_validity(Element* e);
bool web_check_validity(Web* w, Element* e);
bool web_form_validate(Web* w, Element* form, bool report);
bool web_is_submittable(const Element* e);
int web_control_query(const Element* e, SelQuery q);
void web_complaint(Element* e, Buf* out);
bool web_is_listed(const Element* e);
void web_form_submit(Web* w, Element* form, Element* submitter);
void web_form_reset(Web* w, Element* form);
JSValue web_control_file(Web* w, const ControlFile* f);
void web_image_button_hit(Web* w, Element* e, const MouseInfo* m);
JSValue web_input_files(Web* w, Element* input);
void web_forms_removed(Node* n, Node* parent);
void web_dialog_submit(Web* w, Element* dialog, Str result, bool has_result, Element* submitter);
bool web_invoke_button(Web* w, Element* button, const Node* hit);
void web_details_changed(Web* w, Element* details, bool open);
void web_details_inserted(Web* w, Element* details);
void web_popover_attr_changed(Web* w, Element* e, Str old);
void web_layers_settle(WebRT* rt);
void web_popovers_hide_around(Web* w, Element* e);
void web_dialog_opened(Web* w, Element* dialog);
JSValue web_seen_from(Web* w, Element* e, const Node* scope);
void web_fullscreen_removed(Web* w, Element* e);
void web_details_named(Web* w, Element* details);
void web_dialog_attr_removed(Web* w, Element* dialog);
void web_overlay_removed(Web* w, Element* e);
bool web_dialog_close_request(Page* p);
Element* web_popover_invoker(const Element* popover);
void web_light_dismiss(Page* p, Node* target, const MouseInfo* m, bool down);
bool web_page_ready(Web* w, Node* n);
bool web_svg_text_rect(Text* t, u32 from, u32 to, Rect* out);
bool web_svg_rect(Element* e, Rect* out);
bool web_client_rect(Web* w, Element* e, Rect* r);
bool web_content_size(Web* w, Element* e, f32* width, f32* height);
void web_image_xy(Web* w, Element* e, i32* x, i32* y);
void web_track_inserted(Web* w, Element* track);
void web_track_removed(Web* w, Element* track, Node* parent);
void web_track_src_changed(Web* w, Element* track);
void web_media_src_changed(Web* w, Element* media);
void web_media_inserted(Web* w, Node* n);
#ifndef ATOM
#define ATOM(s) atom(S(s))
#endif
JSValue web_construct(Web* w, const char* iface, int argc, const JSValue* argv);
JSValue web_empty_str(Web* w, Str s);
#endif
