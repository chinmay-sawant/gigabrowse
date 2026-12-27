#ifndef ARIA_H
#define ARIA_H
#include "engine.h"

// clang-format off
#define ARIA_ROLES(X) X(generic) X(none) X(alert) X(alertdialog) X(application) X(article) X(banner) X(blockquote) X(button) X(caption) \
 X(cell) X(checkbox) X(code) X(columnheader) X(combobox) X(comment) X(complementary) X(contentinfo) X(definition) X(deletion) X(dialog) X(document) \
 X(emphasis) X(feed) X(figure) X(form) X(grid) X(gridcell) X(group) X(heading) X(image) X(insertion) X(link) X(list) X(listbox) X(listitem) \
 X(log) X(main) X(mark) X(marquee) X(math) X(menu) X(menubar) X(menuitem) X(menuitemcheckbox) X(menuitemradio) X(meter) X(navigation) X(note) \
 X(option) X(paragraph) X(progressbar) X(radio) X(radiogroup) X(region) X(row) X(rowgroup) X(rowheader) X(scrollbar) X(search) X(searchbox) \
 X(sectionfooter) X(sectionheader) X(separator) X(slider) X(spinbutton) X(status) X(strong) X(subscript) X(suggestion) X(superscript) X(switch) \
 X(tab) X(table) X(tablist) X(tabpanel) X(term) X(textbox) X(time) X(timer) X(toolbar) X(tooltip) X(tree) X(treegrid) X(treeitem) \
 X(doc_abstract) X(doc_acknowledgments) X(doc_afterword) X(doc_appendix) X(doc_backlink) X(doc_biblioentry) X(doc_bibliography) X(doc_biblioref) \
 X(doc_chapter) X(doc_colophon) X(doc_conclusion) X(doc_cover) X(doc_credit) X(doc_credits) X(doc_dedication) X(doc_endnote) X(doc_endnotes) \
 X(doc_epigraph) X(doc_epilogue) X(doc_errata) X(doc_example) X(doc_footnote) X(doc_foreword) X(doc_glossary) X(doc_glossref) X(doc_index) \
 X(doc_introduction) X(doc_noteref) X(doc_notice) X(doc_pagebreak) X(doc_pagefooter) X(doc_pageheader) X(doc_pagelist) X(doc_part) X(doc_preface) \
 X(doc_prologue) X(doc_pullquote) X(doc_qna) X(doc_subtitle) X(doc_tip) X(doc_toc) X(graphics_document) X(graphics_object) X(graphics_symbol) \
 X(html_audio) X(html_canvas) X(html_cite) X(html_iframe) X(html_summary) X(html_video)
// clang-format on

typedef enum {

#define X(r) ARIA_##r,
    ARIA_ROLES(X)
#undef X
        ARIA__N
} AriaRole;

const char* aria_role_name(AriaRole r);
AriaRole aria_role(Element* e);
AriaRole aria_native_role(Element* e);
bool aria_hidden(const Element* e);
bool aria_seen(const Element* e);
bool aria_is(const Element* e, Atom name, const char* value);
bool aria_focusable(const Element* e);
bool aria_summary(const Element* e);
Element* aria_modal(Page* p);
bool aria_names_itself(AriaRole r);
bool aria_is_landmark(AriaRole r);

void aria_name(Element* e, Buf* out);
void aria_description(Element* e, Buf* out);
bool aria_author_name(Element* e);
int aria_refs(const Element* e, Atom name, Element** out, int cap);
void aria_squeeze(Str s, Buf* out, size_t max);
void aria_generated(const Element* e, int which, Buf* out);
#endif
