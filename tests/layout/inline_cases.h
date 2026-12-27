{AT,
 Q "<div id=o style='width:100px'>XX XX <span id=a>XX</span></div>",
 {{"o", 0, 0, 100, 40}, {"a", 0, 20, 40, 20}}},
    {AT,
     Q "<div style='width:100px;white-space:nowrap'>XX XX <span id=a>XX</span></div>",
     {{"a", 120, 0, 40, 20}}},
    {AT,
     Q "<div>X <span id=a> X</span> <span id=b> </span><span id=c>X </span></div>",
     {{"a", 40, 0, 20, 20}, {"c", 80, 0, 20, 20}}},
    {AT,
     Q "<div id=o style='white-space:pre;width:10px'>X\nX\t<span id=a>X</span>\n</div>",
     {{"o", 0, 0, 10, 40}, {"a", 160, 20, 20, 20}}},
    {AT,
     Q
     "<div style='white-space:pre;tab-size:50px'>X\t<span id=a>X</span>\t<span id=b>X</span></div>",
     {{"a", 50, 0, 20, 20}, {"b", 100, 0, 20, 20}}},
    {AT,
     Q "<div id=o style='white-space:pre-line'>X  \n   X  <span id=a>X</span></div>",
     {{"o", 0, 0, 800, 40}, {"a", 40, 20, 20, 20}}},
    {AT,
     Q "<div id=o style='white-space:pre-wrap;width:60px'>XX   <span id=a>X</span></div>",
     {{"o", 0, 0, 60, 40}, {"a", 0, 20, 20, 20}}},
    {AT,
     Q "<div id=o style='white-space:break-spaces;width:60px'>XX    <span id=a>X</span></div>",
     {{"o", 0, 0, 60, 60}, {"a", 0, 40, 20, 20}}},
    {AT,
     Q
     "<div id=a style='width:50px;overflow-wrap:anywhere'>XXXXX</div><div id=b "
     "style='width:60px;word-break:break-all'>X XXX</div><div id=c style='width:50px'>XXXXX</div>",
     {{"a", 0, 0, 50, 60}, {"b", 0, 60, 60, 40}, {"c", 0, 100, 50, 20}}},
    {AT,
     Q "<div id=a style='width:min-content;overflow-wrap:anywhere'>XXX</div><div id=b "
       "style='width:min-content;overflow-wrap:break-word'>XXX</div>",
     {{"a", 0, 0, 20, 60}, {"b", 0, 60, 60, 20}}},
    {AT,
     Q
     "<div id=a style='width:60px'>XX&shy;XX</div><div id=b "
     "style='width:60px;hyphens:none'>XX&shy;XX</div><div id=c style='width:50px'>XX<wbr>XX</div>",
     {{"a", 0, 0, 60, 40}, {"b", 0, 40, 60, 20}, {"c", 0, 60, 50, 40}}},
    {AT,
     Q "<div lang=en style='width:180px;hyphens:auto'><div id=a>hyphenation</div>"
       "<div id=b style='hyphens:manual'>hyphenation</div><div id=c lang=xx>hyphenation</div>"
       "<div id=d>Hyphenation</div><div id=e style='hyphenate-limit-chars:12'>hyphenation</div>"
       "<div id=f>hyphen<b>ation</b></div><div id=g style='width:min-content'>hyphenation</div>"
       "<div id=h style='hyphenate-character:\"\"'>hyphenation</div></div>",
     {{"a", 0, 0, 180, 40},
      {"b", 0, 40, 180, 20},
      {"c", 0, 60, 180, 20},
      {"d", 0, 80, 180, 20},
      {"e", 0, 100, 180, 20},
      {"f", 0, 120, 180, 40},
      {"g", 0, 160, 100, 60},
      {"h", 0, 220, 180, 40}}},
    {AT,
     Q "<div style='width:160px;text-wrap:balance'>X X X <span id=a>X</span> X</div>",
     {{"a", 0, 20, 20, 20}}},
    {AT,
     Q "<div style='width:60px'><span>X</span><span id=a>X</span><span id=b>XX</span> X</div>",
     {{"a", 20, 0, 20, 20}, {"b", 40, 0, 40, 20}}},
    {AT,
     Q "<div id=o style='width:100px'>X<br><br><span id=a>X</span><br></div>",
     {{"o", 0, 0, 100, 60}, {"a", 0, 40, 20, 20}}},
    {AT,
     Q "<div id=a><span></span> </div><div id=b><span style='padding-left:1px'></span></div>",
     {{"a", 0, 0, 800, 0}, {"b", 0, 0, 800, 20}}},
    {AT,
     Q "<div style='width:100px;text-align:right'><span id=a>XX</span> </div><div "
       "style='width:100px;text-align:center'><span id=b>XX</span></div>",
     {{"a", 60, 0, 40, 20}, {"b", 30, 20, 40, 20}}},
    {AT,
     Q "<div style='width:100px;text-align:justify'>X <span id=a>X</span> <span id=b>XX</span> "
       "<span id=c>X</span></div>",
     {{"a", 80, 0, 20, 20}, {"b", 0, 20, 40, 20}, {"c", 60, 20, 20, 20}}},
    {AT,
     Q "<div style='width:100px;text-align:justify;text-align-last:end'>X <span id=a>X</span> "
       "<span id=b>XX</span></div>",
     {{"a", 80, 0, 20, 20}, {"b", 60, 20, 40, 20}}},
    {AT,
     Q "<div style='width:100px;text-indent:30px'><span id=a>XX</span> <span "
       "id=b>XX</span></div><div style='width:100px;text-indent:-10%'><span id=c>X</span></div>",
     {{"a", 30, 0, 40, 20}, {"b", 0, 20, 40, 20}, {"c", -10, 40, 20, 20}}},
    {AT,
     Q "<div style='letter-spacing:5px'><span id=a>XX</span><span id=b>X</span></div><div "
       "style='word-spacing:10px'>X <span id=c>X</span></div>",
     {{"a", 0, 0, 50, 20}, {"b", 50, 0, 25, 20}, {"c", 50, 20, 20, 20}}},
    {AT,
     Q "<div style='width:200px;direction:rtl'><span id=a>XX</span> <span id=b>X</span></div><div "
       "style='width:200px;direction:rtl;text-align:end'><span id=c>X</span></div>",
     {{"a", 120, 0, 40, 20}, {"b", 180, 0, 20, 20}, {"c", 0, 20, 20, 20}}},
    {AT,
     Q "<div style='width:200px;direction:rtl;text-indent:30px'><span id=a>X</span></div>",
     {{"a", 150, 0, 20, 20}}},
    {AT,
     Q "<div>X<bdo dir=rtl><span id=a>XX</span><span id=b>X</span></bdo><span id=c>X</span></div>",
     {{"b", 20, 0, 20, 20}, {"a", 40, 0, 40, 20}, {"c", 80, 0, 20, 20}}},
    {AT,
     Q "<div><bdo dir=rtl><span id=a style='padding-left:7px;margin-right:3px'>X</span><span "
       "id=b>X</span></bdo></div>",
     {{"b", 0, 0, 20, 20}, {"a", 20, 0, 27, 20}}},
    {AT,
     Q "<style>i{display:inline-block;width:10px;height:40px}</style><div id=o><i id=a></i><span "
       "id=b>X</span></div>",
     {{"o", 0, 0, 800, 44}, {"a", 0, 0, 10, 40}, {"b", 10, 24, 20, 20}}},
    {AT,
     Q "<style>i{display:inline-block;width:10px;height:40px;vertical-align:middle}</style><div "
       "id=o><i id=a></i><span id=b>X</span></div>",
     {{"o", 0, 0, 800, 40}, {"a", 0, 0, 10, 40}, {"b", 10, 12, 20, 20}}},
    {AT,
     Q "<style>i{display:inline-block;width:10px;height:40px;vertical-align:top}</style><div "
       "id=o><i id=a></i><span id=b>X</span></div>",
     {{"o", 0, 0, 800, 40}, {"b", 10, 0, 20, 20}}},
    {AT,
     Q "<style>i{display:inline-block;width:10px;height:40px;vertical-align:bottom}</style><div "
       "id=o><i id=a></i><span id=b>X</span></div>",
     {{"o", 0, 0, 800, 40}, {"b", 10, 20, 20, 20}}},
    {AT,
     Q "<style>i{display:inline-block;width:10px;height:40px;vertical-align:text-top}</style><div "
       "id=o><i id=a></i><span id=b>X</span></div>",
     {{"o", 0, 0, 800, 40}, {"b", 10, 0, 20, 20}}},
    {AT,
     Q "<style>i{display:inline-block;width:10px;height:40px;vertical-align:text-bottom}</"
       "style><div id=o><i id=a></i><span id=b>X</span></div>",
     {{"o", 0, 0, 800, 40}, {"b", 10, 20, 20, 20}}},
    {AT,
     Q
     "<div id=o><span id=a style='vertical-align:10px'>X</span><span id=b>X</span></div><div><span "
     "id=c style='vertical-align:-50%'>X</span><span id=d>X</span></div>",
     {{"o", 0, 0, 800, 30},
      {"a", 0, 0, 20, 20},
      {"b", 20, 10, 20, 20},
      {"c", 0, 40, 20, 20},
      {"d", 20, 30, 20, 20}}},
    {AT,
     Q "<div id=o><span id=a style='line-height:40px'>X</span></div><div id=p><span id=b "
       "style='font-size:40px'>X</span></div>",
     {{"o", 0, 0, 800, 40}, {"a", 0, 10, 20, 20}, {"p", 0, 40, 800, 26}, {"b", 0, 30, 40, 40}}},
    {AT,
     Q "<div id=o style='line-height:normal'>X</div><div id=p style='line-height:2'>X</div>",
     {{"o", 0, 0, 800, 20}, {"p", 0, 20, 800, 40}}},
    {AT,
     Q "<div id=o><div id=a style='display:inline-block'>X<br>X</div><span id=b>X</span></div>",
     {{"o", 0, 0, 800, 40}, {"a", 0, 0, 20, 40}, {"b", 20, 20, 20, 20}}},
    {AT,
     Q "<div id=o><div id=a style='display:inline-block;overflow:hidden'>X<br>X</div><span "
       "id=b>X</span></div>",
     {{"o", 0, 0, 800, 44}, {"a", 0, 0, 20, 40}, {"b", 20, 24, 20, 20}}},
    {AT,
     Q "<div id=o style='width:100px'>XX <div id=a "
       "style='display:inline-block;width:50px;height:10px;margin:5px'></div></div>",
     {{"o", 0, 0, 100, 44}, {"a", 5, 25, 50, 10}}},
    {AT,
     Q "<div id=o>X<span id=a style='padding:5px;border:1px solid;margin:3px'>X</span><span "
       "id=b>X</span></div>",
     {{"o", 0, 0, 800, 20}, {"a", 23, -6, 32, 32}, {"b", 58, 0, 20, 20}}},
    {AT,
     Q "<div id=o><span>X<div id=d>X</div><span id=b>X</span></span></div>",
     {{"o", 0, 0, 800, 60}, {"d", 0, 20, 800, 20}, {"b", 0, 40, 20, 20}}},
    {AT,
     Q "<div id=o><span><div id=d style='margin:10px 0'>X</div></span></div>",
     {{"o", 0, 10, 800, 20}, {"d", 0, 10, 800, 20}}},
    {AT,
     Q "<div id=o><span id=a style='display:contents'>X<span id=b>X</span></span><div "
       "id=c>X</div></div>",
     {{"o", 0, 0, 800, 40}, {"b", 20, 0, 20, 20}, {"c", 0, 20, 800, 20}}},
    {AT,
     Q "<div style='width:200px'><div style='float:left;width:50px;height:30px'></div><span "
       "id=a>X</span><br><span id=b>X</span><br><span id=c>X</span></div>",
     {{"a", 50, 0, 20, 20}, {"b", 50, 20, 20, 20}, {"c", 0, 40, 20, 20}}},
    {AT,
     Q "<div style='width:100px'><div style='float:left;width:50px;height:30px'></div><span "
       "id=a>XXX</span></div>",
     {{"a", 0, 30, 60, 20}}},
    {AT,
     Q "<div style='width:200px;text-align:center'><div "
       "style='float:left;width:50px;height:30px'></div><div "
       "style='float:right;width:30px;height:10px'></div><span id=a>X</span></div>",
     {{"a", 100, 0, 20, 20}}},
    {AT,
     Q "<div style='width:200px'><div style='float:left;width:50px;height:30px'></div><b>X<br "
       "clear=all></b><span id=a>X</span></div>",
     {{"a", 0, 30, 20, 20}}},
    {AT,
     Q "<div id=o "
       "style='display:-webkit-box;-webkit-box-orient:vertical;-webkit-line-clamp:2;overflow:"
       "hidden;width:60px'>X X X X X X</div>",
     {{"o", 0, 0, 60, 40}}},
    {AT,
     Q "<div id=o style='-webkit-box-orient:vertical;-webkit-line-clamp:2;overflow:hidden;"
       "width:60px'>X X X X X X</div>",
     {{"o", 0, 0, 60, 60}}},
    {AT,
     Q "<style>#a::before{content:'XX'}#a::after{content:attr(t)}</style><div><span id=a "
       "t=XXX>X</span></div>",
     {{"a", 0, 0, 120, 20}}},
    {AT,
     Q "<style>#o::first-letter{font-size:40px;line-height:40px}</style><div id=o>X<span "
       "id=a>X</span></div>",
     {{"o", 0, 0, 800, 40}, {"a", 40, 16, 20, 20}}},
    {AT,
     Q "<style>#o::first-letter{float:left;font-size:40px;line-height:40px}</style><div "
       "id=o>XX<br><span id=a>X</span><br><span id=b>X</span></div>",
     {{"o", 0, 0, 800, 60}, {"a", 40, 20, 20, 20}, {"b", 0, 40, 20, 20}}},
    {AT,
     Q "<style>#o::first-line{font-size:10px;line-height:10px}</style><div id=o "
       "style='width:60px'>X X X <span id=a>XX</span> X</div>",
     {{"o", 0, 0, 60, 50}, {"a", 0, 10, 40, 20}}},
    {AT,
     Q "<ul style='margin:0;padding:0 0 0 40px'><li id=a>X</li><li id=b "
       "style='list-style-position:inside'><span id=c>X</span></li></ul>",
     {{"a", 40, 0, 760, 20}, {"b", 40, 20, 760, 20}}},
