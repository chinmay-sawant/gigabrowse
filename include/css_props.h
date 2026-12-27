#ifndef CSS_PROPS_H
#define CSS_PROPS_H
#define CSS_BORDER_STYLES "none|hidden|dotted|dashed|solid|double|groove|ridge|inset|outset"
#define CSS_BLENDS                                                                                 \
    "normal|multiply|screen|overlay|darken|lighten|color-dodge|color-burn|hard-light|soft-light|"  \
    "difference|exclusion|hue|saturation|color|luminosity"
#define CSS_ALIGN_POS                                                                              \
    "[ unsafe | safe ]? [ normal | center | start | end | flex-start | flex-end | flow-start | "   \
    "flow-end | self-start | self-end"
// clang-format off
#define CSS_LONGHANDS(X) \
 \
 X(direction, "direction", I, L, ENUM, F1(direction), "ltr|rtl", "ltr") \
 X(writing_mode, "writing-mode", I, L, ENUM, F1(writing_mode), "horizontal-tb|vertical-rl|vertical-lr|sideways-rl|sideways-lr", "horizontal-tb") \
 X(color_scheme, "color-scheme", I, A, CUSTOM, F1(color_scheme), "normal | [ light | dark | <ident> ]+ && only?", "normal") \
 X(font_family, "font-family", I|P, L, CUSTOM, F2(families, nfamilies), "<family>#", "serif") \
 X(font_size, "font-size", I|Q, L, CUSTOM, F1(font_size), "xx-small|x-small|small|medium|large|x-large|xx-large|xxx-large|larger|smaller|<lp+>", "medium") \
 X(font_weight, "font-weight", I, L, CUSTOM, F1(font_weight), "normal|bold|bolder|lighter|<weight>", "normal") \
 X(font_stretch, "font-stretch", I, L, CUSTOM, F1(font_stretch), "normal|ultra-condensed|extra-condensed|condensed|semi-condensed|semi-expanded|expanded|extra-expanded|ultra-expanded|<pct+>", "normal") \
 X(font_style, "font-style", I, L, CUSTOM, F1(font_style), "normal | italic | oblique <angle>?", "normal") \
 X(font_variation_settings, "font-variation-settings", I|P, L, CUSTOM, F2(font_vars, nfont_vars), "normal | [ <string> <num> ]#", "normal") \
 X(line_height, "line-height", I, L, CUSTOM, F3(line_height, line_height_normal, line_height_num), "normal | <num+> | <lp+>", "normal") \
 X(color, "color", I, A, CUSTOM, F1(color), "<color>", "canvastext") \
 \
 X(font_kerning, "font-kerning", I, L, ENUM, F1(font_kerning), "auto|normal|none", "auto") \
 X(font_variant_caps, "font-variant-caps", I, L, ENUM, F1(font_variant_caps), "normal|small-caps|all-small-caps|petite-caps|all-petite-caps|unicase|titling-caps", "normal") \
 X(font_variant_ligatures, "font-variant-ligatures", I, L, CUSTOM, F1(fv_ligatures), "normal | none | [ common-ligatures | no-common-ligatures ] || [ discretionary-ligatures | no-discretionary-ligatures ] || [ historical-ligatures | no-historical-ligatures ] || [ contextual | no-contextual ]", "normal") \
 X(font_variant_numeric, "font-variant-numeric", I, L, CUSTOM, F1(fv_numeric), "normal | [ lining-nums | oldstyle-nums ] || [ proportional-nums | tabular-nums ] || [ diagonal-fractions | stacked-fractions ] || ordinal || slashed-zero", "normal") \
 X(font_variant_east_asian, "font-variant-east-asian", I, L, CUSTOM, F1(fv_east_asian), "normal | [ jis78 | jis83 | jis90 | jis04 | simplified | traditional ] || [ full-width | proportional-width ] || ruby", "normal") \
 X(font_variant_position, "font-variant-position", I, L, ENUM, F1(fv_position), "normal|sub|super", "normal") \
 X(font_synthesis_weight, "font-synthesis-weight", I, A, CUSTOM, F0, "auto|none", "auto") \
 X(font_synthesis_style, "font-synthesis-style", I, A, CUSTOM, F0, "auto|none|oblique-only", "auto") \
 X(font_synthesis_small_caps, "font-synthesis-small-caps", I, A, CUSTOM, F1(font_synthesis), "auto|none", "auto") \
 X(font_feature_settings, "font-feature-settings", I|P, L, CUSTOM, F3(font_features, nfont_features, nfont_features_own), "normal | [ <string> [ <int0> | on | off ]? ]#", "normal") \
 X(letter_spacing, "letter-spacing", I|Q, L, CUSTOM, F1(letter_spacing), "normal|<lp>", "normal") \
 X(word_spacing, "word-spacing", I|Q, L, CUSTOM, F1(word_spacing), "normal|<lp>", "normal") \
 X(text_indent, "text-indent", I|Q, L, CUSTOM, F1(text_indent), "<lp> && hanging? && each-line?", "0px") \
 X(text_align, "text-align", I, L, ENUM, F1(text_align), "start|end|left|right|center|justify|match-parent|-webkit-left|-webkit-center|-webkit-right", "start") \
 X(text_align_last, "text-align-last", I, L, ENUM, F1(text_align_last), "auto|start|end|left|right|center|justify|match-parent", "auto") \
 X(text_transform, "text-transform", I, T, CUSTOM, F1(text_transform), "none | [ uppercase | lowercase | capitalize ] || full-width || full-size-kana", "none") \
 X(white_space_collapse, "white-space-collapse", I, T, ENUM, F1(white_space_collapse), "collapse|preserve|preserve-breaks|break-spaces", "collapse") \
 X(text_wrap_mode, "text-wrap-mode", I, L, ENUM, F1(text_wrap_mode), "wrap|nowrap", "wrap") \
 X(text_wrap_style, "text-wrap-style", I, L, ENUM, F1(text_wrap_style), "auto|balance|pretty|stable", "auto") \
 X(word_break, "word-break", I, L, ENUM, F1(word_break), "normal|break-all|keep-all|break-word|auto-phrase", "normal") \
 X(overflow_wrap, "overflow-wrap", I, L, ENUM, F1(overflow_wrap), "normal|break-word|anywhere", "normal") \
 X(line_break, "line-break", I, L, ENUM, F1(line_break), "auto|loose|normal|strict|anywhere", "auto") \
 X(hyphens, "hyphens", I, L, ENUM, F1(hyphens), "none|manual|auto", "manual") \
 X(tab_size, "tab-size", I, L, CUSTOM, F2(tab_size, tab_size_px), "<num+>|<length+>", "8") \
 X(text_rendering, "text-rendering", I, L, ENUM, F1(text_rendering), "auto|optimizespeed|optimizelegibility|geometricprecision", "auto") \
 X(text_shadow, "text-shadow", I|P, A, CUSTOM, F2(text_shadow, ntext_shadow), "none | [ <color>? && [ <length>{2} <length+>? ] ]#", "none") \
 X(text_underline_offset, "text-underline-offset", I, A, CUSTOM, F2(underline_off, underline_off_auto), "auto|<lp>", "auto") \
 X(text_fill_color, "-webkit-text-fill-color", I, A, CUSTOM, F2(text_fill, text_fill_current), "<color>", "currentcolor") \
 X(list_style_position, "list-style-position", I, T, ENUM, F1(list_position), "outside|inside", "outside") \
 X(list_style_type, "list-style-type", I|P, T, CUSTOM, F2(list_type, list_str), "none | <ident> | <string>", "disc") \
 X(list_style_image, "list-style-image", I|P, T, CUSTOM, F1(list_image), "none | <image>", "none") \
 X(quotes, "quotes", I|P, T, CUSTOM, F3(quotes, nquotes, quotes_auto), "none | auto | [ <string> <string> ]+", "auto") \
 X(visibility, "visibility", I, L, ENUM, F1(visibility), "visible|hidden|collapse", "visible") \
 X(border_collapse, "border-collapse", I, T, ENUM, F1(border_collapse), "separate|collapse", "separate") \
 X(border_spacing, "border-spacing", I|Q, L, CUSTOM, F2(border_spacing_x, border_spacing_y), "<length+>{1,2}", "0px") \
 X(caption_side, "caption-side", I, L, ENUM, F1(caption_side), "top|bottom", "top") \
 X(empty_cells, "empty-cells", I, A, ENUM, F1(empty_cells), "show|hide", "show") \
 X(orphans, "orphans", I, L, INT, F1(orphans), "<int1>", "2") \
 X(widows, "widows", I, L, INT, F1(widows), "<int1>", "2") \
 X(image_rendering, "image-rendering", I, A, ENUM, F1(image_rendering), "auto|smooth|high-quality|crisp-edges|pixelated|optimizespeed|optimizequality", "auto") \
 X(cursor, "cursor", I, 0, CUSTOM, F1(cursor), "[ <image> [ <num> <num> ]? , ]* [ auto|default|none|context-menu|help|pointer|progress|wait|cell|crosshair|text|vertical-text|alias|copy|move|no-drop|not-allowed|grab|grabbing|e-resize|n-resize|ne-resize|nw-resize|s-resize|se-resize|sw-resize|w-resize|ew-resize|ns-resize|nesw-resize|nwse-resize|col-resize|row-resize|all-scroll|zoom-in|zoom-out ]", "auto") \
 X(pointer_events, "pointer-events", I, 0, CUSTOM, F1(pointer_events_none), "auto|none|visiblepainted|visiblefill|visiblestroke|visible|painted|fill|stroke|all|bounding-box", "auto") \
 X(caret_color, "caret-color", I, A, CUSTOM, F2(caret_color, caret_auto), "auto|<color>", "auto") \
 X(accent_color, "accent-color", I, A, CUSTOM, F2(accent_color, accent_auto), "auto|<color>", "auto") \
 \
 X(display, "display", N, T, CUSTOM, F3(display, orig_display, lanes), "none|contents|inline-block|inline-flex|inline-grid|inline-grid-lanes|inline-table|table-row-group|table-header-group|table-footer-group|table-row|table-cell|table-column-group|table-column|table-caption|ruby-text|-webkit-box|-webkit-inline-box | [ block | inline ] || [ flow | flow-root | table | flex | grid | grid-lanes | ruby ] || list-item", "inline") \
 X(position, "position", N, T, ENUM, F1(position), "static|relative|absolute|fixed|sticky", "static") \
 X(float_, "float", N, T, ENUM, F1(float_), "none|left|right|inline-start|inline-end", "none") \
 X(clear, "clear", N, L, ENUM, F1(clear), "none|left|right|both|inline-start|inline-end", "none") \
 X(box_sizing, "box-sizing", N, L, ENUM, F1(box_sizing), "content-box|border-box", "content-box") \
 X(overflow_x, "overflow-x", N, L, ENUM, F1(overflow_x), "visible|hidden|clip|scroll|auto", "visible") \
 X(overflow_y, "overflow-y", N, L, ENUM, F1(overflow_y), "visible|hidden|clip|scroll|auto", "visible") \
 X(isolation, "isolation", N, A, ENUM, F1(isolation), "auto|isolate", "auto") \
 X(contain, "contain", N, L, CUSTOM, F1(contain), "none | strict | content | [ size | inline-size ] || layout || style || paint", "none") \
 X(content_visibility, "content-visibility", N, L, ENUM, F1(content_visibility), "visible|auto|hidden", "visible") \
 X(unicode_bidi, "unicode-bidi", N, L, ENUM, F1(unicode_bidi), "normal|embed|isolate|bidi-override|isolate-override|plaintext", "normal") \
 X(width, "width", N|Q, L, LEN, F1(width), "<size>", "auto") \
 X(height, "height", N|Q, L, LEN, F1(height), "<size>", "auto") \
 X(min_width, "min-width", N|Q, L, LEN, F1(min_w), "<size>", "auto") \
 X(min_height, "min-height", N|Q, L, LEN, F1(min_h), "<size>", "auto") \
 X(max_width, "max-width", N|Q, L, LEN, F1(max_w), "<max-size>", "none") \
 X(max_height, "max-height", N|Q, L, LEN, F1(max_h), "<max-size>", "none") \
 X(margin_top, "margin-top", N|Q, L, LEN, F1(margin[0]), "auto|<lp>", "0px") \
 X(margin_right, "margin-right", N|Q, L, LEN, F1(margin[1]), "auto|<lp>", "0px") \
 X(margin_bottom, "margin-bottom", N|Q, L, LEN, F1(margin[2]), "auto|<lp>", "0px") \
 X(margin_left, "margin-left", N|Q, L, LEN, F1(margin[3]), "auto|<lp>", "0px") \
 X(padding_top, "padding-top", N|Q, L, LEN, F1(padding[0]), "<lp+>", "0px") \
 X(padding_right, "padding-right", N|Q, L, LEN, F1(padding[1]), "<lp+>", "0px") \
 X(padding_bottom, "padding-bottom", N|Q, L, LEN, F1(padding[2]), "<lp+>", "0px") \
 X(padding_left, "padding-left", N|Q, L, LEN, F1(padding[3]), "<lp+>", "0px") \
 X(top, "top", N|Q, L, LEN, F1(inset[0]), "auto|<lp>", "auto") \
 X(right, "right", N|Q, L, LEN, F1(inset[1]), "auto|<lp>", "auto") \
 X(bottom, "bottom", N|Q, L, LEN, F1(inset[2]), "auto|<lp>", "auto") \
 X(left, "left", N|Q, L, LEN, F1(inset[3]), "auto|<lp>", "auto") \
 X(border_top_style, "border-top-style", N, L, ENUM, F1(border_s[0]), CSS_BORDER_STYLES, "none") \
 X(border_right_style, "border-right-style", N, L, ENUM, F1(border_s[1]), CSS_BORDER_STYLES, "none") \
 X(border_bottom_style, "border-bottom-style", N, L, ENUM, F1(border_s[2]), CSS_BORDER_STYLES, "none") \
 X(border_left_style, "border-left-style", N, L, ENUM, F1(border_s[3]), CSS_BORDER_STYLES, "none") \
 X(border_top_width, "border-top-width", N|Q, L, PX, F1(border_w[0]), "<line-width>", "medium") \
 X(border_right_width, "border-right-width", N|Q, L, PX, F1(border_w[1]), "<line-width>", "medium") \
 X(border_bottom_width, "border-bottom-width", N|Q, L, PX, F1(border_w[2]), "<line-width>", "medium") \
 X(border_left_width, "border-left-width", N|Q, L, PX, F1(border_w[3]), "<line-width>", "medium") \
 X(border_top_color, "border-top-color", N, A, COLOR, F1(border_c[0]), "<color>", "currentcolor") \
 X(border_right_color, "border-right-color", N, A, COLOR, F1(border_c[1]), "<color>", "currentcolor") \
 X(border_bottom_color, "border-bottom-color", N, A, COLOR, F1(border_c[2]), "<color>", "currentcolor") \
 X(border_left_color, "border-left-color", N, A, COLOR, F1(border_c[3]), "<color>", "currentcolor") \
 X(border_top_left_radius, "border-top-left-radius", N, A, CUSTOM, F2(radius[0], radius[1]), "<lp+>{1,2}", "0px") \
 X(border_top_right_radius, "border-top-right-radius", N, A, CUSTOM, F2(radius[2], radius[3]), "<lp+>{1,2}", "0px") \
 X(border_bottom_right_radius, "border-bottom-right-radius", N, A, CUSTOM, F2(radius[4], radius[5]), "<lp+>{1,2}", "0px") \
 X(border_bottom_left_radius, "border-bottom-left-radius", N, A, CUSTOM, F2(radius[6], radius[7]), "<lp+>{1,2}", "0px") \
 X(outline_style, "outline-style", N, A, CUSTOM, F1(outline_s), "auto|none|dotted|dashed|solid|double|groove|ridge|inset|outset", "none") \
 X(outline_width, "outline-width", N, A, PX, F1(outline_w), "<line-width>", "medium") \
 X(outline_color, "outline-color", N, A, COLOR, F1(outline_c), "auto|<color>", "currentcolor") \
 X(outline_offset, "outline-offset", N, A, PX, F1(outline_off), "<length> | inset", "0px") \
 X(z_index, "z-index", N, A, CUSTOM, F2(z_auto, z_index), "auto|<int>", "auto") \
 X(aspect_ratio, "aspect-ratio", N, L, CUSTOM, F2(aspect_ratio, aspect_auto), "auto || <ratio>", "auto") \
 X(object_fit, "object-fit", N, A, ENUM, F1(object_fit), "fill|contain|cover|none|scale-down", "fill") \
 X(object_position, "object-position", N, A, CUSTOM, F2(object_x, object_y), "<position>", "50% 50%") \
 X(text_overflow, "text-overflow", N, L, CUSTOM, F1(text_overflow), "clip | ellipsis | <string>", "clip") \
 X(vertical_align, "vertical-align", N|Q, L, CUSTOM, F2(vertical_align, valign_len), "baseline|sub|super|top|text-top|middle|bottom|text-bottom|<lp>", "baseline") \
 X(text_decoration_line, "text-decoration-line", N, A, CUSTOM, F1(deco_line), "none | underline || overline || line-through || blink | spelling-error | grammar-error", "none") \
 X(text_decoration_style, "text-decoration-style", N, A, ENUM, F1(deco_style), "solid|double|dotted|dashed|wavy", "solid") \
 X(text_decoration_color, "text-decoration-color", N, A, COLOR, F1(deco_color), "<color>", "currentcolor") \
 X(text_decoration_thickness, "text-decoration-thickness", N, A, CUSTOM, F1(deco_thick), "auto|from-font|<lp>", "auto") \
 \
 X(background_color, "background-color", N, A, COLOR, F1(bg_color), "<color>", "transparent") \
 X(background_image, "background-image", N|P, A, CUSTOM, F2(bg, nbg), "[ none | <image> ]#", "none") \
 X(background_position_x, "background-position-x", N|P|Q, A, CUSTOM, F0, "[ center | [ [ left | right ] <lp>? ] | <lp> ]#", "0%") \
 X(background_position_y, "background-position-y", N|P|Q, A, CUSTOM, F0, "[ center | [ [ top | bottom ] <lp>? ] | <lp> ]#", "0%") \
 X(background_size, "background-size", N|P, A, CUSTOM, F0, "[ cover | contain | [ <lp+> | auto ]{1,2} ]#", "auto") \
 X(background_repeat, "background-repeat", N|P, A, CUSTOM, F0, "[ repeat-x | repeat-y | [ repeat | no-repeat | space | round ]{1,2} ]#", "repeat") \
 X(background_attachment, "background-attachment", N|P, A, CUSTOM, F0, "[ scroll | fixed | local ]#", "scroll") \
 X(background_origin, "background-origin", N|P, A, CUSTOM, F0, "[ border-box | padding-box | content-box ]#", "padding-box") \
 X(background_clip, "background-clip", N|P, A, CUSTOM, F0, "[ border-box | padding-box | content-box | [ border-area || text ] ]#", "border-box") \
 X(background_blend_mode, "background-blend-mode", N|P, A, CUSTOM, F0, "[ " CSS_BLENDS " ]#", "normal") \
 X(box_shadow, "box-shadow", N|P, A, CUSTOM, F2(box_shadow, nbox_shadow), "none | [ <color>? && [ <length>{2} [ <length+> <length>? ]? ] && inset? ]#", "none") \
 X(opacity, "opacity", N, A, CUSTOM, F1(opacity), "<alpha>", "1") \
 X(mix_blend_mode, "mix-blend-mode", N, A, CUSTOM, F1(mix_blend), CSS_BLENDS "|plus-lighter", "normal") \
 X(transform, "transform", N|P, A, CUSTOM, F2(transform, ntransform), "none | <transform-fn>+", "none") \
 X(translate, "translate", N|P, A, CUSTOM, F1(indiv_transform[0]), "none | <lp> [ <lp> <length>? ]?", "none") \
 X(rotate, "rotate", N|P, A, CUSTOM, F1(indiv_transform[1]), "none | [ x | y | z | <num>{3} ]? && <angle>", "none") \
 X(scale, "scale", N|P, A, CUSTOM, F1(indiv_transform[2]), "none | <alpha>{1,3}", "none") \
 X(transform_origin, "transform-origin", N, A, CUSTOM, F3(torigin_x, torigin_y, torigin_z), "<pos2> <length>?", "50% 50%") \
 X(transform_box, "transform-box", N, A, ENUM, F1(transform_box), "view-box|fill-box|border-box|content-box|stroke-box", "view-box") \
 X(perspective, "perspective", N, A, LEN, F1(perspective), "none|<length+>", "none") \
 X(perspective_origin, "perspective-origin", N, A, CUSTOM, F2(persp_x, persp_y), "<position>", "50% 50%") \
 X(transform_style, "transform-style", N, A, ENUM, F1(preserve_3d), "flat|preserve-3d", "flat") \
 X(backface_visibility, "backface-visibility", N, A, ENUM, F1(backface_hidden), "visible|hidden", "visible") \
 X(filter, "filter", N|P, A, CUSTOM, F2(filter, nfilter), "none | [ <filter-fn> | <url> ]+", "none") \
 X(backdrop_filter, "backdrop-filter", N|P, A, CUSTOM, F2(backdrop, nbackdrop), "none | [ <filter-fn> | <url> ]+", "none") \
 X(clip_path, "clip-path", N|P, A, CUSTOM, F1(clip_path), "none | <url> | <basic-shape> || [ border-box | padding-box | content-box | margin-box | fill-box | stroke-box | view-box | half-border-box ]", "none") \
 X(mask_image, "mask-image", N|P, A, CUSTOM, F2(mask, nmask), "[ none | <image> ]#", "none") \
 X(mask_position, "mask-position", N|P, A, CUSTOM, F0, "<position>#", "0% 0%") \
 X(mask_size, "mask-size", N|P, A, CUSTOM, F0, "[ cover | contain | [ <lp+> | auto ]{1,2} ]#", "auto") \
 X(mask_repeat, "mask-repeat", N|P, A, CUSTOM, F0, "[ repeat-x | repeat-y | [ repeat | no-repeat | space | round ]{1,2} ]#", "repeat") \
 X(mask_origin, "mask-origin", N|P, A, CUSTOM, F0, "[ border-box | padding-box | content-box | fill-box | stroke-box | view-box ]#", "border-box") \
 X(mask_clip, "mask-clip", N|P, A, CUSTOM, F0, "[ border-box | padding-box | content-box | text | fill-box | stroke-box | view-box | no-clip ]#", "border-box") \
 X(mask_composite, "mask-composite", N|P, A, CUSTOM, F0, "[ add | subtract | intersect | exclude ]#", "add") \
 X(mask_mode, "mask-mode", N, A, CUSTOM, F1(mask_mode), "[ match-source | alpha | luminance ]#", "match-source") \
 X(border_image_source, "border-image-source", N|P, A, CUSTOM, F1(border_image), "none | <image>", "none") \
 X(border_image_slice, "border-image-slice", N, A, CUSTOM, F3(bi_slice, bi_fill, bi_slice_pct), "<numpct+>{1,4} && fill?", "100%") \
 X(border_image_width, "border-image-width", N, A, CUSTOM, F2(bi_width, bi_width_num), "[ <num+> | <lp+> | auto ]{1,4}", "1") \
 X(border_image_outset, "border-image-outset", N, A, CUSTOM, F2(bi_outset, bi_outset_num), "[ <num+> | <length+> ]{1,4}", "0") \
 X(border_image_repeat, "border-image-repeat", N, A, CUSTOM, F1(bi_repeat), "[ stretch | repeat | round | space ]{1,2}", "stretch") \
 X(user_select, "user-select", N, 0, ENUM, F1(user_select), "auto|text|none|contain|all", "auto") \
 X(resize, "resize", N, A, ENUM, F1(resize), "none|both|horizontal|vertical|block|inline", "none") \
 X(appearance, "appearance", N, L, ENUM, F1(appearance), "none|auto|textfield|menulist-button|searchfield|textarea|push-button|button|checkbox|radio|menulist|listbox|meter|progress-bar", "none") \
 X(touch_action, "touch-action", N, 0, CUSTOM, F1(touch_action), "auto | none | manipulation | pan-x || pan-y || pinch-zoom", "auto") \
 X(will_change, "will-change", N, A, CUSTOM, F1(will_change), "auto | <ident>#", "auto") \
 \
 X(flex_direction, "flex-direction", N, L, ENUM, F1(flex_dir), "row|row-reverse|column|column-reverse", "row") \
 X(flex_wrap, "flex-wrap", N, L, CUSTOM, F2(flex_wrap, flex_balance), "nowrap | [ wrap | wrap-reverse ] || balance", "nowrap") \
 X(flex_line_count, "flex-line-count", N, L, INT, F1(flex_lines), "<int1>", "1") \
 X(flex_grow, "flex-grow", N, L, NUM, F1(flex_grow), "<num+>", "0") \
 X(flex_shrink, "flex-shrink", N, L, NUM, F1(flex_shrink), "<num+>", "1") \
 X(flex_basis, "flex-basis", N, L, LEN, F1(flex_basis), "content|<basis-calc-size>|<size>", "auto") \
 X(order, "order", N, L, INT, F1(order), "<int>", "0") \
 X(align_items, "align-items", N, L, CUSTOM, F1(align_items), "stretch | [ first | last ]? baseline | " CSS_ALIGN_POS " ]", "normal") \
 X(align_self, "align-self", N, L, CUSTOM, F1(align_self), "auto | stretch | anchor-center | [ first | last ]? baseline | " CSS_ALIGN_POS " ]", "auto") \
 X(align_content, "align-content", N, L, CUSTOM, F1(align_content), "normal | [ first | last ]? baseline | space-between | space-around | space-evenly | stretch | [ unsafe | safe ]? [ center | start | end | flex-start | flex-end | flow-start | flow-end ]", "normal") \
 X(justify_items, "justify-items", N, L, CUSTOM, F2(justify_items, justify_legacy), "stretch | [ first | last ]? baseline | " CSS_ALIGN_POS " | left | right ] | legacy || [ left | right | center ]", "legacy") \
 X(justify_self, "justify-self", N, L, CUSTOM, F1(justify_self), "auto | stretch | anchor-center | [ first | last ]? baseline | " CSS_ALIGN_POS " | left | right ]", "auto") \
 X(justify_content, "justify-content", N, L, CUSTOM, F1(justify_content), "normal | space-between | space-around | space-evenly | stretch | [ unsafe | safe ]? [ center | start | end | flex-start | flex-end | flow-start | flow-end | left | right ]", "normal") \
 X(row_gap, "row-gap", N, L, LEN, F1(row_gap), "normal|<lp+>", "normal") \
 X(column_gap, "column-gap", N, L, LEN, F1(col_gap), "normal|<lp+>", "normal") \
 X(grid_template_rows, "grid-template-rows", N|P, L, CUSTOM, F1(grid_rows), "<grid-template>", "none") \
 X(grid_template_columns, "grid-template-columns", N|P, L, CUSTOM, F1(grid_cols), "<grid-template>", "none") \
 X(grid_template_areas, "grid-template-areas", N|P, L, CUSTOM, F4(areas, nareas, area_rows, area_cols), "none | <string>+", "none") \
 X(grid_auto_rows, "grid-auto-rows", N|P, L, CUSTOM, F2(auto_rows, nauto_rows), "<track-size>+", "auto") \
 X(grid_auto_columns, "grid-auto-columns", N|P, L, CUSTOM, F2(auto_cols, nauto_cols), "<track-size>+", "auto") \
 X(grid_auto_flow, "grid-auto-flow", N, L, CUSTOM, F1(grid_flow), "[ row | column ] || dense", "row") \
 X(grid_lanes_direction, "grid-lanes-direction", N, L, CUSTOM, F1(lanes_dir), "normal | [ row | column ] [ fill-reverse track-reverse? | track-reverse fill-reverse? ]?", "normal") \
 X(grid_lanes_pack, "grid-lanes-pack", N, L, ENUM, F1(lanes_pack), "normal|dense", "normal") \
 X(fit_tolerance, "fit-tolerance", N|P, L, CUSTOM, F1(fit_tolerance), "normal|infinite|<lp+>", "normal") \
 X(grid_row_start, "grid-row-start", N, L, CUSTOM, F1(row_start), "<grid-line>", "auto") \
 X(grid_row_end, "grid-row-end", N, L, CUSTOM, F1(row_end), "<grid-line>", "auto") \
 X(grid_column_start, "grid-column-start", N, L, CUSTOM, F1(col_start), "<grid-line>", "auto") \
 X(grid_column_end, "grid-column-end", N, L, CUSTOM, F1(col_end), "<grid-line>", "auto") \
 \
 X(table_layout, "table-layout", N, L, ENUM, F1(table_layout), "auto|fixed", "auto") \
 X(column_count, "column-count", N, L, CUSTOM, F1(col_count), "auto|<int1>", "auto") \
 X(column_width, "column-width", N, L, LEN, F1(col_width), "auto|<length+>", "auto") \
 X(column_rule_width, "column-rule-width", N, A, PX, F1(col_rule_w), "<line-width>", "medium") \
 X(column_rule_style, "column-rule-style", N, A, ENUM, F1(col_rule_s), CSS_BORDER_STYLES, "none") \
 X(column_rule_color, "column-rule-color", N, A, COLOR, F1(col_rule_c), "<color>", "currentcolor") \
 X(column_span, "column-span", N, L, ENUM, F1(col_span_all), "none|all", "none") \
 X(column_fill, "column-fill", N, L, ENUM, F1(col_fill), "balance|auto", "balance") \
 X(break_before, "break-before", N, L, ENUM, F1(break_before), "auto|avoid|avoid-page|page|left|right|recto|verso|avoid-column|column", "auto") \
 X(break_after, "break-after", N, L, ENUM, F1(break_after), "auto|avoid|avoid-page|page|left|right|recto|verso|avoid-column|column", "auto") \
 X(break_inside, "break-inside", N, L, ENUM, F1(break_inside), "auto|avoid|avoid-page|avoid-column", "auto") \
 X(content, "content", N|P, T, CUSTOM, F1(content), "normal | none | [ <image> | <string> | open-quote | close-quote | no-open-quote | no-close-quote | <counter> ]+ [ / [ <string> | <counter> ]+ ]?", "normal") \
 X(counter_reset, "counter-reset", N|P, T, CUSTOM, F2(cnt_reset, ncnt_reset), "none | [ [ <ident-not-none> | reversed( <ident-not-none> ) ] <int>? ]+", "none") \
 X(counter_increment, "counter-increment", N|P, T, CUSTOM, F2(cnt_inc, ncnt_inc), "none | [ <ident-not-none> <int>? ]+", "none") \
 X(counter_set, "counter-set", N|P, T, CUSTOM, F2(cnt_set, ncnt_set), "none | [ <ident-not-none> <int>? ]+", "none") \
 X(line_clamp, "-webkit-line-clamp", N, L, CUSTOM, F1(line_clamp), "none | <int1>", "none") \
 X(box_orient, "-webkit-box-orient", N, L, ENUM, F1(box_orient), "inline-axis|block-axis|horizontal|vertical", "inline-axis") \
 \
 X(fill, "fill", I|P, A, CUSTOM, F3(fill_kind, fill, fill_url), "none | context-fill | context-stroke | <url> [ none | <color> ]? | <color>", "black") \
 X(stroke, "stroke", I|P, A, CUSTOM, F3(stroke_kind, stroke, stroke_url), "none | context-fill | context-stroke | <url> [ none | <color> ]? | <color>", "none") \
 X(fill_opacity, "fill-opacity", I, A, CUSTOM, F1(fill_opacity), "<alpha>", "1") \
 X(stroke_opacity, "stroke-opacity", I, A, CUSTOM, F1(stroke_opacity), "<alpha>", "1") \
 X(fill_rule, "fill-rule", I, A, ENUM, F1(fill_rule), "nonzero|evenodd", "nonzero") \
 X(clip_rule, "clip-rule", I, A, ENUM, F1(clip_rule), "nonzero|evenodd", "nonzero") \
 X(stroke_linecap, "stroke-linecap", I, A, ENUM, F1(stroke_cap), "butt|round|square", "butt") \
 X(stroke_linejoin, "stroke-linejoin", I, A, ENUM, F1(stroke_join), "miter|round|bevel", "miter") \
 X(text_anchor, "text-anchor", I, A, ENUM, F1(text_anchor), "start|middle|end", "start") \
 X(dominant_baseline, "dominant-baseline", I, A, ENUM, F1(dominant_baseline), "auto|text-bottom|alphabetic|ideographic|middle|central|mathematical|hanging|text-top|use-script|no-change|reset-size|text-after-edge|text-before-edge", "auto") \
 X(stroke_width, "stroke-width", I, A, LEN, F1(stroke_width), "<svg-lp+>", "1px") \
 X(stroke_dashoffset, "stroke-dashoffset", I, A, LEN, F1(stroke_dashoff), "<svg-lp>", "0px") \
 X(stroke_miterlimit, "stroke-miterlimit", I, A, NUM, F1(stroke_miter), "<num+>", "4") \
 X(stroke_dasharray, "stroke-dasharray", I|P, A, CUSTOM, F2(stroke_dash, nstroke_dash), "none | [ <svg-lp+>+ ]#", "none") \
 X(stop_color, "stop-color", N, A, COLOR, F1(stop_color), "<color>", "black") \
 X(stop_opacity, "stop-opacity", N, A, CUSTOM, F1(stop_opacity), "<alpha>", "1") \
 X(flood_color, "flood-color", N, A, COLOR, F1(flood_color), "<color>", "black") \
 X(flood_opacity, "flood-opacity", N, A, CUSTOM, F1(flood_opacity), "<alpha>", "1") \
 \
 X(scroll_behavior, "scroll-behavior", N, 0, ENUM, F1(scroll_behavior), "auto|smooth", "auto") \
 X(overscroll_behavior_x, "overscroll-behavior-x", N, 0, ENUM, F1(overscroll_x), "auto|contain|none", "auto") \
 X(overscroll_behavior_y, "overscroll-behavior-y", N, 0, ENUM, F1(overscroll_y), "auto|contain|none", "auto") \
 X(scroll_snap_type, "scroll-snap-type", N, L, CUSTOM, F1(scroll_snap_type), "none | [ x | y | block | inline | both ] [ mandatory | proximity ]?", "none") \
 X(scroll_snap_align, "scroll-snap-align", N, L, CUSTOM, F1(scroll_snap_align), "[ none | start | end | center ]{1,2}", "none") \
 X(scrollbar_width, "scrollbar-width", N, L, ENUM, F1(scrollbar_width), "auto|thin|none", "auto") \
 X(scrollbar_gutter, "scrollbar-gutter", N, L, CUSTOM, F1(scrollbar_gutter), "auto | stable && both-edges?", "auto") \
 X(overflow_anchor, "overflow-anchor", N, 0, ENUM, F1(overflow_anchor), "auto|none", "auto") \
 X(scroll_margin_top, "scroll-margin-top", N, 0, LEN, F1(scroll_margin[0]), "<length>", "0px") \
 X(scroll_margin_right, "scroll-margin-right", N, 0, LEN, F1(scroll_margin[1]), "<length>", "0px") \
 X(scroll_margin_bottom, "scroll-margin-bottom", N, 0, LEN, F1(scroll_margin[2]), "<length>", "0px") \
 X(scroll_margin_left, "scroll-margin-left", N, 0, LEN, F1(scroll_margin[3]), "<length>", "0px") \
 X(scroll_padding_top, "scroll-padding-top", N, 0, LEN, F1(scroll_padding[0]), "auto|<lp+>", "auto") \
 X(scroll_padding_right, "scroll-padding-right", N, 0, LEN, F1(scroll_padding[1]), "auto|<lp+>", "auto") \
 X(scroll_padding_bottom, "scroll-padding-bottom", N, 0, LEN, F1(scroll_padding[2]), "auto|<lp+>", "auto") \
 X(scroll_padding_left, "scroll-padding-left", N, 0, LEN, F1(scroll_padding[3]), "auto|<lp+>", "auto") \
 \
 X(overlay, "overlay", N, T, ENUM, F1(overlay), "none|auto", "none") \
 X(container_type, "container-type", N, L, CUSTOM, F2(container_type, container_scrolls), "normal | [ [ size | inline-size ] || scroll-state ]", "normal") \
 X(container_name, "container-name", N|P, 0, CUSTOM, F2(container_names, ncontainer_names), "none | <container-ident>+", "none") \
 X(transition_property, "transition-property", N|P, 0, CUSTOM, F2(transitions, ntransitions), "none | [ all | <ident> ]#", "all") \
 X(transition_duration, "transition-duration", N|P, 0, CUSTOM, F0, "<time+>#", "0s") \
 X(transition_timing_function, "transition-timing-function", N|P, 0, CUSTOM, F0, "<easing>#", "ease") \
 X(transition_delay, "transition-delay", N|P, 0, CUSTOM, F0, "<time>#", "0s") \
 X(transition_behavior, "transition-behavior", N|P, 0, CUSTOM, F0, "[ normal | allow-discrete ]#", "normal") \
 X(animation_name, "animation-name", N|P, 0, CUSTOM, F2(animations, nanimations), "[ none | <string> | <ident> ]#", "none") \
 X(animation_duration, "animation-duration", N|P, 0, CUSTOM, F0, "[ auto | <time+> ]#", "0s") \
 X(animation_timing_function, "animation-timing-function", N|P, 0, CUSTOM, F0, "<easing>#", "ease") \
 X(animation_delay, "animation-delay", N|P, 0, CUSTOM, F0, "<time>#", "0s") \
 X(animation_iteration_count, "animation-iteration-count", N|P, 0, CUSTOM, F0, "[ infinite | <num+> ]#", "1") \
 X(animation_direction, "animation-direction", N|P, 0, CUSTOM, F0, "[ normal | reverse | alternate | alternate-reverse ]#", "normal") \
 X(animation_fill_mode, "animation-fill-mode", N|P, 0, CUSTOM, F0, "[ none | forwards | backwards | both ]#", "none") \
 X(animation_play_state, "animation-play-state", N|P, 0, CUSTOM, F0, "[ running | paused ]#", "running") \
 X(animation_composition, "animation-composition", N|P, 0, CUSTOM, F0, "[ replace | add | accumulate ]#", "replace") \
 \
 X(font_optical_sizing, "font-optical-sizing", I, L, TEXT, F0, "auto|none", "auto") \
 X(font_size_adjust, "font-size-adjust", I, L, TEXT, F0, "none | [ ex-height | cap-height | ch-width | ic-width | ic-height ]? [ from-font | <num+> ]", "none") \
 X(font_palette, "font-palette", I, A, TEXT, F0, "<palette>", "normal") \
 X(text_emphasis_style, "text-emphasis-style", I, L, TEXT, F0, "none | [ filled | open ] || [ dot | circle | double-circle | triangle | sesame ] | <string>", "none") \
 X(text_emphasis_color, "text-emphasis-color", I, A, TEXT, F0, "<color>", "currentcolor") \
 X(text_emphasis_position, "text-emphasis-position", I, L, TEXT, F0, "auto | [ over | under ] && [ right | left ]?", "auto") \
 X(text_underline_position, "text-underline-position", I, A, TEXT, F0, "auto | [ from-font | under ] || [ left | right ]", "auto") \
 X(text_decoration_skip_ink, "text-decoration-skip-ink", I, A, TEXT, F0, "auto|none|all", "auto") \
 X(text_decoration_inset, "text-decoration-inset", N, A, TEXT, F0, "auto | <lp>{1,2}", "0px") \
 X(zoom, "zoom", N, L, TEXT, F0, "normal | <num+> | <pct+>", "1") \
 X(hyphenate_character, "hyphenate-character", I, L, TEXT, F0, "auto | <string>", "auto") \
 X(ruby_align, "ruby-align", I, L, TEXT, F0, "space-around|start|center|space-between", "space-around") \
 X(ruby_position, "ruby-position", I, L, TEXT, F0, "alternate | [ over | under ]", "alternate") \
 X(text_stroke_width, "-webkit-text-stroke-width", I, A, TEXT, F0, "<line-width>", "0px") \
 X(text_stroke_color, "-webkit-text-stroke-color", I, A, TEXT, F0, "<color>", "currentcolor") \
 X(text_security, "-webkit-text-security", I, A, TEXT, F0, "none|circle|disc|square", "none") \
 X(text_size_adjust, "-webkit-text-size-adjust", I, 0, TEXT, F0, "auto | none | <pct+>", "auto") \
 X(font_smoothing, "-webkit-font-smoothing", I, A, TEXT, F0, "auto|none|antialiased|subpixel-antialiased", "auto") \
 X(tap_highlight_color, "-webkit-tap-highlight-color", I, 0, TEXT, F0, "<color>", "rgba(0, 0, 0, 0.18)") \
 X(print_color_adjust, "print-color-adjust", I, A, ENUM, F1(print_color_adjust), "economy|exact", "economy") \
 X(forced_color_adjust, "forced-color-adjust", I, A, TEXT, F0, "auto|none|preserve-parent-color", "auto") \
 X(scrollbar_color, "scrollbar-color", I, A, TEXT, F0, "auto | <color>{2}", "auto") \
 X(paint_order, "paint-order", I, A, TEXT, F0, "normal | [ fill || stroke || markers ]", "normal") \
 X(shape_rendering, "shape-rendering", I, A, TEXT, F0, "auto|optimizespeed|crispedges|geometricprecision", "auto") \
 X(color_interpolation, "color-interpolation", I, A, TEXT, F0, "srgb|auto|linearrgb", "srgb") \
 X(color_interpolation_filters, "color-interpolation-filters", I, A, TEXT, F0, "linearrgb|auto|srgb", "linearrgb") \
 X(marker_start, "marker-start", I, A, TEXT, F0, "none | <url>", "none") \
 X(marker_mid, "marker-mid", I, A, TEXT, F0, "none | <url>", "none") \
 X(marker_end, "marker-end", I, A, TEXT, F0, "none | <url>", "none") \
 X(vector_effect, "vector-effect", N, A, TEXT, F0, "none|non-scaling-stroke", "none") \
 X(mask_type, "mask-type", N, A, TEXT, F0, "luminance|alpha", "luminance") \
 X(lighting_color, "lighting-color", N, A, TEXT, F0, "<color>", "white") \
 X(alignment_baseline, "alignment-baseline", N, L, TEXT, F0, "baseline|text-bottom|alphabetic|ideographic|middle|central|mathematical|hanging|text-top|before-edge|after-edge|text-before-edge|text-after-edge", "baseline") \
 X(baseline_shift, "baseline-shift", N, L, TEXT, F0, "baseline | sub | super | top | center | bottom | <lp>", "baseline") \
 X(baseline_source, "baseline-source", N, L, TEXT, F0, "auto|first|last", "auto") \
 X(svg_x, "x", N, L, TEXT, F0, "<svg-lp>", "0px") \
 X(svg_y, "y", N, L, TEXT, F0, "<svg-lp>", "0px") \
 X(svg_cx, "cx", N, L, TEXT, F0, "<svg-lp>", "0px") \
 X(svg_cy, "cy", N, L, TEXT, F0, "<svg-lp>", "0px") \
 X(svg_r, "r", N, L, TEXT, F0, "<svg-lp+>", "0px") \
 X(svg_rx, "rx", N, L, TEXT, F0, "auto | <svg-lp+>", "auto") \
 X(svg_ry, "ry", N, L, TEXT, F0, "auto | <svg-lp+>", "auto") \
 X(svg_d, "d", N, L, TEXT, F0, "none | path( <string> )", "none") \
 X(offset_path, "offset-path", N, A, TEXT, F0, "none | [ <ray> | <url> | <basic-shape> ] || [ border-box | padding-box | content-box | margin-box | fill-box | stroke-box | view-box ]", "none") \
 X(offset_distance, "offset-distance", N, A, LEN, F1(offset_distance), "<lp>", "0px") \
 X(offset_position, "offset-position", N, A, TEXT, F0, "normal | auto | <position>", "normal") \
 X(offset_anchor, "offset-anchor", N, A, TEXT, F0, "auto | <position>", "auto") \
 X(offset_rotate, "offset-rotate", N, A, TEXT, F0, "[ auto | reverse ] || <angle>", "auto") \
 X(corner_top_left_shape, "corner-top-left-shape", N, A, CUSTOM, F1(corner[0]), "round | scoop | bevel | notch | square | squircle | superellipse( [ infinity | -infinity | <num> ] )", "round") \
 X(corner_top_right_shape, "corner-top-right-shape", N, A, CUSTOM, F1(corner[1]), "round | scoop | bevel | notch | square | squircle | superellipse( [ infinity | -infinity | <num> ] )", "round") \
 X(corner_bottom_right_shape, "corner-bottom-right-shape", N, A, CUSTOM, F1(corner[2]), "round | scoop | bevel | notch | square | squircle | superellipse( [ infinity | -infinity | <num> ] )", "round") \
 X(corner_bottom_left_shape, "corner-bottom-left-shape", N, A, CUSTOM, F1(corner[3]), "round | scoop | bevel | notch | square | squircle | superellipse( [ infinity | -infinity | <num> ] )", "round") \
 X(scroll_snap_stop, "scroll-snap-stop", N, 0, ENUM, F1(scroll_snap_stop), "normal|always", "normal") \
 X(object_view_box, "object-view-box", N, L, TEXT, F0, "none | inset( <lp>{1,4} [ round <radii> ]? ) | rect( [ auto | <lp> ]{4} [ round <radii> ]? ) | xywh( [ <lp>{2} <lp+>{2} ] [ round <radii> ]? )", "none") \
 X(border_shape, "border-shape", N, A, TEXT, F0, "none | [ <basic-shape> [ margin-box | border-box | padding-box | content-box | half-border-box | fill-box | stroke-box | view-box ]? ] [ <basic-shape> [ margin-box | border-box | padding-box | content-box | half-border-box | fill-box | stroke-box | view-box ]? ]?", "none") \
 X(shape_outside, "shape-outside", N, L, TEXT, F0, "none | <image> | <basic-shape> || [ margin-box | border-box | padding-box | content-box | half-border-box ]", "none") \
 X(shape_margin, "shape-margin", N, L, TEXT, F0, "<lp+>", "0px") \
 X(shape_image_threshold, "shape-image-threshold", N, L, TEXT, F0, "<alpha>", "0") \
 X(contain_intrinsic_width, "contain-intrinsic-width", N, L, TEXT, F0, "[ auto? [ none | <length+> ] ]", "none") \
 X(contain_intrinsic_height, "contain-intrinsic-height", N, L, TEXT, F0, "[ auto? [ none | <length+> ] ]", "none") \
 X(overflow_clip_margin, "overflow-clip-margin", N, A, TEXT, F0, "[ content-box | padding-box | border-box ] || <length>", "0px") \
 X(box_decoration_break, "box-decoration-break", N, L, TEXT, F0, "slice|clone", "slice") \
 X(max_lines, "max-lines", N, L, TEXT, F0, "<int1> || auto", "auto") \
 X(block_ellipsis, "block-ellipsis", I, L, TEXT, F0, "no-ellipsis | ellipsis | <string>", "no-ellipsis") \
 X(animation_timeline, "animation-timeline", N, 0, TEXT, F0, "[ auto | none | <dashed> | scroll( [ [ nearest | root | self ] || [ block | inline | x | y ] ]? ) | view( [ [ block | inline | x | y ] || [ auto | <lp> ]{1,2} ]? ) ]#", "auto") \
 X(animation_range_start, "animation-range-start", N, 0, TEXT, F0, "[ normal | <lp> | [ cover | contain | entry | exit | entry-crossing | exit-crossing | scroll ] <lp>? ]#", "normal") \
 X(animation_range_end, "animation-range-end", N, 0, TEXT, F0, "[ normal | <lp> | [ cover | contain | entry | exit | entry-crossing | exit-crossing | scroll ] <lp>? ]#", "normal") \
 X(scroll_timeline_name, "scroll-timeline-name", N, 0, TEXT, F0, "[ none | <dashed> ]#", "none") \
 X(scroll_timeline_axis, "scroll-timeline-axis", N, 0, TEXT, F0, "[ block | inline | x | y ]#", "block") \
 X(view_timeline_name, "view-timeline-name", N, 0, TEXT, F0, "[ none | <dashed> ]#", "none") \
 X(view_timeline_axis, "view-timeline-axis", N, 0, TEXT, F0, "[ block | inline | x | y ]#", "block") \
 X(view_timeline_inset, "view-timeline-inset", N, 0, TEXT, F0, "[ [ auto | <lp> ]{1,2} ]#", "auto") \
 X(timeline_scope, "timeline-scope", N, 0, TEXT, F0, "none | all | <dashed>#", "none") \
 X(anchor_name, "anchor-name", N, L, TEXT, F0, "none | <dashed>#", "none") \
 X(anchor_scope, "anchor-scope", N, L, TEXT, F0, "none | all | <dashed>#", "none") \
 X(position_anchor, "position-anchor", N, L, TEXT, F0, "normal | none | auto | <dashed>", "normal") \
 X(position_area, "position-area", N, L, TEXT, F0, "none | <area>", "none") \
 X(position_try_order, "position-try-order", N, L, TEXT, F0, "normal|most-width|most-height|most-block-size|most-inline-size", "normal") \
 X(position_try_fallbacks, "position-try-fallbacks", N, L, TEXT, F0, "none | <try>#", "none") \
 X(position_visibility, "position-visibility", N, L, TEXT, F0, "always | [ anchor-valid || anchor-visible || no-overflow ]", "anchor-visible") \
 X(interpolate_size, "interpolate-size", I, L, TEXT, F0, "numeric-only | allow-keywords", "numeric-only") \
 X(view_transition_name, "view-transition-name", N, L, TEXT, F0, "none | auto | match-element | <ident>", "none") \
 X(view_transition_class, "view-transition-class", N, 0, TEXT, F0, "none | <ident-not-none>+", "none") \
 X(continue_, "continue", N, L, TEXT, F0, "normal|collapse|discard|-webkit-legacy", "normal") \
 X(field_sizing, "field-sizing", N, L, TEXT, F0, "fixed|content", "fixed") \
 X(clip, "clip", N, A, TEXT, F0, "auto | rect( [ <length> | auto ] , [ <length> | auto ] , [ <length> | auto ] , [ <length> | auto ] ) | rect( [ <length> | auto ]{4} )", "auto") \
 X(page, "page", N, L, TEXT, F0, "auto | <ident>", "auto") \
 X(image_orientation, "image-orientation", I, L, TEXT, F0, "from-image|none", "from-image") \
 X(text_justify, "text-justify", I, L, TEXT, F0, "auto|none|inter-word|inter-character", "auto") \
 X(text_box_trim, "text-box-trim", N, L, TEXT, F0, "none|trim-start|trim-end|trim-both", "none") \
 X(text_box_edge, "text-box-edge", I, L, TEXT, F0, "auto | alphabetic | [ text | ideographic | ideographic-ink | cap | ex ] [ text | ideographic | ideographic-ink | alphabetic ]?", "auto") \
 X(text_orientation, "text-orientation", I, L, TEXT, F0, "mixed|upright|sideways", "mixed") \
 X(text_combine_upright, "text-combine-upright", I, L, TEXT, F0, "none|all", "none") \
 X(text_autospace, "text-autospace", I, L, TEXT, F0, "normal | auto | no-autospace | [ ideograph-alpha || ideograph-numeric || punctuation || [ insert | replace ] ]", "normal") \
 X(text_spacing_trim, "text-spacing-trim", I, L, TEXT, F0, "normal|auto|space-all|space-first|trim-start|trim-both|trim-all", "normal") \
 X(hanging_punctuation, "hanging-punctuation", I, L, TEXT, F0, "none | <hanging>", "none") \
 X(hyphenate_limit_chars, "hyphenate-limit-chars", I, L, TEXT, F0, "[ auto | <int0> ]{1,3}", "auto") \
 X(font_language_override, "font-language-override", I, L, TEXT, F0, "normal | <string>", "normal") \
 X(font_synthesis_position, "font-synthesis-position", I, L, TEXT, F0, "auto|none", "auto") \
 X(font_variant_emoji, "font-variant-emoji", I, L, TEXT, F0, "normal|text|emoji|unicode", "normal") \
 X(font_variant_alternates, "font-variant-alternates", I, L, TEXT, F0, "normal | stylistic( <ident> ) || historical-forms || styleset( <ident># ) || character-variant( <ident># ) || swash( <ident> ) || ornaments( <ident> ) || annotation( <ident> )", "normal")
