{AT,
 Q "<div style='position:relative;width:200px;height:100px;border:5px solid;padding:10px'><div "
   "id=a style='position:absolute;left:10px;top:20px;width:50%;height:50%'></div><div id=b "
   "style='position:absolute;right:0;bottom:0;width:10px;height:10px'></div></div>",
 {{"a", 15, 25, 110, 60}, {"b", 215, 115, 10, 10}}},
    {AT,
     Q "<div style='position:relative;width:200px;height:100px'><div id=a "
       "style='position:absolute;inset:0;width:50px;height:20px;margin:auto'></div><div id=b "
       "style='position:absolute;inset:10px 20px'></div></div>",
     {{"a", 75, 40, 50, 20}, {"b", 20, 10, 160, 80}}},
    {AT,
     Q "<div style='position:relative;width:100px;height:100px'><div id=a "
       "style='position:absolute;left:0'>XX XX XX</div><div id=b "
       "style='position:absolute;left:60px'>XX XX</div></div>",
     {{"a", 0, 0, 100, 40}, {"b", 60, 0, 40, 40}}},
    {AT,
     Q "<div style='position:relative;width:200px;height:50px;direction:rtl'><div id=a "
       "style='position:absolute;left:0;right:0;width:50px;height:5px'></div><div id=b "
       "style='position:absolute;width:50px;height:5px'></div></div>",
     {{"a", 150, 0, 50, 5}, {"b", 150, 0, 50, 5}}},
    {AT,
     Q "<div style='position:relative;width:200px;height:50px'><div id=a "
       "style='position:absolute;left:0;right:0;width:260px;margin:0 auto;height:5px'></div></div>",
     {{"a", 0, 0, 260, 5}}},
    {AT,
     Q "<div style='margin:20px'>X<div id=a style='position:absolute'>X</div><span id=b "
       "style='position:absolute'>X</span></div>",
     {{"a", 20, 40, 20, 20}, {"b", 40, 20, 20, 20}}},
    {AT,
     Q "<div style='height:30px'></div><div id=f "
       "style='position:fixed;right:10px;bottom:10px;width:20px;height:20px'></div><div id=g "
       "style='position:fixed;width:20px;height:20px'></div>",
     {{"f", 770, 570, 20, 20}, {"g", 0, 30, 20, 20}}},
    {AT,
     Q "<div style='position:relative;width:100px;height:100px'><div id=a "
       "style='position:absolute;inset:0;aspect-ratio:2;width:auto;height:20px'></div><div id=b "
       "style='position:absolute;top:0;bottom:0;left:0;aspect-ratio:1/2'></div></div>",
     {{"a", 0, 0, 40, 20}, {"b", 0, 0, 50, 100}}},
    {AT,
     Q "<div style='position:relative;width:200px'>X<span style='position:relative'>X<i id=a "
       "style='position:absolute;left:0;top:0;width:5px;height:5px'></i><i id=b "
       "style='position:absolute;right:0;bottom:0;width:5px;height:5px'></i>X</span></div>",
     {{"a", 20, 0, 5, 5}, {"b", 55, 15, 5, 5}}},
    {AT,
     Q "<div style='position:relative;width:200px;height:100px'><div id=a "
       "style='position:absolute;inset:0;align-self:center;justify-self:end;width:50px;height:20px'"
       "></div><div id=b "
       "style='position:absolute;inset:0;align-self:end;justify-self:center'>X</div></div>",
     {{"a", 150, 40, 50, 20}, {"b", 90, 80, 20, 20}}},
    {AT,
     Q "<div style='transform:translate(0);width:200px;height:50px;margin:10px'><div id=a "
       "style='position:fixed;left:0;bottom:0;width:10px;height:10px'></div></div>",
     {{"a", 10, 50, 10, 10}}},
    {AT,
     Q "<div style='position:relative;height:100px'><div "
       "style='position:absolute;top:10px;left:10px;min-width:50px;max-height:30px;height:200px' "
       "id=a><div id=b style='height:50%'></div></div></div>",
     {{"a", 10, 10, 50, 30}, {"b", 10, 10, 50, 15}}},
    {AT,
     Q "<div style='height:100px'><div id=a "
       "style='position:relative;top:10%;left:10%;height:20px'></div><div id=b "
       "style='position:relative;bottom:5px;right:5px;height:20px'></div><div id=c "
       "style='height:1px'></div></div>",
     {{"a", 80, 10, 800, 20}, {"b", -5, 15, 800, 20}, {"c", 0, 40, 800, 1}}},
    {AT,
     Q "<div style='direction:rtl;width:100px'><div id=a "
       "style='position:relative;left:10px;right:20px;width:10px;height:1px'></div></div>",
     {{"a", 70, 0, 10, 1}}},
    {AT,
     Q "<div>X<span id=a style='position:relative;top:7px;left:3px'>X<span "
       "id=b>X</span></span></div>",
     {{"a", 23, 7, 40, 20}, {"b", 43, 7, 20, 20}}},
    {AT,
     Q "<div style='width:200px'><div id=a "
       "style='justify-self:center;width:50px;height:5px'></div><div id=b "
       "style='justify-self:end'>X</div><div id=c style='justify-self:stretch'>X</div></div>",
     {{"a", 75, 0, 50, 5}, {"b", 180, 5, 20, 20}, {"c", 0, 25, 200, 20}}},
    {AT,
     Q "<div id=o style='writing-mode:vertical-rl;width:100px;height:200px'><div id=a "
       "style='width:30px;margin-right:5px'></div><div id=b "
       "style='width:20px;height:50%'></div><div id=c>X</div></div>",
     {{"o", 0, 0, 100, 200}, {"a", 65, 0, 30, 200}, {"b", 45, 0, 20, 100}, {"c", 25, 0, 20, 200}}},
    {AT,
     Q "<div style='writing-mode:vertical-lr;width:100px;height:60px'><span id=a>X</span>X <span "
       "id=b>XX</span></div>",
     {{"a", 0, 0, 20, 20}, {"b", 20, 0, 20, 40}}},
    {AT,
     Q
     "<div id=o style='width:200px'><div id=a style='writing-mode:vertical-rl'>XX<br>X</div></div>",
     {{"o", 0, 0, 200, 40}, {"a", 0, 0, 40, 40}}},
    {AT,
     Q "<div style='writing-mode:vertical-rl;height:100px;width:50px;position:relative'><div id=a "
       "style='position:absolute;inset:0;width:10px;height:20px;margin:auto'></div></div>",
     {{"a", 20, 40, 10, 20}}},
