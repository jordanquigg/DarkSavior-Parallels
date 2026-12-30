// Only the Inspect option writes a guide next to an F12 image. The file
// contains generated IDs and positions. It reads no game or pack files.
bool inspect_textures(const std::string& directory,uint64_t field,SDL_FRect area,int w,int h){
    if(!device || device->pack.mode!=2 || device->pack.visible.empty() || !device->lastScale)return false;
    auto frame=std::to_string(field);
    std::ofstream out(directory+"/textures-"+frame+".html",std::ios::binary);
    if(!out)return false;
    const unsigned width=(352+2*device->lastMargin)*device->lastScale;
    const unsigned rows=height*device->lastScale;
    out<<R"HTML(<!doctype html><html lang="en"><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; img-src 'self' file:; script-src 'unsafe-inline'; style-src 'unsafe-inline'">
<title>Parallels | Texture guide</title>
<style>
*{box-sizing:border-box}body{margin:0 auto;max-width:1500px;padding:3vw;background:#0a1321;color:#edf3fb;font:16px/1.45 system-ui}
header,section,footer{display:flex;align-items:center;gap:12px;flex-wrap:wrap}h1{font:28px Georgia,serif;margin:4px auto 4px 0}
small{color:#edc178;letter-spacing:.23em;font-size:12px;font-weight:650}p{color:#b8c8db;max-width:80ch}
select,button,input{font:inherit;background:#172945;border:1px solid #58738f;color:#f2f5ff;padding:8px 14px;border-radius:5px}
button,select{cursor:pointer}button:hover,button:focus-visible{border-color:#eebb72}input{flex:1;min-width:min(30em,100%);font:15px monospace;color:#ffdc97}
figure{position:relative;margin:18px 0;outline:1px solid #48617c;cursor:crosshair}svg,img{display:block;width:100%;height:100%}svg{position:absolute;inset:0}
polygon{fill:#ffcf631a;stroke:#ffdc97;vector-effect:non-scaling-stroke;stroke-width:2;pointer-events:none}
section{background:#121f33;border-bottom:2px solid #ac844c;padding:16px}output{display:block;width:100%;color:#8fdfd5}
footer{color:#acbdd1}code{color:#f4cd8d}#copy{background:#ecc483;color:#161935;font-weight:600}
</style>
<small>DARK SAVIOR &nbsp; / &nbsp; PARALLELS</small>
<header><h1>Texture guide</h1><label for="kind">Show</label>
<select id="kind"><option value="">All surfaces</option><option value="actor">Characters</option><option value="world">Scenery</option><option value="loaded">Replaced</option></select>
<button id="prev">Previous</button><button id="next">Next</button></header>
<p>Click a character or surface. Click the same spot again to cycle through overlapping shapes, including transparent parts and hidden faces.</p>
<figure id="scene"><img alt="Game capture" src="display-)HTML"<<frame<<R"HTML(.png"><svg viewBox="0 0 )HTML"<<w<<" "<<h<<R"HTML(" preserveAspectRatio="none"><polygon id="shape"/></svg></figure>
<section><output id="info"></output><input id="key" aria-label="Replacement filename" readonly><button id="copy">Copy filename</button></section>
<footer><p>Save a PNG using this filename in <code>PC/Textures</code>. Use the listed dimensions or an integer multiple up to 8&times; with both sides at most 2048 pixels. Keep the source orientation. The game flips the artwork during drawing.</p></footer>
<script>
const target=)HTML"<<"["<<w<<","<<h<<"], area=["<<area.x<<","<<area.y<<","<<area.w<<","<<area.h
       <<"], grid=["<<width<<","<<rows<<"];\nconst surfaces=[\n";
    for(const auto& item:device->pack.visible){
        out<<"[\""<<item.name<<"\","<<item.flip<<","<<int(item.matched);
        for(int n:item.points)out<<","<<n;
        out<<"],\n";
    }
    out<<R"HTML(];
const el=id=>document.getElementById(id), kind=el('kind'), field=el('key'), shape=el('shape');
const items=surfaces.map(([id,flip,loaded,...p])=>({id,flip,loaded,p:p.map((n,i)=>area[i%2]+area[2+i%2]*n/grid[i%2])})).reverse();
let list=[],index=0,lastPoint='';
function show(i){
  index=list.length?(i+list.length)%list.length:0;
  const item=list[index];
  field.value=item?item.id+'.png':'';
  shape.setAttribute('points',item?item.p.join(' '):'');
  el('copy').disabled=!item;el('copy').textContent='Copy filename';
  if(!item){el('info').textContent='No matching surface. Choose a different spot or filter.';return;}
  const [type,size]=item.id.split('-');
  el('info').textContent=[(index+1)+' / '+list.length,type==='actor'?'Character':'Scenery',size.replace('x',' × '),['Normal','Horizontal flip','Vertical flip','Both axes'][item.flip],item.loaded?'Replaced':'Original'].join('   ·   ');
}
function selected(s){return kind.value==='loaded'?s.loaded:s.id.startsWith(kind.value)}
function inside(x,y,p){
  let hit=false;
  for(let i=0,j=6;i<8;j=i,i+=2){
    if((p[i+1]>y)!=(p[j+1]>y) && x<(p[j]-p[i])*(y-p[i+1])/(p[j+1]-p[i+1])+p[i])hit=!hit;
  }
  return hit;
}
el('scene').onclick=e=>{
  const r=e.currentTarget.getBoundingClientRect(),x=(e.clientX-r.left)*target[0]/r.width,y=(e.clientY-r.top)*target[1]/r.height;
  const hit=items.filter(s=>selected(s)&&inside(x,y,s.p));
  if(lastPoint && hit.length===list.length && hit.every((s,i)=>s===list[i]))show(index+1);
  else{list=hit;show(0);}
  lastPoint=true;
};
kind.onchange=()=>{lastPoint=false;list=items.filter(selected);show(0)};
el('prev').onclick=()=>show(index-1);el('next').onclick=()=>show(index+1);
field.onclick=()=>field.select();
el('copy').onclick=async()=>{
  field.select();
  try{await navigator.clipboard.writeText(field.value);el('copy').textContent='Copied'}
  catch{el('copy').textContent='Press Ctrl+C'}
};
kind.onchange();
</script></html>)HTML";
    out.close();
    return bool(out);
}