// clang-format on

// clang-format off
#define CSS_LOGICALS(X) \
 X(margin_block_start, "margin-block-start", margin_top, 0) X(margin_inline_end, "margin-inline-end", margin_top, 1) \
 X(margin_block_end, "margin-block-end", margin_top, 2) X(margin_inline_start, "margin-inline-start", margin_top, 3) \
 X(padding_block_start, "padding-block-start", padding_top, 0) X(padding_inline_end, "padding-inline-end", padding_top, 1) \
 X(padding_block_end, "padding-block-end", padding_top, 2) X(padding_inline_start, "padding-inline-start", padding_top, 3) \
 X(inset_block_start, "inset-block-start", top, 0) X(inset_inline_end, "inset-inline-end", top, 1) \
 X(inset_block_end, "inset-block-end", top, 2) X(inset_inline_start, "inset-inline-start", top, 3) \
 X(border_block_start_width, "border-block-start-width", border_top_width, 0) X(border_inline_end_width, "border-inline-end-width", border_top_width, 1) \
 X(border_block_end_width, "border-block-end-width", border_top_width, 2) X(border_inline_start_width, "border-inline-start-width", border_top_width, 3) \
 X(border_block_start_style, "border-block-start-style", border_top_style, 0) X(border_inline_end_style, "border-inline-end-style", border_top_style, 1) \
 X(border_block_end_style, "border-block-end-style", border_top_style, 2) X(border_inline_start_style, "border-inline-start-style", border_top_style, 3) \
 X(border_block_start_color, "border-block-start-color", border_top_color, 0) X(border_inline_end_color, "border-inline-end-color", border_top_color, 1) \
 X(border_block_end_color, "border-block-end-color", border_top_color, 2) X(border_inline_start_color, "border-inline-start-color", border_top_color, 3) \
 X(scroll_margin_block_start, "scroll-margin-block-start", scroll_margin_top, 0) X(scroll_margin_inline_end, "scroll-margin-inline-end", scroll_margin_top, 1) \
 X(scroll_margin_block_end, "scroll-margin-block-end", scroll_margin_top, 2) X(scroll_margin_inline_start, "scroll-margin-inline-start", scroll_margin_top, 3) \
 X(scroll_padding_block_start, "scroll-padding-block-start", scroll_padding_top, 0) X(scroll_padding_inline_end, "scroll-padding-inline-end", scroll_padding_top, 1) \
 X(scroll_padding_block_end, "scroll-padding-block-end", scroll_padding_top, 2) X(scroll_padding_inline_start, "scroll-padding-inline-start", scroll_padding_top, 3) \
 X(border_start_start_radius, "border-start-start-radius", border_top_left_radius, 0) X(border_start_end_radius, "border-start-end-radius", border_top_left_radius, 1) \
 X(border_end_end_radius, "border-end-end-radius", border_top_left_radius, 2) X(border_end_start_radius, "border-end-start-radius", border_top_left_radius, 3) \
 X(corner_start_start_shape, "corner-start-start-shape", corner_top_left_shape, 0) X(corner_start_end_shape, "corner-start-end-shape", corner_top_left_shape, 1) \
 X(corner_end_end_shape, "corner-end-end-shape", corner_top_left_shape, 2) X(corner_end_start_shape, "corner-end-start-shape", corner_top_left_shape, 3) \
 X(inline_size, "inline-size", width, 0) X(block_size, "block-size", width, 1) \
 X(min_inline_size, "min-inline-size", min_width, 0) X(min_block_size, "min-block-size", min_width, 1) \
 X(max_inline_size, "max-inline-size", max_width, 0) X(max_block_size, "max-block-size", max_width, 1) \
 X(overflow_inline, "overflow-inline", overflow_x, 0) X(overflow_block, "overflow-block", overflow_x, 1) \
 X(overscroll_behavior_inline, "overscroll-behavior-inline", overscroll_behavior_x, 0) X(overscroll_behavior_block, "overscroll-behavior-block", overscroll_behavior_x, 1) \
 X(contain_intrinsic_inline_size, "contain-intrinsic-inline-size", contain_intrinsic_width, 0) X(contain_intrinsic_block_size, "contain-intrinsic-block-size", contain_intrinsic_width, 1)
