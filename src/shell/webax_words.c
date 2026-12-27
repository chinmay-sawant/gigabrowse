#include "shell.h"
#include <string.h>

static const struct {
    u8 aria;
    const char *role, *subrole, *says;
} known[] = {{ARIA_alert, "AXGroup", "AXApplicationAlert", "alert"},
             {ARIA_alertdialog, "AXGroup", "AXApplicationAlertDialog", "alert dialog"},
             {ARIA_application, "AXGroup", "AXWebApplication", "application"},
             {ARIA_article, "AXGroup", "AXDocumentArticle", "article"},
             {ARIA_banner, "AXGroup", "AXLandmarkBanner", "banner"},
             {ARIA_blockquote, "AXGroup", NULL, "blockquote"},
             {ARIA_caption, "AXGroup", NULL, "caption"},
             {ARIA_cell, "AXCell", NULL, NULL},
             {ARIA_columnheader, "AXCell", NULL, NULL},
             {ARIA_combobox, "AXComboBox", NULL, NULL},
             {ARIA_comment, "AXGroup", NULL, "comment"},
             {ARIA_complementary, "AXGroup", "AXLandmarkComplementary", "complementary"},
             {ARIA_contentinfo, "AXGroup", "AXLandmarkContentInfo", "content information"},
             {ARIA_definition, "AXGroup", "AXDefinition", "definition"},
             {ARIA_dialog, "AXGroup", "AXApplicationDialog", "dialog"},
             {ARIA_document, "AXGroup", "AXDocument", "document"},
             {ARIA_feed, "AXGroup", "AXApplicationGroup", "feed"},
             {ARIA_figure, "AXGroup", NULL, "figure"},
             {ARIA_form, "AXGroup", "AXLandmarkForm", "form"},
             {ARIA_grid, "AXTable", NULL, NULL},
             {ARIA_gridcell, "AXCell", NULL, NULL},
             {ARIA_html_audio, "AXGroup", "AXAudio", "audio player"},
             {ARIA_html_iframe, "AXGroup", NULL, "frame"},
             {ARIA_html_summary, "AXDisclosureTriangle", "AXSummary", NULL},
             {ARIA_html_video, "AXGroup", "AXVideo", "video player"},
             {ARIA_list, "AXList", "AXContentList", NULL},
             {ARIA_listbox, "AXList", NULL, NULL},
             {ARIA_listitem, "AXGroup", NULL, NULL},
             {ARIA_log, "AXGroup", "AXApplicationLog", "log"},
             {ARIA_main, "AXGroup", "AXLandmarkMain", "main"},
             {ARIA_marquee, "AXGroup", "AXApplicationMarquee", "marquee"},
             {ARIA_math, "AXGroup", "AXDocumentMath", "math"},
             {ARIA_menu, "AXMenu", NULL, NULL},
             {ARIA_menubar, "AXMenuBar", NULL, NULL},
             {ARIA_menuitem, "AXMenuItem", NULL, NULL},
             {ARIA_menuitemcheckbox, "AXMenuItem", NULL, NULL},
             {ARIA_menuitemradio, "AXMenuItem", NULL, NULL},
             {ARIA_meter, "AXLevelIndicator", "AXMeter", NULL},
             {ARIA_navigation, "AXGroup", "AXLandmarkNavigation", "navigation"},
             {ARIA_note, "AXGroup", "AXDocumentNote", "note"},
             {ARIA_option, "AXStaticText", NULL, NULL},
             {ARIA_radiogroup, "AXRadioGroup", NULL, NULL},
             {ARIA_region, "AXGroup", "AXLandmarkRegion", "region"},
             {ARIA_row, "AXRow", "AXTableRow", NULL},
             {ARIA_rowheader, "AXCell", NULL, NULL},
             {ARIA_scrollbar, "AXScrollBar", NULL, NULL},
             {ARIA_search, "AXGroup", "AXLandmarkSearch", "search"},
             {ARIA_searchbox, "AXTextField", "AXSearchField", NULL},
             {ARIA_spinbutton, "AXIncrementor", NULL, NULL},
             {ARIA_status, "AXGroup", "AXApplicationStatus", "status"},
             {ARIA_switch, "AXCheckBox", "AXSwitch", NULL},
             {ARIA_tab, "AXRadioButton", "AXTabButton", NULL},
             {ARIA_table, "AXTable", NULL, NULL},
             {ARIA_tablist, "AXTabGroup", NULL, NULL},
             {ARIA_tabpanel, "AXGroup", "AXTabPanel", "tab panel"},
             {ARIA_term, "AXGroup", "AXTerm", "term"},
             {ARIA_timer, "AXGroup", "AXApplicationTimer", "timer"},
             {ARIA_toolbar, "AXToolbar", NULL, NULL},
             {ARIA_tooltip, "AXGroup", "AXUserInterfaceTooltip", "tooltip"},
             {ARIA_tree, "AXOutline", NULL, NULL},
             {ARIA_treegrid, "AXTable", NULL, NULL},
             {ARIA_treeitem, "AXRow", "AXOutlineRow", NULL}};

