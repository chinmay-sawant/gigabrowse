#ifndef BENCH_DEMOS_H
#define BENCH_DEMOS_H
#include "bench_pages.h"

typedef struct ShowPage {
    const char *name, *style, *body;
    const char* script;
} ShowPage;

static const char show_kit[] =
    "<script>const Q=new URLSearchParams(location.search),el=(p,t,s)=>{const e="
    "document.createElement(t);if(s)e.style.cssText=s;p.append(e);return e},"
    "rnd=(s=>()=>(s=(s*16807)%2147483647)/2147483647)(7),"
    "tell=(p,m)=>fetch('/at?p='+p+'&'+location.search.slice(1)+m);"
    "const still=async t=>{const busy=setInterval(()=>0,20);await document.fonts.ready;"
    "for(const a of document.getAnimations())if(!a.timeline||a.timeline===document.timeline){"
    "a.pause();a.currentTime=t}if(window.draw){await draw(t);"
    "onresize=()=>draw(t)}setTimeout(()=>clearInterval(busy),99)};"

    "const framed=()=>{const f=document.createElement('iframe');f.src=location.href;"
    "f.style.cssText='position:fixed;inset:0;width:100%;height:100%;border:0';"
    "document.body.replaceChildren(f)};"
    "addEventListener('load',()=>{if(Q.get('at')&&top===self&&/scroll|timeline/.test("
    "location.pathname))return framed();if(Q.get('at'))return still(+Q.get('at'));"
    "const gaps=[],move=window.draw||(()=>{});let start=0,last=0;"
    "requestAnimationFrame(function f(now){if(!start)start=now;const t=now-start;move(t);"
    "if(t>500){if(last)gaps.push(now-last);else tell('painted','');last=now}"
    "if(t<(Q.get('ms')||3500))return requestAnimationFrame(f);gaps.sort((a,b)=>a-b);"
    "tell('bench','&frames='+gaps.length+'&p50='+gaps[gaps.length>>1].toFixed(1)+"
    "'&p95='+gaps[Math.floor(gaps.length*.95)].toFixed(1)+"
    "'&worst='+gaps.at(-1).toFixed(1))})})</script>";