// clang-format on

#define CSS_P_(x) PROP_##x
// clang-format off
#define CSS_SHORTHANDS(X) \
 X(all, "all", SPEC, CSS_P_(color)) \
 X(margin, "margin", BOX4, CSS_P_(margin_top), CSS_P_(margin_right), CSS_P_(margin_bottom), CSS_P_(margin_left)) \
 X(padding, "padding", BOX4, CSS_P_(padding_top), CSS_P_(padding_right), CSS_P_(padding_bottom), CSS_P_(padding_left)) \
 X(inset, "inset", BOX4, CSS_P_(top), CSS_P_(right), CSS_P_(bottom), CSS_P_(left)) \
 X(scroll_margin, "scroll-margin", BOX4, CSS_P_(scroll_margin_top), CSS_P_(scroll_margin_right), CSS_P_(scroll_margin_bottom), CSS_P_(scroll_margin_left)) \
 X(scroll_padding, "scroll-padding", BOX4, CSS_P_(scroll_padding_top), CSS_P_(scroll_padding_right), CSS_P_(scroll_padding_bottom), CSS_P_(scroll_padding_left)) \
 X(border_width, "border-width", BOX4, CSS_P_(border_top_width), CSS_P_(border_right_width), CSS_P_(border_bottom_width), CSS_P_(border_left_width)) \
 X(border_style, "border-style", BOX4, CSS_P_(border_top_style), CSS_P_(border_right_style), CSS_P_(border_bottom_style), CSS_P_(border_left_style)) \
 X(border_color, "border-color", BOX4, CSS_P_(border_top_color), CSS_P_(border_right_color), CSS_P_(border_bottom_color), CSS_P_(border_left_color)) \
 X(margin_block, "margin-block", PAIR, CSS_P_(margin_block_start), CSS_P_(margin_block_end)) X(margin_inline, "margin-inline", PAIR, CSS_P_(margin_inline_start), CSS_P_(margin_inline_end)) \
 X(padding_block, "padding-block", PAIR, CSS_P_(padding_block_start), CSS_P_(padding_block_end)) X(padding_inline, "padding-inline", PAIR, CSS_P_(padding_inline_start), CSS_P_(padding_inline_end)) \
 X(inset_block, "inset-block", PAIR, CSS_P_(inset_block_start), CSS_P_(inset_block_end)) X(inset_inline, "inset-inline", PAIR, CSS_P_(inset_inline_start), CSS_P_(inset_inline_end)) \
 X(scroll_margin_block, "scroll-margin-block", PAIR, CSS_P_(scroll_margin_block_start), CSS_P_(scroll_margin_block_end)) \
 X(scroll_margin_inline, "scroll-margin-inline", PAIR, CSS_P_(scroll_margin_inline_start), CSS_P_(scroll_margin_inline_end)) \
 X(scroll_padding_block, "scroll-padding-block", PAIR, CSS_P_(scroll_padding_block_start), CSS_P_(scroll_padding_block_end)) \
 X(scroll_padding_inline, "scroll-padding-inline", PAIR, CSS_P_(scroll_padding_inline_start), CSS_P_(scroll_padding_inline_end)) \
 X(border_block_width, "border-block-width", PAIR, CSS_P_(border_block_start_width), CSS_P_(border_block_end_width)) \
 X(border_block_style, "border-block-style", PAIR, CSS_P_(border_block_start_style), CSS_P_(border_block_end_style)) \
 X(border_block_color, "border-block-color", PAIR, CSS_P_(border_block_start_color), CSS_P_(border_block_end_color)) \
 X(border_inline_width, "border-inline-width", PAIR, CSS_P_(border_inline_start_width), CSS_P_(border_inline_end_width)) \
 X(border_inline_style, "border-inline-style", PAIR, CSS_P_(border_inline_start_style), CSS_P_(border_inline_end_style)) \
 X(border_inline_color, "border-inline-color", PAIR, CSS_P_(border_inline_start_color), CSS_P_(border_inline_end_color)) \
 X(overflow, "overflow", PAIR, CSS_P_(overflow_x), CSS_P_(overflow_y)) \
 X(overscroll_behavior, "overscroll-behavior", PAIR, CSS_P_(overscroll_behavior_x), CSS_P_(overscroll_behavior_y)) \
 X(size, "size", PAIR, CSS_P_(width), CSS_P_(height)) X(min_size, "min-size", PAIR, CSS_P_(min_width), CSS_P_(min_height)) X(max_size, "max-size", PAIR, CSS_P_(max_width), CSS_P_(max_height)) \
 X(gap, "gap", PAIR, CSS_P_(row_gap), CSS_P_(column_gap)) \
 X(border_top, "border-top", ANY, CSS_P_(border_top_width), CSS_P_(border_top_style), CSS_P_(border_top_color)) \
 X(border_right, "border-right", ANY, CSS_P_(border_right_width), CSS_P_(border_right_style), CSS_P_(border_right_color)) \
 X(border_bottom, "border-bottom", ANY, CSS_P_(border_bottom_width), CSS_P_(border_bottom_style), CSS_P_(border_bottom_color)) \
 X(border_left, "border-left", ANY, CSS_P_(border_left_width), CSS_P_(border_left_style), CSS_P_(border_left_color)) \
 X(border_block_start, "border-block-start", ANY, CSS_P_(border_block_start_width), CSS_P_(border_block_start_style), CSS_P_(border_block_start_color)) \
 X(border_block_end, "border-block-end", ANY, CSS_P_(border_block_end_width), CSS_P_(border_block_end_style), CSS_P_(border_block_end_color)) \
 X(border_inline_start, "border-inline-start", ANY, CSS_P_(border_inline_start_width), CSS_P_(border_inline_start_style), CSS_P_(border_inline_start_color)) \
 X(border_inline_end, "border-inline-end", ANY, CSS_P_(border_inline_end_width), CSS_P_(border_inline_end_style), CSS_P_(border_inline_end_color)) \
 X(outline, "outline", ANY, CSS_P_(outline_width), CSS_P_(outline_style), CSS_P_(outline_color)) \
 X(text_emphasis, "text-emphasis", ANY, CSS_P_(text_emphasis_style), CSS_P_(text_emphasis_color)) \
 X(text_stroke, "-webkit-text-stroke", ANY, CSS_P_(text_stroke_width), CSS_P_(text_stroke_color)) \
 X(contain_intrinsic_size, "contain-intrinsic-size", PAIR, CSS_P_(contain_intrinsic_width), CSS_P_(contain_intrinsic_height)) \
 X(marker, "marker", SPEC, CSS_P_(marker_start), CSS_P_(marker_mid), CSS_P_(marker_end)) \
 X(column_rule, "column-rule", ANY, CSS_P_(column_rule_width), CSS_P_(column_rule_style), CSS_P_(column_rule_color)) \
 X(columns, "columns", ANY, CSS_P_(column_width), CSS_P_(column_count)) \
 X(flex_flow, "flex-flow", ANY, CSS_P_(flex_direction), CSS_P_(flex_wrap)) \
 X(text_decoration, "text-decoration", ANY, CSS_P_(text_decoration_line), CSS_P_(text_decoration_thickness), CSS_P_(text_decoration_style), CSS_P_(text_decoration_color)) \
 X(text_wrap, "text-wrap", ANY, CSS_P_(text_wrap_mode), CSS_P_(text_wrap_style)) \
 X(position_try, "position-try", SPEC, CSS_P_(position_try_order), CSS_P_(position_try_fallbacks)) \
 X(text_box, "text-box", SPEC, CSS_P_(text_box_trim), CSS_P_(text_box_edge)) \
 X(offset, "offset", SPEC, CSS_P_(offset_position), CSS_P_(offset_path), CSS_P_(offset_distance), CSS_P_(offset_rotate), CSS_P_(offset_anchor)) \
 X(line_clamp_, "line-clamp", SPEC, CSS_P_(max_lines), CSS_P_(block_ellipsis), CSS_P_(continue_)) \
 X(white_space, "white-space", SPEC, CSS_P_(white_space_collapse), CSS_P_(text_wrap_mode)) \
 X(border_block, "border-block", SPEC, CSS_P_(border_block_start_width), CSS_P_(border_block_start_style), CSS_P_(border_block_start_color), CSS_P_(border_block_end_width), CSS_P_(border_block_end_style), CSS_P_(border_block_end_color)) \
 X(border_inline, "border-inline", SPEC, CSS_P_(border_inline_start_width), CSS_P_(border_inline_start_style), CSS_P_(border_inline_start_color), CSS_P_(border_inline_end_width), CSS_P_(border_inline_end_style), CSS_P_(border_inline_end_color)) \
 X(border, "border", SPEC, CSS_P_(border_top_width), CSS_P_(border_right_width), CSS_P_(border_bottom_width), CSS_P_(border_left_width), CSS_P_(border_top_style), CSS_P_(border_right_style), CSS_P_(border_bottom_style), CSS_P_(border_left_style), \
   CSS_P_(border_top_color), CSS_P_(border_right_color), CSS_P_(border_bottom_color), CSS_P_(border_left_color), CSS_P_(border_image_source), CSS_P_(border_image_slice), CSS_P_(border_image_width), CSS_P_(border_image_outset), CSS_P_(border_image_repeat)) \
 X(border_radius, "border-radius", SPEC, CSS_P_(border_top_left_radius), CSS_P_(border_top_right_radius), CSS_P_(border_bottom_right_radius), CSS_P_(border_bottom_left_radius)) \
 X(corner_shape, "corner-shape", BOX4, CSS_P_(corner_top_left_shape), CSS_P_(corner_top_right_shape), CSS_P_(corner_bottom_right_shape), CSS_P_(corner_bottom_left_shape)) \
 X(corner, "corner", SPEC, CSS_P_(corner_top_left_shape), CSS_P_(corner_top_right_shape), CSS_P_(corner_bottom_right_shape), CSS_P_(corner_bottom_left_shape), CSS_P_(border_top_left_radius), CSS_P_(border_top_right_radius), CSS_P_(border_bottom_right_radius), CSS_P_(border_bottom_left_radius)) \
 X(corner_top_shape, "corner-top-shape", PAIR, CSS_P_(corner_top_left_shape), CSS_P_(corner_top_right_shape)) \
 X(border_top_radius, "border-top-radius", SPEC, CSS_P_(border_top_left_radius), CSS_P_(border_top_right_radius)) \
 X(corner_top, "corner-top", SPEC, CSS_P_(corner_top_left_shape), CSS_P_(corner_top_right_shape), CSS_P_(border_top_left_radius), CSS_P_(border_top_right_radius)) \
 X(corner_right_shape, "corner-right-shape", PAIR, CSS_P_(corner_top_right_shape), CSS_P_(corner_bottom_right_shape)) \
 X(border_right_radius, "border-right-radius", SPEC, CSS_P_(border_top_right_radius), CSS_P_(border_bottom_right_radius)) \
 X(corner_right, "corner-right", SPEC, CSS_P_(corner_top_right_shape), CSS_P_(corner_bottom_right_shape), CSS_P_(border_top_right_radius), CSS_P_(border_bottom_right_radius)) \
 X(corner_bottom_shape, "corner-bottom-shape", PAIR, CSS_P_(corner_bottom_left_shape), CSS_P_(corner_bottom_right_shape)) \
 X(border_bottom_radius, "border-bottom-radius", SPEC, CSS_P_(border_bottom_left_radius), CSS_P_(border_bottom_right_radius)) \
 X(corner_bottom, "corner-bottom", SPEC, CSS_P_(corner_bottom_left_shape), CSS_P_(corner_bottom_right_shape), CSS_P_(border_bottom_left_radius), CSS_P_(border_bottom_right_radius)) \
 X(corner_left_shape, "corner-left-shape", PAIR, CSS_P_(corner_top_left_shape), CSS_P_(corner_bottom_left_shape)) \
 X(border_left_radius, "border-left-radius", SPEC, CSS_P_(border_top_left_radius), CSS_P_(border_bottom_left_radius)) \
 X(corner_left, "corner-left", SPEC, CSS_P_(corner_top_left_shape), CSS_P_(corner_bottom_left_shape), CSS_P_(border_top_left_radius), CSS_P_(border_bottom_left_radius)) \
 X(corner_block_start_shape, "corner-block-start-shape", PAIR, CSS_P_(corner_start_start_shape), CSS_P_(corner_start_end_shape)) \
 X(border_block_start_radius, "border-block-start-radius", SPEC, CSS_P_(border_start_start_radius), CSS_P_(border_start_end_radius)) \
 X(corner_block_start, "corner-block-start", SPEC, CSS_P_(corner_start_start_shape), CSS_P_(corner_start_end_shape), CSS_P_(border_start_start_radius), CSS_P_(border_start_end_radius)) \
 X(corner_block_end_shape, "corner-block-end-shape", PAIR, CSS_P_(corner_end_start_shape), CSS_P_(corner_end_end_shape)) \
 X(border_block_end_radius, "border-block-end-radius", SPEC, CSS_P_(border_end_start_radius), CSS_P_(border_end_end_radius)) \
 X(corner_block_end, "corner-block-end", SPEC, CSS_P_(corner_end_start_shape), CSS_P_(corner_end_end_shape), CSS_P_(border_end_start_radius), CSS_P_(border_end_end_radius)) \
 X(corner_inline_start_shape, "corner-inline-start-shape", PAIR, CSS_P_(corner_start_start_shape), CSS_P_(corner_end_start_shape)) \
 X(border_inline_start_radius, "border-inline-start-radius", SPEC, CSS_P_(border_start_start_radius), CSS_P_(border_end_start_radius)) \
 X(corner_inline_start, "corner-inline-start", SPEC, CSS_P_(corner_start_start_shape), CSS_P_(corner_end_start_shape), CSS_P_(border_start_start_radius), CSS_P_(border_end_start_radius)) \
 X(corner_inline_end_shape, "corner-inline-end-shape", PAIR, CSS_P_(corner_start_end_shape), CSS_P_(corner_end_end_shape)) \
 X(border_inline_end_radius, "border-inline-end-radius", SPEC, CSS_P_(border_start_end_radius), CSS_P_(border_end_end_radius)) \
 X(corner_inline_end, "corner-inline-end", SPEC, CSS_P_(corner_start_end_shape), CSS_P_(corner_end_end_shape), CSS_P_(border_start_end_radius), CSS_P_(border_end_end_radius)) \
 X(border_image, "border-image", SPEC, CSS_P_(border_image_source), CSS_P_(border_image_slice), CSS_P_(border_image_width), CSS_P_(border_image_outset), CSS_P_(border_image_repeat)) \
 X(background, "background", SPEC, CSS_P_(background_image), CSS_P_(background_position_x), CSS_P_(background_position_y), CSS_P_(background_size), CSS_P_(background_repeat), CSS_P_(background_attachment), CSS_P_(background_origin), CSS_P_(background_clip), CSS_P_(background_color)) \
 X(background_position, "background-position", SPEC, CSS_P_(background_position_x), CSS_P_(background_position_y)) \
 X(mask, "mask", SPEC, CSS_P_(mask_image), CSS_P_(mask_position), CSS_P_(mask_size), CSS_P_(mask_repeat), CSS_P_(mask_origin), CSS_P_(mask_clip), CSS_P_(mask_composite), CSS_P_(mask_mode)) \
 X(font, "font", SPEC, CSS_P_(font_style), CSS_P_(font_variant_caps), CSS_P_(font_weight), CSS_P_(font_stretch), CSS_P_(font_size), CSS_P_(line_height), CSS_P_(font_family), \
   CSS_P_(font_variant_ligatures), CSS_P_(font_variant_numeric), CSS_P_(font_variant_east_asian), CSS_P_(font_variant_position), CSS_P_(font_kerning), CSS_P_(font_feature_settings), CSS_P_(font_variation_settings), \
   CSS_P_(font_variant_alternates), CSS_P_(font_variant_emoji), CSS_P_(font_language_override), CSS_P_(font_optical_sizing), CSS_P_(font_size_adjust)) \
 X(font_variant, "font-variant", SPEC, CSS_P_(font_variant_ligatures), CSS_P_(font_variant_caps), CSS_P_(font_variant_alternates), CSS_P_(font_variant_numeric), CSS_P_(font_variant_east_asian), CSS_P_(font_variant_position), CSS_P_(font_variant_emoji)) \
 X(text_spacing, "text-spacing", SPEC, CSS_P_(text_spacing_trim), CSS_P_(text_autospace)) \
 X(font_synthesis, "font-synthesis", SPEC, CSS_P_(font_synthesis_weight), CSS_P_(font_synthesis_style), CSS_P_(font_synthesis_small_caps), CSS_P_(font_synthesis_position)) \
 X(list_style, "list-style", SPEC, CSS_P_(list_style_position), CSS_P_(list_style_image), CSS_P_(list_style_type)) \
 X(flex, "flex", SPEC, CSS_P_(flex_grow), CSS_P_(flex_shrink), CSS_P_(flex_basis)) \
 X(place_content, "place-content", SPEC, CSS_P_(align_content), CSS_P_(justify_content)) \
 X(place_items, "place-items", SPEC, CSS_P_(align_items), CSS_P_(justify_items)) \
 X(place_self, "place-self", SPEC, CSS_P_(align_self), CSS_P_(justify_self)) \
 X(grid_row, "grid-row", SPEC, CSS_P_(grid_row_start), CSS_P_(grid_row_end)) \
 X(grid_column, "grid-column", SPEC, CSS_P_(grid_column_start), CSS_P_(grid_column_end)) \
 X(grid_area, "grid-area", SPEC, CSS_P_(grid_row_start), CSS_P_(grid_column_start), CSS_P_(grid_row_end), CSS_P_(grid_column_end)) \
 X(grid_template, "grid-template", SPEC, CSS_P_(grid_template_rows), CSS_P_(grid_template_columns), CSS_P_(grid_template_areas)) \
 X(grid, "grid", SPEC, CSS_P_(grid_template_rows), CSS_P_(grid_template_columns), CSS_P_(grid_template_areas), CSS_P_(grid_auto_rows), CSS_P_(grid_auto_columns), CSS_P_(grid_auto_flow)) \
 X(grid_lanes, "grid-lanes", SPEC, CSS_P_(grid_template_rows), CSS_P_(grid_template_columns), CSS_P_(grid_template_areas), CSS_P_(grid_lanes_direction)) \
 X(container, "container", SPEC, CSS_P_(container_name), CSS_P_(container_type)) \
 X(transition, "transition", SPEC, CSS_P_(transition_property), CSS_P_(transition_duration), CSS_P_(transition_timing_function), CSS_P_(transition_delay), CSS_P_(transition_behavior)) \
 X(animation, "animation", SPEC, CSS_P_(animation_duration), CSS_P_(animation_timing_function), CSS_P_(animation_delay), CSS_P_(animation_iteration_count), CSS_P_(animation_direction), CSS_P_(animation_fill_mode), CSS_P_(animation_play_state), CSS_P_(animation_name), CSS_P_(animation_timeline), CSS_P_(animation_range_start), CSS_P_(animation_range_end)) \
 X(animation_range, "animation-range", SPEC, CSS_P_(animation_range_start), CSS_P_(animation_range_end)) \
 X(scroll_timeline, "scroll-timeline", SPEC, CSS_P_(scroll_timeline_name), CSS_P_(scroll_timeline_axis)) \
 X(view_timeline, "view-timeline", SPEC, CSS_P_(view_timeline_name), CSS_P_(view_timeline_axis), CSS_P_(view_timeline_inset))
