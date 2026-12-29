/* page.h: a bare page that shows files, tables and rows, to try the service with (app.h). The real pages are made in vcol/src/frontend and take its place when they are there: pages.h */
static const char wap_html[] =
"<!doctype html><html lang=en><meta charset=utf-8><meta name=viewport content='width=device-width'><title>Vcol</title><link rel=stylesheet href=/app.css>"
"<header><b>Vcol</b> <select id=files aria-label=File></select> <select id=tables aria-label=Table></select> <span id=said role=status></span></header>"
"<form id=ask><textarea id=sql rows=2 aria-label=Command spellcheck=false></textarea><label><input type=checkbox id=change> changes</label><button>Run</button></form>"
"<main id=view tabindex=0><div id=all><table><thead id=head></thead><tbody id=body></tbody></table></div></main><script src=/app.js></script></html>";
static const char wap_css[] =
":root{color-scheme:light dark;font:14px system-ui,sans-serif}body{margin:0;height:100vh;display:flex;flex-direction:column}header,form{display:flex;gap:8px;padding:8px;align-items:center}"
"textarea{flex:1;font:13px monospace}main{flex:1;overflow:auto;position:relative}table{position:sticky;top:0;border-collapse:collapse;white-space:nowrap}"
"td,th{height:22px;padding:0 10px;border:1px solid #8884;max-width:400px;overflow:hidden;text-overflow:ellipsis;text-align:left}td.n{text-align:right;font-variant-numeric:tabular-nums}td.z{opacity:.5}";
static const char wap_js[] =
"'use strict';const $=i=>document.getElementById(i),te=new TextEncoder,td=new TextDecoder;let ws,no=0,wait=new Map,file=0,shown=0,rows=0,names=[],secret='';\n"
"class W{constructor(){this.b=[]}n(v){v=BigInt(v);while(v>127n){this.b.push(Number(v&127n)|128);v>>=7n}this.b.push(Number(v));return this}u(f,v){return this.n(f<<3).n(v)}"
"r(f,b){this.n(f<<3|2).n(b.length);for(const x of b)this.b.push(x);return this}s(f,t){return this.r(f,te.encode(t))}m(f,w){return this.r(f,w.b)}}\n"
"class R{constructor(b){this.b=b;this.p=0;this.d=new DataView(b.buffer,b.byteOffset,b.length)}n(){let v=0n,s=0n;for(;;){const x=this.b[this.p++];v|=BigInt(x&127)<<s;if(x<128)return v;s+=7n}}"
"*[Symbol.iterator](){while(this.p<this.b.length){const t=Number(this.n()),f=t>>3,w=t&7;if(w==0)yield[f,this.n()];else if(w==1){yield[f,this.d.getFloat64(this.p,true)];this.p+=8}else{const n=Number(this.n());yield[f,this.b.subarray(this.p,this.p+=n)]}}}}\n"
"const zag=v=>(v>>1n)^-(v&1n),hex=b=>'0x'+Array.from(b.subarray(0,40),x=>x.toString(16).padStart(2,'0')).join('');\n"
"function value(b){let v=null;for(const[f,x]of new R(b))v=f==1?!!x:f==2?zag(x):f==3?x:f==7?hex(x):td.decode(x);return v}\n"
"function column(b,n){let nulls=null,out=[];for(const[f,x]of new R(b)){if(f==2)nulls=x;if(f<3)continue;for(const[,l]of new R(x)){if(f==3||f==4){const r=new R(l);while(r.p<l.length){const v=r.n();out.push(f==3?!!v:zag(v))}}"
"else if(f==5){const d=new DataView(l.buffer,l.byteOffset,l.length);for(let k=0;k<l.length;k+=8)out.push(d.getFloat64(k,true))}else out.push(f==6?td.decode(l):f==7?hex(l):value(l))}}"
"while(out.length<n)out.push(null);if(nulls)for(let k=0;k<n;k++)if(nulls[k>>3]>>(k&7)&1)out[k]=null;return out}\n"
"function batch(b){let n=0,from=0,c=[];for(const[f,x]of new R(b))if(f==1)n=Number(x);else if(f==3)from=Number(x);else if(f==2)c.push(column(x,n));return{n,from,c}}\n"
"function ask(kind,w,on){const id=++no;ws.send(new Uint8Array(new W().u(1,id).m(kind,w).b));return new Promise((ok,bad)=>wait.set(id,{ok,bad,on,last:null,id}))}\n"
"function heard(e){let id=0,end=false,k=0,x;for(const[f,v]of new R(new Uint8Array(e.data)))if(f==1)id=Number(v);else if(f==2)end=!!v;else{k=f;x=v}if(!id){if(k==11&&shown)run(false);return}"
"const w=wait.get(id);if(!w)return;if(k==9){wait.delete(id);let t='';for(const[f,v]of new R(x))if(f==2)t=td.decode(v);w.bad(Error(t));return}if(w.on)w.on(k,x);else w.last=x;if(end){wait.delete(id);w.ok(w.on?w.id:w.last)}}\n"
"function draw(b){const t=$('body');t.replaceChildren();for(let r=0;r<b.n;r++){const tr=t.insertRow();tr.insertCell().textContent=b.from+r+1;for(const c of b.c){const v=c[r],d=tr.insertCell();d.textContent=v===null?'null':String(v);d.className=v===null?'z':typeof v=='string'?'':'n'}}}\n"
"const H=22,MOST=8e6;let busy=false,again=false;function at(){const v=$('view'),h=Math.min(rows*H,MOST),room=h-v.clientHeight;return room<=0?0:Math.round(v.scrollTop/room*Math.max(0,rows-Math.floor(v.clientHeight/H)+2))}\n"
"async function page(){if(busy){again=true;return}busy=true;const n=Math.ceil($('view').clientHeight/H)+1,t=performance.now();try{let b;await ask(7,new W().u(1,file).u(2,shown).u(3,at()).u(4,n),(k,x)=>{if(k==7)b=batch(x)});if(b){draw(b);said(rows+' rows, '+(performance.now()-t).toFixed(1)+' ms')}}catch(e){said(e.message)}busy=false;if(again){again=false;requestAnimationFrame(page)}}\n"
"const said=t=>$('said').textContent=t;\n"
"async function run(first=true){const q=new W().u(1,file).s(2,$('sql').value).u(5,1);if($('change').checked&&first)q.u(4,1);else q.u(6,1);const t=performance.now();try{let changed=0n;const id=await ask(6,q,(k,x)=>{if(k==6){names=[];for(const[f,v]of new R(x))if(f==1)names.push(td.decode(v));else rows=Number(v)}if(k==8)for(const[f,v]of new R(x))if(f==1)changed=v});"
"if($('change').checked&&first){said(changed+' rows changed, '+(performance.now()-t).toFixed(1)+' ms');return}shown=id;const h=document.createElement('tr');for(const n of['',...names]){const c=document.createElement('th');c.textContent=n;h.append(c)}$('head').replaceChildren(h);$('all').style.height=Math.min(rows*H,MOST)+'px';if(first)$('view').scrollTop=0;page()}catch(e){said(e.message)}}\n"
"async function tables(){let j='[]';const x=await ask(10,new W().u(1,file).u(2,15));for(const[f,v]of new R(x))if(f==2)j=td.decode(v);const s=$('tables');s.replaceChildren();for(const t of JSON.parse(j)){const o=document.createElement('option');o.textContent=typeof t=='string'?t:t.name;s.append(o)}pick()}\n"
"function pick(){if(!$('tables').value)return;$('sql').value='SELECT * FROM \"'+$('tables').value.replaceAll('\"','\"\"')+'\"';$('change').checked=false;run()}\n"
"async function open(){try{if(file)ask(5,new W().u(1,file));shown=0;file=0;const x=await ask(4,new W().s(2,$('files').value));for(const[f,v]of new R(x))if(f==1)file=Number(v);await ask(11,new W().u(1,file).u(2,1));await tables()}catch(e){said(e.message)}}\n"
"ws=new WebSocket('ws://'+location.host+'/ws','vcol-app-1');ws.binaryType='arraybuffer';ws.onmessage=heard;ws.onclose=()=>said('The service has ended. Start vcol app again.');\n"
"ws.onopen=async()=>{const code=location.hash.slice(1);history.replaceState(null,'','/');try{for(const[f,v]of new R(await ask(2,new W().s(1,code))))if(f==1)secret=td.decode(v);const x=await ask(3,new W);for(const[f,v]of new R(x)){let p='',d=false;for(const[g,y]of new R(v))if(g==1)p=td.decode(y);else if(g==2)d=true;if(!d){const o=document.createElement('option');o.textContent=p;$('files').append(o)}}"
"if($('files').value)open();else said('No .vcol file in this folder.')}catch(e){said(e.message)}};\n"
"$('files').onchange=open;$('tables').onchange=pick;$('view').onscroll=()=>requestAnimationFrame(page);onresize=()=>shown&&page();$('ask').onsubmit=e=>{e.preventDefault();run()};\n";