static const ShowPage show_pages[] = {
    {"carousel",
     "body{background:radial-gradient(circle at 50% 30%,#334,#001);height:100vh;overflow:hidden;"
     "perspective:900px}"
     "#s{position:absolute;left:50%;top:45%;transform-style:preserve-3d;"
     "animation:turn 9s linear infinite}@keyframes turn{to{transform:rotateX(-12deg) "
     "rotateY(360deg)}from{transform:rotateX(-12deg) rotateY(0)}}"
     "#s div{position:absolute;width:200px;height:280px;left:-100px;top:-140px;border-radius:18px;"
     "color:#fff;font:600 28px system-ui;padding:20px;box-sizing:border-box;"
     "box-shadow:0 20px 40px #0008;-webkit-box-reflect:below 4px linear-gradient(#0000,#0004)}",
     "<div id=s></div>",
     "for(let i=0;i<12;i++)el(s,'div','transform:rotateY('+i*30+'deg) translateZ(430px);"
     "background:linear-gradient('+i*40+'deg,hsl('+i*30+' 80% 60%),hsl('+(i*30+60)+' 90% 40%))')"
     ".textContent='Card '+(i+1)"},
    {"cube",
     "body{background:#101018;height:100vh;overflow:hidden;perspective:700px}"
     ".c{position:absolute;width:120px;height:120px;transform-style:preserve-3d}"
     ".c i{position:absolute;inset:0;border:2px solid #fff8;backface-visibility:hidden;"
     "display:grid;place-items:center;font:700 40px system-ui;color:#fff}",
     "",
     "const C=[];for(let k=0;k<15;k++){const c=el(document.body,'div','left:'+(k%5*190+90)+"
     "'px;top:'+((k/5|0)*220+80)+'px');c.className='c';['','rotateY(90deg)','rotateY(180deg)',"
     "'rotateY(270deg)','rotateX(90deg)','rotateX(-90deg)'].forEach((r,i)=>{el(c,'i','transform:'"
     "+r+' translateZ(60px);background:hsl('+(i*50+k*20)+' 70% 45% / .9)').textContent=i+1});"
     "C.push(c)}function draw(t){C.forEach((c,k)=>c.style.transform="
     "`rotate3d(1,${k%3},.3,${t/12+k*24}deg)`)}"},
    {"tween",
     "body{background:#0b0d12;overflow:hidden;height:100vh}.d{position:absolute;width:26px;"
     "height:26px;border-radius:50%;will-change:transform}",
     "",
     "const D=[];for(let i=0;i<500;i++){const e=el(document.body,'div','left:'+(i%25*40+10)+"
     "'px;top:'+((i/25|0)*40+10)+'px;background:hsl('+i*.7+' 90% 60%)');e.className='d';D.push(e)}"
     "const ease=x=>x<.5?4*x*x*x:1-(-2*x+2)**3/2;function draw(t){for(let i=0;i<500;i++){"
     "const p=(t/1400+((i%25)+(i/25|0))*.03)%2,x=ease(p<1?p:2-p);D[i].style.transform="
     "`translate(${x*60}px,${x*-30}px) rotate(${x*180}deg) scale(${.4+x})`;"
     "D[i].style.opacity=.3+.7*x}}"},
    {"type",
     "body{background:#f4f0e8;height:100vh;overflow:hidden;font-family:system-ui;color:#111}"
     "p{margin:20px;font-size:86px;line-height:1}span{display:inline-block}",
     "<p id=p></p>",
     "const L=[...'Type that breathes, one letter after the other, all day long'].map(c=>{const e="
     "el(p,'span');e.textContent=c==' '?'\\u00a0':c;return e});function draw(t){L.forEach((e,i)=>{"
     "const v=Math.sin(t/400+i*.35);e.style.fontVariationSettings=`'wght' ${500+400*v}`;"
     "e.style.transform=`translateY(${v*8}px)`})}"},
    {"scroll",
     "body{font-family:system-ui;background:#111;color:#fff}section{height:170vh}"
     ".pin{position:sticky;top:0;height:100vh;overflow:hidden;display:grid;place-items:center}"
     "h1{font-size:120px;margin:0;z-index:2}.ph{position:absolute;inset:-20% 0;"
     "background:linear-gradient(#0000,#000a),repeating-linear-gradient(35deg,#246 0 40px,#357 "
     "40px "
     "80px)}.b{position:absolute;width:220px;height:300px;border-radius:20px;"
     "box-shadow:0 30px 60px #0009}",
     "",
     "const S=[];for(let i=0;i<6;i++){const s=el(document.body,'section'),n=el(s,'div');"
     "n.className='pin';const a=el(n,'div','filter:hue-rotate('+i*50+'deg)');a.className='ph';"
     "const h=el(n,'h1');h.textContent='Chapter '+(i+1);const b=[0,1,2].map(k=>{const x=el(n,'div',"
     "'left:'+(10+k*30)+'%;background:hsl('+(i*60+k*30)+' 80% 60%)');x.className='b';return x});"
     "S.push({s,a,h,b})}function draw(t){const H=innerHeight;scrollTo(0,(t*1.2)%(H*9));"
     "for(const x of S){const r=x.s.getBoundingClientRect(),p=-r.top/(r.height-H);"
     "if(p<-1||p>2)continue;x.a.style.transform=`translateY(${p*12}%)`;x.h.style.transform="
     "`scale(${1+p*.6})`;x.h.style.opacity=1-Math.abs(p-.5);x.b.forEach((b,k)=>b.style.transform="
     "`translateY(${(1-p)*(200+k*160)-200}px) rotate(${p*20-10}deg)`)}}"},
    {"timeline",
     "body{font-family:system-ui;background:#fff}@keyframes grow{from{transform:scaleX(0)}}"
     "@keyframes rise{from{opacity:0;transform:translateY(80px) scale(.8)}}"
     "#bar{position:fixed;left:0;top:0;height:8px;width:100%;background:#e33;transform-origin:0 0;"
     "animation:grow linear both;animation-timeline:scroll()}"
     ".r{height:150px;margin:30px auto;width:70%;border-radius:16px;animation:rise linear both;"
     "animation-timeline:view();animation-range:entry 0% cover 40%}",
     "<div id=bar></div>",
     "for(let i=0;i<40;i++)el(document.body,'div','background:hsl('+i*23+' 70% "
     "65%)').className='r';"
     "function draw(t){scrollTo(0,t*1.1)}"},
    {"glass",
     "body{height:100vh;overflow:hidden;background:#123}.o{position:absolute;width:300px;"
     "height:300px;border-radius:50%}.g{position:absolute;width:280px;height:200px;"
     "border-radius:24px;background:#fff2;border:1px solid #fff5;backdrop-filter:blur(18px) "
     "saturate(1.6);color:#fff;font:600 22px system-ui;padding:20px;box-sizing:border-box}",
     "",
     "const O=[];for(let i=0;i<8;i++){const o=el(document.body,'div','background:radial-gradient("
     "circle,hsl('+i*45+' 95% 60%),hsl('+(i*45+40)+' 90% 40%))');o.className='o';O.push(o)}"
     "for(let i=0;i<6;i++){const g=el(document.body,'div','left:'+(i%3*320+40)+'px;top:'+"
     "((i/3|0)*280+120)+'px');g.className='g';g.textContent='Glass '+(i+1)}"
     "function "
     "draw(t){O.forEach((o,i)=>o.style.transform=`translate(${400+380*Math.cos(t/1500+i)}px"
     ",${260+240*Math.sin(t/1100+i*1.7)}px)`)}"},
    {"blend",
     "body{height:100vh;overflow:hidden;background:#fafafa;isolation:isolate}.o{position:absolute;"
     "width:420px;height:420px;border-radius:50%;mix-blend-mode:multiply;filter:blur(24px)}"
     "h1{position:absolute;left:40px;top:220px;margin:0;font:900 190px/1 system-ui;color:#fff;"
     "mix-blend-mode:difference}",
     "<h1>Colour</h1>",
     "const O=[];for(let i=0;i<5;i++){const o=el(document.body,'div','background:hsl('+i*72+"
     "' 90% 60%)');o.className='o';O.push(o)}function draw(t){O.forEach((o,i)=>o.style.transform="
     "`translate(${320+300*Math.cos(t/1300+i*1.3)}px,${200+180*Math.sin(t/900+i)}px)`)}"},
    {"masks",
     "body{height:100vh;overflow:hidden;background:#222}.m{position:absolute;width:300px;"
     "height:380px;background:conic-gradient(from 45deg,#f36,#fc3,#3cf,#93f,#f36)}"
     "@property --p{syntax:'<percentage>';inherits:false;initial-value:0%}"
     "@keyframes clip{from{clip-path:circle(0% at 50% 50%)}to{clip-path:circle(75% at 50% 50%)}}"
     "@keyframes poly{from{clip-path:polygon(50% 0,100% 50%,50% 100%,0 50%)}"
     "to{clip-path:polygon(0 0,100% 0,100% 100%,0 100%)}}@keyframes wipe{to{--p:120%}}"
     "#a{left:20px;top:20px;animation:clip 2s ease-in-out infinite alternate}"
     "#b{left:350px;top:20px;animation:poly 2s ease-in-out infinite alternate}"
     "#c{left:680px;top:20px;mask-image:linear-gradient(120deg,#000 calc(var(--p) - 20%),#0000 "
     "var(--p));animation:wipe 2s linear infinite}"
     "#d{left:20px;top:420px;width:960px;height:260px;mask:radial-gradient(circle 16px,#000 98%,"
     "#0000) 0 0/40px 40px;animation:slide 2s linear infinite}@keyframes slide{to{mask-position:"
     "40px 40px}}",
     "<div class=m id=a></div><div class=m id=b></div><div class=m id=c></div><div class=m "
     "id=d></div>",
     ""},
    {"lines",
     "body{height:100vh;overflow:hidden;background:#0e1420}svg{width:100%;height:100%}"
     "path{fill:none;stroke-width:3;stroke-linecap:round}",
     "<svg id=v viewBox='0 0 1000 800'></svg>",
     "const P=[];for(let i=0;i<24;i++){const p=document.createElementNS("
     "'http://www.w3.org/2000/svg','path');p.setAttribute('stroke','hsl('+i*15+' 90% 65%)');"
     "p.setAttribute('pathLength',1);p.setAttribute('stroke-dasharray','1 "
     "1');v.append(p);P.push(p)}"
     "function draw(t){P.forEach((p,i)=>{let d='M0 '+(60+i*28);for(let k=1;k<=10;k++){const y=60+"
     "i*28+Math.sin(t/500+k*.9+i*.3)*40;d+=` S${k*100-50} ${y} ${k*100} ${y}`}"
     "p.setAttribute('d',d);p.setAttribute('stroke-dashoffset',1-Math.min(1,t/1800+i*.01))})}"},
    {"particles", "body{height:100vh;overflow:hidden;background:#000}canvas{display:block}",
     "<canvas id=c width=1030 height=840></canvas>",
     "const g=c.getContext('2d'),N=4000,A=[];for(let i=0;i<N;i++)A.push([rnd()*6.28,rnd()*400,"
     "rnd()*2+.5,rnd()*360|0]);function draw(t){g.globalCompositeOperation='source-over';"
     "g.fillStyle='#000';g.fillRect(0,0,1030,840);g.globalCompositeOperation='lighter';"
     "for(const [a,r,s,h] of A){const b=a+t/1500*(1+100/(r+50));g.fillStyle='hsl('+h+' 90% 55%)';"
     "g.beginPath();g.arc(515+Math.cos(b)*r,420+Math.sin(b)*r*.8,s*1.6,0,6.283);g.fill()}}"},
    {"paint", "body{height:100vh;overflow:hidden;background:#000}canvas{display:block}",
     "<canvas id=c width=1600 height=1200 style='width:1030px;height:773px'></canvas>",
     "const g=c.getContext('2d');function draw(t){let G=g.createLinearGradient(0,0,1600,1200);"
     "G.addColorStop(0,'hsl('+t/20+' 80% 30%)');G.addColorStop(1,'#014');g.globalAlpha=1;"
     "g.globalCompositeOperation='source-over';g.fillStyle=G;g.fillRect(0,0,1600,1200);"
     "g.globalCompositeOperation='screen';for(let i=0;i<14;i++){const x=800+600*Math.cos(t/900+i),"
     "y=600+400*Math.sin(t/700+i*2),r=g.createRadialGradient(x,y,0,x,y,380);r.addColorStop(0,"
     "'hsl('+i*25+' 100% 60% / .8)');r.addColorStop(1,'#0000');g.fillStyle=r;"
     "g.fillRect(x-380,y-380,760,760)}g.globalCompositeOperation='source-over';g.shadowBlur=30;"
     "g.shadowColor='#000';g.fillStyle='#fff';g.font='900 170px system-ui';g.fillText('Canvas',480,"
     "640);g.shadowBlur=0;g.filter='blur(12px)';g.fillStyle='#fff8';g.fillRect(200,900,1200,90);"
     "g.filter='none'}"},
    {"plasma",
     "body{height:100vh;overflow:hidden;background:#000}canvas{display:block;width:1030px;"
     "height:824px}",
     "<canvas id=c width=640 height=512></canvas>",
     "const g=c.getContext('2d'),I=g.createImageData(640,512),B=new Uint32Array(I.data.buffer),"
     "Z=new Float32Array(1024),Y=new Uint32Array(256);for(let i=0;i<256;i++){const f=o=>"
     "127+127*Math.sin(i/40.74+o)|0;Y[i]=0xff000000|f(0)<<16|f(2)<<8|f(4)}for(let i=0;i<1024;i++)"
     "Z[i]=Math.sin(i*6.28318/1024);function draw(t){const a=t*.2|0;let k=0;for(let y=0;y<512;y++){"
     "const v=Z[(y*3+a)&1023];for(let x=0;x<640;x++)B[k++]=Y[(v+Z[(x*2+a*2)&1023]+Z[(x+y+a)&1023]"
     "+3)*42&255]}g.putImageData(I,0,0)}"},
    {"mesh", "body{height:100vh;overflow:hidden;background:#181818}canvas{display:block}",
     "<canvas id=c width=1030 height=840></canvas>",
     "const g=c.getContext('2d'),V=[],F=[],R=44,S=30;for(let i=0;i<R;i++)for(let j=0;j<S;j++){"
     "const a=i/R*6.2832,b=j/S*6.2832,r=2+.8*Math.cos(b);V.push([r*Math.cos(a),.8*Math.sin(b),"
     "r*Math.sin(a)]);const p=i*S+j,q=((i+1)%R)*S+j,u=i*S+(j+1)%S,w=((i+1)%R)*S+(j+1)%S;"
     "F.push([p,q,u],[q,w,u])}function draw(t){const a=t/1600,b=.7+t/4000,ca=Math.cos(a),"
     "sa=Math.sin(a),cb=Math.cos(b),sb=Math.sin(b),P=V.map(([x,y,z])=>{const X=x*ca-z*sa,"
     "Z=x*sa+z*ca,Y=y*cb-Z*sb,W=y*sb+Z*cb+6;return[515+X/W*900,420+Y/W*900,W,X,Y]});"
     "g.fillStyle='#181818';g.fillRect(0,0,1030,840);const L=[];for(const f of F){const A=P[f[0]],"
     "B=P[f[1]],C=P[f[2]],n=(B[0]-A[0])*(C[1]-A[1])-(B[1]-A[1])*(C[0]-A[0]);if(n<0)"
     "L.push([A[2]+B[2]+C[2],A,B,C,-n])}L.sort((x,y)=>y[0]-x[0]);for(const [z,A,B,C,n] of L){"
     "g.fillStyle=g.strokeStyle=`hsl(${200+A[4]*30|0} 70% ${Math.min(80,18+n/12)|0}%)`;"
     "g.beginPath();g.moveTo(A[0],A[1]);g.lineTo(B[0],B[1]);g.lineTo(C[0],C[1]);g.closePath();"
     "g.fill();g.stroke()}}"},
    {"worker", "body{height:100vh;overflow:hidden;background:#000}canvas{display:block}",
     "<canvas id=c width=1030 height=840></canvas>",
     "const w=new Worker(URL.createObjectURL(new Blob([`let g;const dr=t=>{g.fillStyle='#0002';"
     "g.fillRect(0,0,1030,840);for(let i=0;i<900;i++){g.fillStyle='hsl('+(i*.4+t/20|0)+' 90% 60%)';"
     "const a=i*.1+t/2000,r=i*.45;g.fillRect(515+Math.cos(a)*r,420+Math.sin(a)*r,6,6)}};"
     "onmessage=e=>{if(e.data.c)g=e.data.c.getContext('2d');else if(e.data.at){dr(e.data.at);"
     "requestAnimationFrame(()=>requestAnimationFrame(()=>postMessage(1)))}else"
     " requestAnimationFrame(function f(t){dr(t);requestAnimationFrame(f)})}`])));"
     "const o=c.transferControlToOffscreen();w.postMessage({c:o},[o]);let on;function draw(t){"
     "if(Q.get('at')){w.postMessage({at:t});return new Promise(r=>w.onmessage=()=>"
     "requestAnimationFrame(r))}if(!on)w.postMessage(on={})}"},
    {"waapi",
     "body{height:100vh;overflow:hidden;background:#fdf6e3}.k{position:absolute;width:44px;"
     "height:44px;border-radius:10px}",
     "",
     "for(let i=0;i<300;i++){const e=el(document.body,'div','left:'+(i%20*50+15)+'px;top:'+"
     "((i/20|0)*52+15)+'px;background:hsl('+i*1.2+' 75% 55%)');e.className='k';e.animate("
     "[{transform:'none',borderRadius:'10px'},{transform:'rotate(180deg) scale(.5)',"
     "borderRadius:'50%'},{transform:'rotate(360deg)',borderRadius:'10px'}],{duration:1800,"
     "delay:(i%20+(i/20|0))*40,iterations:Infinity,fill:'both',"
     "easing:'cubic-bezier(.6,-.2,.3,1.3)'})}"},
};

/**
 * Add all demo pages.
 * @param pages (BenchPages*)
 * @return (void)
 */
static void show_pages_make(BenchPages* pages) {
    for (size_t i = 0; i < ARRAY_LEN(show_pages); i++) {
        const ShowPage* s = &show_pages[i];
        BenchPage page    = {.type = "text/html; charset=utf-8"};
        snprintf(page.path, sizeof page.path, "/%s", s->name);
        buf_printf(&page.body,
                   "<!doctype html><title>%s</title>%s<style>body{margin:0}%s</style><body>%s"
                   "<script>%s</script>",
                   s->name, show_kit, s->style, s->body, s->script);
        vec_push(pages, page);
    }
}
#endif