// clang-format on

enum {

#define X(id, ...) PROP_##id,
    CSS_LONGHANDS(X)
#undef X
        PROP_FIRST_LOGICAL,
    PROP_logical_base_ = PROP_FIRST_LOGICAL - 1,
#define X(id, ...) PROP_##id,
    CSS_LOGICALS(X)
#undef X
        PROP_LONGHANDS,
    PROP_shorthand_base_ = PROP_LONGHANDS - 1,
#define X(id, ...) PROP_##id,
    CSS_SHORTHANDS(X)
#undef X
        PROP_COUNT
};

// clang-format off
#define CSS_ALIASES(X) X("word-wrap", overflow_wrap) X("font-width", font_stretch) X("grid-gap", gap) X("grid-row-gap", row_gap) X("grid-column-gap", column_gap) \
 X("page-break-before", break_before) X("page-break-after", break_after) X("page-break-inside", break_inside) \
 X("-webkit-column-break-before", break_before) X("-webkit-column-break-after", break_after) X("-webkit-column-break-inside", break_inside) \
 X("-webkit-align-content", align_content) X("-webkit-align-items", align_items) X("-webkit-align-self", align_self) X("-webkit-justify-content", justify_content) \
 X("-webkit-flex", flex) X("-webkit-flex-basis", flex_basis) X("-webkit-flex-direction", flex_direction) X("-webkit-flex-flow", flex_flow) X("-webkit-flex-grow", flex_grow) \
 X("-webkit-flex-shrink", flex_shrink) X("-webkit-flex-wrap", flex_wrap) X("-webkit-order", order) \
 X("-webkit-animation", animation) X("-webkit-animation-delay", animation_delay) X("-webkit-animation-direction", animation_direction) X("-webkit-animation-duration", animation_duration) \
 X("-webkit-animation-fill-mode", animation_fill_mode) X("-webkit-animation-iteration-count", animation_iteration_count) X("-webkit-animation-name", animation_name) \
 X("-webkit-animation-play-state", animation_play_state) X("-webkit-animation-timing-function", animation_timing_function) \
 X("-webkit-transition", transition) X("-webkit-transition-delay", transition_delay) X("-webkit-transition-duration", transition_duration) \
 X("-webkit-transition-property", transition_property) X("-webkit-transition-timing-function", transition_timing_function) \
 X("-webkit-transform", transform) X("-webkit-transform-origin", transform_origin) X("-webkit-transform-style", transform_style) X("-webkit-perspective", perspective) \
 X("-webkit-perspective-origin", perspective_origin) X("-webkit-backface-visibility", backface_visibility) X("-webkit-filter", filter) X("-webkit-backdrop-filter", backdrop_filter) \
 X("-webkit-clip-path", clip_path) X("-webkit-mask", mask) X("-webkit-mask-image", mask_image) X("-webkit-mask-position", mask_position) X("-webkit-mask-size", mask_size) \
 X("-webkit-mask-repeat", mask_repeat) X("-webkit-mask-origin", mask_origin) X("-webkit-mask-clip", mask_clip) X("-webkit-opacity", opacity) \
 X("-webkit-background-clip", background_clip) X("-webkit-background-origin", background_origin) X("-webkit-background-size", background_size) \
 X("-webkit-border-radius", border_radius) X("-webkit-border-top-left-radius", border_top_left_radius) X("-webkit-border-top-right-radius", border_top_right_radius) \
 X("-webkit-border-bottom-left-radius", border_bottom_left_radius) X("-webkit-border-bottom-right-radius", border_bottom_right_radius) X("-webkit-border-image", border_image) \
 X("-webkit-box-shadow", box_shadow) X("-webkit-box-sizing", box_sizing) X("-webkit-appearance", appearance) X("-webkit-user-select", user_select) \
 X("-webkit-column-count", column_count) X("-webkit-column-gap", column_gap) X("-webkit-column-rule", column_rule) X("-webkit-column-rule-color", column_rule_color) \
 X("-webkit-column-rule-style", column_rule_style) X("-webkit-column-rule-width", column_rule_width) X("-webkit-column-span", column_span) X("-webkit-column-width", column_width) \
 X("-webkit-columns", columns) X("-webkit-font-feature-settings", font_feature_settings) X("-webkit-hyphens", hyphens) \
 X("-webkit-margin-start", margin_inline_start) X("-webkit-margin-end", margin_inline_end) X("-webkit-margin-before", margin_block_start) X("-webkit-margin-after", margin_block_end) \
 X("-webkit-padding-start", padding_inline_start) X("-webkit-padding-end", padding_inline_end) X("-webkit-padding-before", padding_block_start) X("-webkit-padding-after", padding_block_end) \
 X("text-size-adjust", text_size_adjust) X("-webkit-print-color-adjust", print_color_adjust) X("-webkit-box-decoration-break", box_decoration_break) \
 X("-webkit-text-emphasis", text_emphasis) X("-webkit-text-emphasis-color", text_emphasis_color) X("-webkit-text-emphasis-position", text_emphasis_position) \
 X("-webkit-text-emphasis-style", text_emphasis_style) X("-webkit-hyphenate-character", hyphenate_character) X("-webkit-shape-outside", shape_outside) \
 X("-webkit-shape-margin", shape_margin) X("-webkit-shape-image-threshold", shape_image_threshold) \
 X("-webkit-logical-width", inline_size) X("-webkit-logical-height", block_size)
// clang-format on
#endif