/**
 * Return the row of the table above for an item.
 * @param it (const WebAxItem*)
 * @return (int) -1 when there is none
 */
static int row_of(const WebAxItem* it) {
    for (size_t i = 0; i < ARRAY_LEN(known); i++)
        if (known[i].aria == it->aria)
            return (int)i;
    return -1;
}

/**
 * Return the role of an item.
 * @param it (const WebAxItem*)
 * @return (const char*)
 */
const char* webax_role(const WebAxItem* it) {
    static const char* const kinds[] = {"AXUnknown",     "AXStaticText",
                                        "AXHeading",     "AXLink",
                                        "AXImage",       "AXButton",
                                        "AXCheckBox",    "AXRadioButton",
                                        "AXPopUpButton", "AXSlider",
                                        "AXTextField",   "AXTextArea",
                                        "AXGroup",       "AXProgressIndicator",
                                        "AXSplitter"};
    int i                            = row_of(it);
    if (i < 0 || it->role == WAX_TEXT || it->role == WAX_AREA)
        return kinds[it->role];
    if (it->role == WAX_POPUP && it->aria == ARIA_combobox && it->is & WAS_MENU)
        return kinds[WAX_POPUP];
    return known[i].role;
}

/**
 * Return the subrole of an item.
 * @param it (const WebAxItem*)
 * @return (const char*) or NULL
 */
const char* webax_subrole(const WebAxItem* it) {
    if (it->role == WAX_TEXT)
        return NULL;
    if (it->is & WAS_SECRET)
        return "AXSecureTextField";
    if (it->is & WAS_TOGGLE)
        return "AXToggle";
    if (it->role == WAX_LINE)
        return "AXContentSeparator";
    int i = row_of(it);
    if (i >= 0)
        return known[i].subrole;
    return aria_is_landmark((AriaRole)it->aria) ? "AXLandmarkRegion" : NULL;
}

/**
 * Return the role of an item in words, where the system has none that say enough.
 * @param it (const WebAxItem*)
 * @return (const char*) or NULL
 */
const char* webax_says(const WebAxItem* it) {
    if (it->says)
        return it->says;
    if (it->role == WAX_TEXT)
        return NULL;
    int i = row_of(it);
    if (i >= 0)
        return known[i].says;
    return aria_is_landmark((AriaRole)it->aria) ? "region" : NULL;
}

/**
 * Tell whether an item has a value that is a text.
 * @param it (const WebAxItem*)
 * @return (bool)
 */
bool webax_has_value(const WebAxItem* it) {
    return it->role == WAX_TEXT || it->role == WAX_POPUP || it->role == WAX_SLIDER ||
           it->role == WAX_FIELD || it->role == WAX_AREA || it->role == WAX_METER;
}

/**
 * Tell whether an item is on or off.
 * @param it (const WebAxItem*)
 * @return (bool)
 */
bool webax_has_state(const WebAxItem* it) { return it->role == WAX_CHECK || it->role == WAX_RADIO; }

/**
 * Tell whether an item can have the focus.
 * @param it (const WebAxItem*)
 * @return (bool)
 */
bool webax_can_focus(const WebAxItem* it) {
    return it->role != WAX_TEXT && (it->is & WAS_FOCUSABLE) && !it->disabled;
}

/**
 * Tell whether an item is a control.
 * @param it (const WebAxItem*)
 * @return (bool)
 */
static bool is_control(const WebAxItem* it) {
    return (it->role >= WAX_BUTTON && it->role <= WAX_AREA && it->aria != ARIA_option) ||
           it->aria == ARIA_listbox;
}

/**
 * Tell whether an item is a table or one of its like.
 * @param it (const WebAxItem*)
 * @return (bool)
 */
static bool is_table(const WebAxItem* it) {
    return it->aria == ARIA_table || it->aria == ARIA_grid || it->aria == ARIA_treegrid;
}

/**
 * Count the items of a kind that an item is in.
 * @param l (const WebAx*)
 * @param i (int)
 * @return (int)
 */
static int nested(const WebAx* l, int i) {
    int n = 0;
    for (int up = l->p[i].up; up >= 0; up = l->p[up].up)
        n += l->p[up].aria == l->p[i].aria;
    return n;
}

/**
 * Match the keys that compare with the item that the search starts from.
 * @param l (const WebAx*)
 * @param i (int)
 * @param key (Str)
 * @param from (int)
 * @return (bool)
 */
static bool match_same(const WebAx* l, int i, Str key, int from) {
    if (from < 0 || (size_t)from >= l->n)
        return false;
    const WebAxItem *it = &l->p[i], *was = &l->p[from];
    if (str_eq(key, S("AXHeadingSameLevel")))
        return it->role == WAX_HEADING && was->role == WAX_HEADING && it->level == was->level;
    if (str_eq(key, S("AXBlockquoteSameLevel")))
        return it->aria == ARIA_blockquote && was->aria == ARIA_blockquote &&
               nested(l, i) == nested(l, from);
    if (str_eq(key, S("AXTableSameLevel")))
        return is_table(it) && is_table(was) && nested(l, i) == nested(l, from);
    bool same = !strcmp(webax_role(it), webax_role(was));
    return str_eq(key, S("AXSameType")) ? same : str_eq(key, S("AXDifferentType")) && !same;
}

