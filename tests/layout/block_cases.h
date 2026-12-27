{AT,
 Q "<div id=a>X</div><div id=b style='width:50%;margin:10px auto;padding:5px;border:1px "
   "solid'>X</div>",
 {{"a", 0, 0, 800, 20}, {"b", 194, 30, 412, 32}}},
    {AT,
     Q "<div id=a style='width:200px;padding:10px;box-sizing:border-box;height:5px'></div><div "
       "id=b style='margin-left:auto;width:100px;height:1px'></div>",
     {{"a", 0, 0, 200, 20}, {"b", 700, 20, 100, 1}}},
    {AT,
     Q "<div style='direction:rtl;width:400px'><div id=a style='width:100px;height:10px;margin:0 "
       "20px'></div></div>",
     {{"a", 280, 0, 100, 10}}},
    {AT,
     Q "<div id=a style='width:200px;max-width:150px;min-height:30px'></div><div id=b "
       "style='width:10px;min-width:50%;height:40px;max-height:12px'></div>",
     {{"a", 0, 0, 150, 30}, {"b", 0, 30, 400, 12}}},
    {AT,
     Q "<div id=a style='width:fit-content'>XX XXX</div><div id=b style='width:min-content'>XX "
       "XXX</div><div id=c style='width:max-content;margin-left:750px'>XX XXX</div>",
     {{"a", 0, 0, 120, 20}, {"b", 0, 20, 60, 40}, {"c", 750, 60, 120, 20}}},
    {AT,
     Q "<div style='height:20px;align-content:center'><div id=a style='height:50px'></div></div>"
       "<div style='height:20px;align-content:unsafe center'><div id=b "
       "style='height:50px'></div></div><div style='height:20px;align-content:end'><div id=c "
       "style='height:50px'></div></div><div style='height:50px;align-content:center'><div id=d "
       "style='height:20px'></div></div>",
     {{"a", 0, 0, 800, 50}, {"b", 0, 5, 800, 50}, {"c", 0, 40, 800, 50}, {"d", 0, 75, 800, 20}}},
    {AT,
     Q "<div style='margin:20px 0'><div id=a style='margin:30px 0;height:10px'></div></div><div "
       "id=b style='margin:10px 0;height:10px'></div>",
     {{"a", 0, 30, 800, 10}, {"b", 0, 70, 800, 10}}},
    {AT,
     Q "<div id=a style='height:10px;margin-bottom:30px'></div><div id=b "
       "style='margin-top:-20px;height:10px'></div>",
     {{"b", 0, 20, 800, 10}}},
    {AT,
     Q "<div style='height:10px;margin-bottom:10px'></div><div id=e style='margin:25px 0 "
       "15px'></div><div id=b style='margin-top:-5px;height:10px'></div>",
     {{"b", 0, 30, 800, 10}}},
    {AT,
     Q "<div id=o style='overflow:hidden'><div id=a style='margin:30px 0;height:10px'></div></div>",
     {{"o", 0, 0, 800, 70}, {"a", 0, 30, 800, 10}}},
    {AT,
     Q "<div id=o style='padding-top:1px'><div id=a style='margin:30px "
       "0;height:10px'></div></div><div id=b>X</div>",
     {{"o", 0, 0, 800, 41}, {"a", 0, 31, 800, 10}, {"b", 0, 71, 800, 20}}},
    {AT,
     Q "<div id=o style='height:50px'><div id=a style='margin:10px 0 "
       "80px;height:10px'></div></div><div id=b>X</div>",
     {{"o", 0, 10, 800, 50}, {"b", 0, 60, 800, 20}}},
    {AT,
     Q "<div id=o style='min-height:50px'><div "
       "style='margin-bottom:20px;height:50px'></div></div><div id=b>X</div>",
     {{"o", 0, 0, 800, 50}, {"b", 0, 70, 800, 20}}},
    {AT,
     "<!DOCTYPE html><body id=b style='margin:8px'><p id=p style='margin:16px 0;height:10px'>",
     {{"b", 8, 16, 784, 10}, {"p", 8, 16, 784, 10}}},
    {AT,
     Q
     "<div id=o style='width:200px'><div id=a style='float:left;width:60px;height:50px'></div><div "
     "id=b style='float:right;width:60px;height:30px'></div><div id=c "
     "style='float:left;width:100px;height:10px'></div><div id=t>X</div></div>",
     {{"o", 0, 0, 200, 20},
      {"a", 0, 0, 60, 50},
      {"b", 140, 0, 60, 30},
      {"c", 60, 30, 100, 10},
      {"t", 0, 0, 200, 20}}},
    {AT,
     Q "<div id=o style='width:200px;display:flow-root'><div id=a "
       "style='float:left;width:60px;height:50px'></div></div><div id=b>X</div>",
     {{"o", 0, 0, 200, 50}, {"b", 0, 50, 800, 20}}},
    {AT,
     Q "<div id=a style='float:left;width:60px;height:50px'></div><div id=b "
       "style='clear:left;margin-top:20px;height:10px'></div>",
     {{"a", 0, 0, 60, 50}, {"b", 0, 50, 800, 10}}},
    {AT,
     Q "<div style='height:10px;margin-bottom:10px'></div><div id=a "
       "style='float:left;width:60px;height:50px'></div><div id=b "
       "style='clear:both;margin-top:80px;height:10px'></div>",
     {{"a", 0, 20, 60, 50}, {"b", 0, 90, 800, 10}}},
    {AT,
     Q "<div id=a style='float:left;width:60px;height:50px'></div><div id=b "
       "style='overflow:hidden;height:10px'></div><div id=c "
       "style='overflow:hidden;width:760px;height:10px'></div>",
     {{"b", 60, 0, 740, 10}, {"c", 0, 50, 760, 10}}},
    {AT,
     Q "<div style='width:100px'><span id=s>XX</span><div id=a "
       "style='float:left;width:60px;height:10px'></div></div>",
     {{"a", 0, 0, 60, 10}, {"s", 60, 0, 40, 20}}},
    {AT,
     Q "<div style='width:100px'><span>XXX</span><div id=a "
       "style='float:left;width:60px;height:10px'></div></div>",
     {{"a", 0, 20, 60, 10}}},
    {AT,
     Q "<div id=a style='float:left'>XX XX</div><div style='width:70px'><div id=b "
       "style='float:left'>XX XX</div></div>",
     {{"a", 0, 0, 100, 20}, {"b", 0, 20, 70, 40}}},
    {AT,
     Q "<div id=o style='width:200px'><div style='margin-top:20px'><div id=f "
       "style='float:left;width:10px;height:10px'></div><div id=a "
       "style='margin-top:40px;height:5px'></div></div></div>",
     {{"o", 0, 40, 200, 5}, {"f", 0, 40, 10, 10}, {"a", 0, 40, 200, 5}}},
    {AT,
     Q "<div id=a style='height:200px'><div id=b style='height:50%;padding:10%'><div id=c "
       "style='height:50%'></div></div></div><div><div id=d style='height:50%'>X</div></div>",
     {{"b", 0, 0, 800, 260}, {"c", 80, 80, 640, 50}, {"d", 0, 200, 800, 20}}},
    {AT,
     "<style>body{margin:8px}</style><body id=b><div id=a style='height:50%'></div>",
     {{"b", 8, 8, 784, 584}, {"a", 8, 8, 784, 292}}},
    {AT,
     Q "<div id=a style='width:100px;aspect-ratio:2/1'></div><div id=b "
       "style='height:100px;aspect-ratio:2/1'></div><div id=c style='width:40px;aspect-ratio:2;'>X "
       "X X</div>",
     {{"a", 0, 0, 100, 50}, {"b", 0, 50, 200, 100}, {"c", 0, 150, 40, 60}}},
    {AT,
     Q "<div id=a style='width:100px;padding:10px;aspect-ratio:1;box-sizing:border-box'></div><div "
       "id=b style='width:100px;padding:10px;aspect-ratio:1'></div>",
     {{"a", 0, 0, 100, 100}, {"b", 0, 100, 120, 120}}},
    {AT,
     Q "<div style='position:relative;width:200px;height:100px;margin:10px;border:5px solid'><div "
       "id=a style='position:absolute;right:10px;bottom:0;width:20px;height:30px'></div><div id=b "
       "style='position:absolute;inset:10px'></div><div id=c "
       "style='position:absolute;inset:0;margin:auto;width:50px;height:20px'></div><div id=d "
       "style='position:absolute'>XX</div></div>",
     {{"a", 185, 85, 20, 30},
      {"b", 25, 25, 180, 80},
      {"c", 90, 55, 50, 20},
      {"d", 15, 15, 40, 20}}},
    {AT,
     Q "<div style='height:30px'></div>XX<span id=a style='position:absolute'>X</span><div "
       "style='position:relative;left:10px;top:5%' id=b>X</div><div id=c "
       "style='position:fixed;right:0;bottom:0'>XX X</div>",
     {{"a", 40, 30, 20, 20}, {"b", 10, 50, 800, 20}, {"c", 720, 580, 80, 20}}},
    {AT,
     Q "<div style='position:relative;width:100px;height:100px'><div id=a "
       "style='position:absolute;left:80px'>XX XX</div><div id=b "
       "style='position:absolute;left:20px;right:20px;margin-left:auto;margin-right:auto;width:"
       "200px;height:1px'></div><div id=c "
       "style='position:absolute;top:50%;left:50%;width:50%;height:50%'></div></div>",
     {{"a", 80, 0, 40, 40}, {"b", 20, 0, 200, 1}, {"c", 50, 50, 50, 50}}},
    {AT,
     Q "<span id=r style='position:relative'>XX<b id=a "
       "style='position:absolute;left:0;top:100%;width:100%;height:5px'></b></span>",
     {{"a", 0, 20, 40, 5}}},
    {AT,
     Q "X<div id=a>X</div>X<div style='display:contents'><div id=b>X</div></div>",
     {{"a", 0, 20, 800, 20}, {"b", 0, 60, 800, 20}}},
    {AT,
     Q "<span id=s>X<div id=a>X</div>X</span><div id=b>X</div>",
     {{"a", 0, 20, 800, 20}, {"b", 0, 60, 800, 20}}},
    {AT,
     Q "<span><div id=a style='margin:10px 0'>X</div></span><div id=b>X</div>",
     {{"a", 0, 10, 800, 20}, {"b", 0, 40, 800, 20}}},
    {AT,
     Q "<table cellspacing=0 cellpadding=0><tr><td id=a>X</table><div id=b>X</div>",
     {{"b", 0, 20, 800, 20}}},
    {AT,
     Q "<fieldset id=f style='margin:0;border:4px solid;padding:0'><legend id=l "
       "style='padding:0'>XX</legend><div id=c>X</div></fieldset>",
     {{"f", 0, 0, 800, 44}, {"l", 4, 0, 40, 20}, {"c", 4, 20, 792, 20}}},
    {AT,
     Q "<center><div id=a style='width:100px;height:1px'></div></center><div align=right><div id=b "
       "style='width:100px;height:1px'></div></div>",
     {{"a", 350, 0, 100, 1}, {"b", 700, 1, 100, 1}}},
    {AT,
     Q "<canvas id=a width=100 height=50 style='display:block'></canvas><canvas id=b width=100 "
       "height=50 style='display:block;width:50px'></canvas><canvas id=c width=100 height=50 "
       "style='display:block;max-height:10px'></canvas><canvas id=d width=100 height=50 "
       "style='display:block;width:50%;height:auto;margin:0 auto'></canvas>",
     {{"a", 0, 0, 100, 50}, {"b", 0, 50, 50, 25}, {"c", 0, 75, 20, 10}, {"d", 200, 85, 400, 200}}},
    {AT,
     Q "<div style='position:relative;width:200px;height:200px'><canvas id=a width=100 height=50 "
       "style='position:absolute;left:0;right:0;margin:auto'></canvas><canvas id=b width=100 "
       "height=50 style='position:absolute;inset:0;height:100%'></canvas></div>",
     {{"a", 50, 0, 100, 50}, {"b", 0, 0, 400, 200}}},
    {AT,
     Q "<div id=o style='display:grid;place-items:center;width:400px;height:26px'><svg id=a "
       "viewBox='0 0 104 26' style='width:auto;height:100%'></svg></div><div id=f "
       "style='float:left'><svg id=b viewBox='0 0 104 26' style='display:block'></svg></div>",
     {{"o", 0, 0, 400, 26}, {"a", 148, 0, 104, 26}, {"f", 0, 26, 0, 0}, {"b", 0, 26, 0, 0}}},
    {AT,
     Q "<div id=f style='float:left'><svg id=a viewBox='0 0 104 26' "
       "style='display:block;width:100%'></svg></div><div style='clear:left;display:flex;width:"
       "60px'><svg id=b width=100 height=25></svg><div id=c style='flex:none;width:40px'></div>"
       "</div>",
     {{"f", 0, 0, 300, 75}, {"a", 0, 0, 300, 75}, {"b", 0, 75, 20, 25}, {"c", 20, 75, 40, 25}}},
    {AT,
     Q "<div style='display:grid;width:140px;grid-template-columns:1fr 1fr'><div id=a style='width:"
       "100%;min-width:fit-content'>XX XX XX</div><div id=b>X</div></div><div id=c style='float:"
       "left'><div style='min-width:fit-content'>XX XX</div></div>",
     {{"a", 0, 0, 70, 60}, {"b", 70, 0, 70, 60}, {"c", 0, 60, 100, 20}}},
    {AT,
     Q "<div style='display:flex'><div id=a style='flex:none;display:grid;grid-template-columns:"
       "0fr'><div style='min-width:0'>XXX</div></div><div id=b style='flex:none;display:grid;grid-"
       "template-columns:0fr'>XXX</div><div id=c style='flex:none;display:grid;grid-template-"
       "columns:0.5fr'><div style='overflow:hidden'>XXX</div></div></div>",
     {{"a", 0, 0, 0, 20}, {"b", 0, 0, 60, 20}, {"c", 60, 0, 30, 20}}},
    {AT,
     Q "<div style='display:flex'><div id=a style='flex:none;display:grid;grid-template-columns:"
       "1fr 10px;width:min-content'><div style='grid-column:span 2'>XXX</div></div></div>",
     {{"a", 0, 0, 60, 20}}},
    {AT,
     Q "<style>input{display:block;margin:0;width:auto;height:auto}</style><input id=a "
       "type=checkbox><input id=b type=radio><input id=c type=range><input id=d type=checkbox "
       "style='appearance:none'><input id=e type=range style='width:100%'>",
     {{"a", 0, 0, 13, 13},
      {"b", 0, 13, 13, 13},
      {"c", 0, 26, 129, 16},
      {"d", 0, 42, 0, 0},
      {"e", 0, 42, 800, 16}}},
    {AT,
     Q "<style>input{display:block;margin:0;font:inherit;padding:9px;border:1px solid}input::before"
       "{content:'X'}.n{appearance:none;padding:0;border:0}</style><input id=a class=n "
       "type=checkbox><input id=b class=n type=radio style='display:grid'><input id=c "
       "type=checkbox><input id=d type=radio style='zoom:2'><input id=e type=range "
       "style='zoom:2;padding:0;border:0'>",
     {{"a", 0, 0, 20, 20},
      {"b", 0, 20, 20, 20},
      {"c", 0, 40, 13, 13},
      {"d", 0, 53, 26, 26},
      {"e", 0, 79, 258, 32}}},
    {AT,
     Q "<select id=a style='appearance:none;display:block;border:0;padding:0;font:inherit;"
       "text-transform:uppercase'><option>X<option>\xC3\x9F\xC3\x9F</select>",
     {{"a", 0, 0, 80, 20}}},
    {AT,
     Q "<div id=o style='writing-mode:vertical-rl;height:100px'><div id=a "
       "style='width:30px'></div><div id=b style='width:20px;height:40px'></div></div>",
     {{"o", 0, 0, 50, 100}, {"a", 20, 0, 30, 100}, {"b", 0, 0, 20, 40}}},
    {AT,
     Q "<div id=o style='writing-mode:vertical-lr;height:100px'><div id=a "
       "style='width:30px;margin:5px'></div>XX</div>",
     {{"o", 0, 0, 60, 100}, {"a", 5, 5, 30, 90}}},
    {AT,
     Q "<div style='width:300px'><div id=a style='width:stretch;margin:0 "
       "10px;height:10px;padding:5px'></div></div><div style='width:50px'><div id=b "
       "style='min-width:min-content'>XXXX</div></div>",
     {{"a", 10, 0, 280, 20}, {"b", 0, 20, 80, 20}}},
    {AT,
     Q "<div style='float:left;width:10px;height:30px'></div><div id=e "
       "style='clear:left;margin:10px 0'></div><div id=b style='height:10px'></div>",
     {{"e", 0, 30, 800, 0}, {"b", 0, 30, 800, 10}}},
    {AT,
     Q "<div style='width:300px;columns:3;column-gap:0'><div id=s style='column-span:all;"
       "height:70px'><div id=i style='height:30px'></div></div><div id=a "
       "style='height:120px'></div></div>",
     {{"s", 0, 0, 300, 70}, {"i", 0, 0, 300, 30}, {"a", 0, 70, 300, 40}}},
    {AT,
     Q "<div id=o style='width:300px;columns:3;column-gap:0'><div id=a "
       "style='break-inside:avoid'><div style='display:flow-root;height:10px'><div "
       "style='height:5px'></div><div id=f style='float:left;width:9px;height:20px'></div>"
       "</div></div><div id=b style='break-inside:avoid;height:20px'></div></div>",
     {{"o", 0, 0, 300, 20}, {"a", 0, 0, 100, 10}, {"f", 100, 0, 9, 20}, {"b", 100, 0, 100, 20}}},
    {AT,
     Q "<div style='padding-left:30px'><div id=a style='display:inline-block'><i id=b "
       "style='float:left;width:10px;height:10px;margin-left:-30px'></i>XX XX</div></div>",
     {{"a", 30, 0, 100, 20}, {"b", 0, 0, 10, 10}}},
    {AT,
     Q "<div style='padding-left:30px'><div id=a style='display:inline-block'><i id=b "
       "style='float:left;width:10px;height:10px;margin-left:-30px'></i><div "
       "style='overflow:hidden'>XX XX</div></div></div>",
     {{"a", 30, 0, 100, 20}, {"b", 0, 0, 10, 10}}},
