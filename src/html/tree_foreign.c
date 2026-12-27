#include "tree_int.h"

static const char* const svg_attr_names[] = {"attributeName",
                                             "attributeType",
                                             "baseFrequency",
                                             "baseProfile",
                                             "calcMode",
                                             "clipPathUnits",
                                             "diffuseConstant",
                                             "edgeMode",
                                             "filterUnits",
                                             "glyphRef",
                                             "gradientTransform",
                                             "gradientUnits",
                                             "kernelMatrix",
                                             "kernelUnitLength",
                                             "keyPoints",
                                             "keySplines",
                                             "keyTimes",
                                             "lengthAdjust",
                                             "limitingConeAngle",
                                             "markerHeight",
                                             "markerUnits",
                                             "markerWidth",
                                             "maskContentUnits",
                                             "maskUnits",
                                             "numOctaves",
                                             "pathLength",
                                             "patternContentUnits",
                                             "patternTransform",
                                             "patternUnits",
                                             "pointsAtX",
                                             "pointsAtY",
                                             "pointsAtZ",
                                             "preserveAlpha",
                                             "preserveAspectRatio",
                                             "primitiveUnits",
                                             "refX",
                                             "refY",
                                             "repeatCount",
                                             "repeatDur",
                                             "requiredExtensions",
                                             "requiredFeatures",
                                             "specularConstant",
                                             "specularExponent",
                                             "spreadMethod",
                                             "startOffset",
                                             "stdDeviation",
                                             "stitchTiles",
                                             "surfaceScale",
                                             "systemLanguage",
                                             "tableValues",
                                             "targetX",
                                             "targetY",
                                             "textLength",
                                             "viewBox",
                                             "viewTarget",
                                             "xChannelSelector",
                                             "yChannelSelector",
                                             "zoomAndPan"};
static const char* const svg_tag_names[]  = {"altGlyph",
                                             "altGlyphDef",
                                             "altGlyphItem",
                                             "animateColor",
                                             "animateMotion",
                                             "animateTransform",
                                             "clipPath",
                                             "feBlend",
                                             "feColorMatrix",
                                             "feComponentTransfer",
                                             "feComposite",
                                             "feConvolveMatrix",
                                             "feDiffuseLighting",
                                             "feDisplacementMap",
                                             "feDistantLight",
                                             "feDropShadow",
                                             "feFlood",
                                             "feFuncA",
                                             "feFuncB",
                                             "feFuncG",
                                             "feFuncR",
                                             "feGaussianBlur",
                                             "feImage",
                                             "feMerge",
                                             "feMergeNode",
                                             "feMorphology",
                                             "feOffset",
                                             "fePointLight",
                                             "feSpecularLighting",
                                             "feSpotLight",
                                             "feTile",
                                             "feTurbulence",
                                             "foreignObject",
                                             "glyphRef",
                                             "linearGradient",
                                             "radialGradient",
                                             "textPath"};

static const struct {
    const char* name;
    Namespace ns;
} foreign_names[] = {
    {"xlink:actuate", NS_XLINK}, {"xlink:arcrole", NS_XLINK}, {"xlink:href", NS_XLINK},
    {"xlink:role", NS_XLINK},    {"xlink:show", NS_XLINK},    {"xlink:title", NS_XLINK},
    {"xlink:type", NS_XLINK},    {"xml:lang", NS_XML},        {"xml:space", NS_XML},
    {"xmlns", NS_XMLNS},         {"xmlns:xlink", NS_XMLNS}};

static AtomMap svg_attrs, svg_tags, foreign;

/**
 * Fill the name tables on first use.
 * @return (void)
 */
static void init(void) {
    if (svg_attrs.n)
        return;
    for (size_t i = 0; i < ARRAY_LEN(svg_attr_names); i++)
        *amap_put(&svg_attrs, atom_lower(str_c(svg_attr_names[i]))) =
            atom(str_c(svg_attr_names[i]));
    for (size_t i = 0; i < ARRAY_LEN(svg_tag_names); i++)
        *amap_put(&svg_tags, atom_lower(str_c(svg_tag_names[i]))) = atom(str_c(svg_tag_names[i]));
    for (size_t i = 0; i < ARRAY_LEN(foreign_names); i++)
        *amap_put(&foreign, atom(str_c(foreign_names[i].name))) = i + 1;
}

/**
 * Return the SVG tag name in its proper case for a lowercase one.
 * @param lower (Atom)
 * @return (Atom)
 */
Atom svg_tag(Atom lower) {
    init();
    u64* v = amap_get(&svg_tags, lower);
    return v ? (Atom)*v : lower;
}

/**
 * Append an attribute with the case and namespace fixes for SVG and MathML.
 * @param e (Element*)
 * @param name (Atom)
 * @param value (Str)
 * @return (void)
 */
void foreign_attr(Element* e, Atom name, Str value) {
    init();
    u64* v = e->ns == NS_SVG ? amap_get(&svg_attrs, name) : NULL;
    if (v)
        name = (Atom)*v;
    else if (e->ns == NS_MATHML && str_eq(atom_str(name), S("definitionurl")))
        name = ATOM("definitionURL");
    if ((v = amap_get(&foreign, name))) {
        Str s           = atom_str(name);
        ptrdiff_t colon = str_find_ch(s, ':');
        Atom local      = atom(str_sub(s, (size_t)(colon + 1), s.n)),
             prefix     = colon < 0 ? 0 : atom(str_sub(s, 0, (size_t)colon));
        el_attr_append(e, name, local, prefix, ns_atom(foreign_names[*v - 1].ns), value);
        return;
    }
    el_attr_append(e, name, name, 0, 0, value);
}

/**
 * Tell whether an SVG or MathML element is an HTML integration point.
 * @param e (const Element*)
 * @return (bool)
 */
bool tree_html_point(const Element* e) {
    if (e->ns == NS_SVG)
        return e->tag == T_foreignObject || e->tag == T_desc || e->tag == T_title;
    if (e->ns != NS_MATHML || !str_eq(atom_str(e->tag), S("annotation-xml")))
        return false;
    Str enc = el_get(e, ATOM("encoding"));
    return str_ieq(enc, S("text/html")) || str_ieq(enc, S("application/xhtml+xml"));
}