/**
 * Match the keys that ask for a state or for text.
 * @param it (const WebAxItem*)
 * @param key (Str)
 * @return (bool)
 */
static bool match_state(const WebAxItem* it, Str key) {
    if (str_eq(key, S("AXControl")))
        return is_control(it);
    if (str_eq(key, S("AXKeyboardFocusable")))
        return webax_can_focus(it);
    if (str_eq(key, S("AXLandmark")))
        return it->role == WAX_GROUP && aria_is_landmark((AriaRole)it->aria);
    if (str_eq(key, S("AXLiveRegion")))
        return it->is & (WAS_POLITE | WAS_ASSERTIVE);
    if (str_eq(key, S("AXVisitedLink")))
        return it->role == WAX_LINK && it->is & WAS_VISITED;
    if (str_eq(key, S("AXUnvisitedLink")))
        return it->role == WAX_LINK && !(it->is & WAS_VISITED);
    if (str_eq(key, S("AXTable")))
        return is_table(it);
    if (str_eq(key, S("AXList")))
        return it->role == WAX_GROUP && (it->aria == ARIA_list || it->aria == ARIA_listbox);
    if (str_eq(key, S("AXTextField")))
        return it->role == WAX_FIELD || it->role == WAX_AREA;
    return (str_eq(key, S("AXStaticText")) || str_eq(key, S("AXPlainText"))) &&
           it->role == WAX_TEXT;
}

/**
 * Tell whether an item is of a kind.
 * @param l (const WebAx*)
 * @param i (int)
 * @param key (Str) such as AXHeadingSearchKey
 * @param from (int) the item to go on from, or -1
 * @return (bool)
 */
bool webax_match(const WebAx* l, int i, Str key, int from) {
    static const struct {
        const char* key;
        u8 role, aria;
    } kinds[] = {{"AXHeading", WAX_HEADING, 0},        {"AXLink", WAX_LINK, 0},
                 {"AXGraphic", WAX_IMAGE, 0},          {"AXButton", WAX_BUTTON, 0},
                 {"AXCheckBox", WAX_CHECK, 0},         {"AXArticle", 0, ARIA_article},
                 {"AXBlockquote", 0, ARIA_blockquote}, {"AXFrame", 0, ARIA_html_iframe},
                 {"AXOutline", 0, ARIA_tree},          {"AXRadioGroup", 0, ARIA_radiogroup}};

    const WebAxItem* it = &l->p[i];
    if (str_ends(key, S("SearchKey")))
        key = str_sub(key, 0, key.n - 9);
    if (str_eq(key, S("AXAnyType")))
        return true;
    if (str_starts(key, S("AXHeadingLevel")) && key.n == 15)
        return it->role == WAX_HEADING && it->level == key.p[14] - '0';
    for (size_t k = 0; k < ARRAY_LEN(kinds); k++)
        if (str_eq(key, str_c(kinds[k].key)))
            return kinds[k].role ? it->role == kinds[k].role : it->aria == kinds[k].aria;
    return match_state(it, key) || match_same(l, i, key, from);
}

/**
 * Tell whether an item says a text, in any case.
 * @param it (const WebAxItem*)
 * @param text (Str)
 * @return (bool)
 */
static bool contains(const WebAxItem* it, Str text) {
    const char* const of[] = {it->label, it->value, it->help};
    for (size_t k = 0; k < ARRAY_LEN(of); k++) {
        Str s = str_c(of[k] ? of[k] : "");
        for (size_t i = 0; i + text.n <= s.n; i++)
            if (str_ieq(str_sub(s, i, i + text.n), text))
                return true;
    }
    return false;
}

/**
 * Find the next item, or the one before, of one of some kinds.
 * @param l (const WebAx*)
 * @param from (int) not looked at itself; -1: all of them
 * @param forward (bool)
 * @param keys (const Str*)
 * @param nkeys (int)
 * @param text (Str) empty: any
 * @param within (int) an item, or -1 for the whole page
 * @return (int) -1 when there is none
 */
int webax_search(const WebAx* l, int from, bool forward, const Str* keys, int nkeys, Str text,
                 int within) {
    int lo = within < 0 ? 0 : within + 1, hi = within < 0 ? (int)l->n : l->p[within].end;
    int step = forward ? 1 : -1, i = from >= 0 ? from + step : forward ? lo : hi - 1;
    for (i = forward ? MAX(i, lo) : MIN(i, hi - 1); i >= lo && i < hi; i += step) {
        bool match = !nkeys;
        for (int k = 0; k < nkeys && !match; k++)
            match = webax_match(l, i, keys[k], from);
        if (match && (!text.n || contains(&l->p[i], text)))
            return i;
    }
    return -1;
}
