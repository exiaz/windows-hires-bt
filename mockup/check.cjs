// Self-check for audio-control.html. Run: node mockup/check.cjs (needs Playwright and Chrome).
const assert=require('node:assert/strict'),url=require('url').pathToFileURL(__dirname+'/audio-control.html').href;
// Runs in the page. Reports text that is too close to a box edge, a divider or other text.
const tight=()=>{const out=[],vis=e=>{const r=e.getBoundingClientRect(),s=getComputedStyle(e);return r.width&&r.height&&s.visibility!=='hidden'};
const boxy=e=>{const s=getComputedStyle(e);return ['Top','Right','Bottom','Left'].filter(d=>parseFloat(s['border'+d+'Width'])>0&&!/rgba\(0, 0, 0, 0\)|transparent/.test(s['border'+d+'Color'])).concat(/rgba\(0, 0, 0, 0\)|transparent/.test(s.backgroundColor)&&s.backgroundImage==='none'?[]:['bg'])};
const items=[];const w=document.createTreeWalker(document.body,NodeFilter.SHOW_TEXT);
while(w.nextNode()){const t=w.currentNode;if(!t.data.trim())continue;const p=t.parentElement;if(!vis(p)||p.closest('script,style,#bar,select,option,svg'))continue;const r=document.createRange();r.selectNodeContents(t);
 let q=r.getBoundingClientRect();if(!q.width)continue;const c=p.closest('.cut');if(c){const k=c.getBoundingClientRect();q={left:Math.max(q.left,k.left),right:Math.min(q.right,k.right),top:q.top,bottom:q.bottom}}
 items.push({t:t.data.trim().slice(0,34),p,icon:p.tagName==='I',l:q.left,r:q.right,y:q.top,b:q.bottom})}
for(const i of document.querySelectorAll('.strip img,.codecs img,.ico'))if(vis(i)){const q=i.getBoundingClientRect();items.push({t:'<'+(i.alt||'icon')+'>',p:i,img:1,l:q.left,r:q.right,y:q.top,b:q.bottom})}
for(const i of items){if(i.icon||i.img)continue;let e=i.p;for(let n=0;e&&n<9;n++,e=e.parentElement){if(e.tagName==='MAIN'||e.id==='fly')break;const b=boxy(e);if(!b.length||e.closest('.ico'))continue;const q=e.getBoundingClientRect(),x=[i.l-q.left,q.right-i.r,i.y-q.top,q.bottom-i.b].map(v=>Math.round(v));
  const need={l:b.includes('bg')||b.includes('Left')?10:0,r:b.includes('bg')||b.includes('Right')?10:0,t:b.includes('bg')?4:b.includes('Top')?8:0,b:b.includes('bg')?4:b.includes('Bottom')?8:0};
  if(x[0]<need.l||x[1]<need.r||x[2]<need.t||x[3]<need.b)out.push(`edge "${i.t}" in ${e.className||e.id||e.tagName}: L${x[0]} R${x[1]} T${x[2]} B${x[3]}`);if(b.includes('bg'))break}
 const line=i.p.closest('.line,.app,#fly .rows>div,footer');if(line){const q=line.getBoundingClientRect(),up=getComputedStyle(line).borderTopWidth!=='0px'?i.y-q.top:99,nx=line.nextElementSibling,dn=nx&&getComputedStyle(nx).borderTopWidth!=='0px'?q.bottom-i.b:99;if(Math.min(up,dn)<8)out.push(`divider "${i.t}": ${Math.round(up)}/${Math.round(dn)}`)}}
for(let a=0;a<items.length;a++)for(let c=0;c<items.length;c++){if(a===c)continue;const A=items[a],B=items[c];if(A.p.closest('#fly')!==B.p.closest('#fly'))continue;
 const vy=Math.min(A.b,B.b)-Math.max(A.y,B.y),hx=Math.min(A.r,B.r)-Math.max(A.l,B.l);
 if(vy>4&&B.l>=A.r-1&&B.l-A.r<6&&A.p!==B.p&&!A.p.contains(B.p)&&!B.p.contains(A.p))out.push(`side "${A.t}" | "${B.t}": ${Math.round(B.l-A.r)}`);
 if(hx>4&&B.y>=A.b-3&&B.y-A.b<3)out.push(`stack "${A.t}" / "${B.t}": ${(B.y-A.b).toFixed(1)}`)}
return [...new Set(out)]};
(async()=>{const b=await require('playwright').chromium.launch({channel:'chrome'});let n=0;const errors=[];
const ok=(v,l)=>{assert(v,l);n++};
const room=async(p,l)=>{const t=await p.evaluate(tight);ok(!t.length,`${l} spacing: ${t.join(' | ')}`)};
const open=async(width,height)=>{const p=await b.newPage({viewport:{width,height},reducedMotion:'reduce'});p.setDefaultTimeout(3000);p.on('pageerror',e=>errors.push(String(e)));p.on('requestfailed',r=>errors.push(r.url()));await p.goto(url);return p};
const flows=async()=>{const p=await open(1390,740),W=a=>p.click(`#win [data-a="${a}"]`),F=a=>p.click(`#fly [data-a="${a}"]`),M=a=>p.click(`#menu [data-a="${a}"]`);
 const hero=()=>p.locator('#fly .hero').innerText(),win=()=>p.locator('#win').innerText(),state=v=>p.selectOption('#scene',v);
 for(const [s,t] of [['aac','AAC'],['aptx','aptX'],['sbc','SBC'],['hfp','Hands-free'],['wait','Codec appears'],['unk','Codec unknown'],['ldac','990 kbps']]){await state(s);ok((await hero()).includes(t)&&(await win()).includes(t),'codec '+s)}
 ok(await p.locator('#fly img[alt=LDAC]').count()===1,'LDAC logo');ok(await p.locator('#fly .rows .thumb img').count()===1,'input picture');ok(await p.locator('#fly .seg .applogo').count()===3,'app icons in presets');
 ok(await p.evaluate(()=>[...document.images].every(i=>i.complete&&i.naturalWidth>0)),'pictures load');
 await F('fly:out');await F('out:spk');await p.waitForTimeout(450);ok((await hero()).includes('Speakers')&&!/LDAC|kbps|AAC|Codec/.test(await hero()),'wired output has no codec');
 await state('unk');await F('ask');ok((await hero()).includes('AAC'),'show codec');
 await F('preset:2');ok((await p.locator('#fly').innerText()).includes('Zoom applied'),'preset');ok((await hero()).includes('55'),'preset volume');await F('undo');ok((await hero()).includes('64'),'undo');
 await F('fly:in');await F('in:wh');await p.waitForTimeout(450);ok((await win()).includes('lowers music quality'),'headset mic warning');
 await state('gone');ok((await hero()).includes('Speakers'),'fallback');await F('preset:0');ok((await win()).includes('Nothing was changed')&&(await hero()).includes('Speakers'),'preset without its device');
 await state('ldac');await W('go:codec');await p.click('#tray');ok(await p.locator('[data-a=capply]').isDisabled(),'nothing to apply');await W('cod:XQ');ok((await win()).includes('990'),'draft only');await W('capply');await W('go:home');ok((await win()).includes('SBC XQ'),'codec applied');
 await state('aac');ok(await p.locator('#win [data-a="go:codec"]').count()===0,'codec page needs the add-on');
 await W('outs');await p.keyboard.press('Escape');ok(await p.locator('#menu').isHidden(),'Escape closes the list');ok(await p.evaluate(()=>document.activeElement.dataset.a)==='outs','focus returns');
 const v=p.locator('#win [data-r=vol]');await v.focus();await p.keyboard.press('ArrowRight');ok(await v.inputValue()==='66','2% steps');
 await W('go:eq');const before=await p.locator('#graph path').last().getAttribute('d');await p.fill('#win [data-r=g]','6');ok(await p.locator('#graph path').last().getAttribute('d')!==before,'curve follows the numbers');
 await W('go:apps');ok(await p.locator('#win .app .applogo').count()===4&&await p.locator('#win .app .ico').count()===1,'original app icons');
 await W('go:set');await W('pic:usb');ok((await p.locator('#cover').innerText()).includes('Found on iFixit'),'picture of an input');await p.keyboard.press('Escape');
 await W('go:presets');await W('p:out');await M('opt:2');ok((await win()).includes('Speakers'),'preset editor');await W('current');ok((await win()).includes('EDIFIER'),'current setup');
 await state('noapo');await W('go:eq');ok((await win()).includes('Equalizer APO'),'Equalizer APO missing')};
const sizes=[[1390,740],[1024,700],[700,760],[430,780]].map(([w,h])=>async()=>{const p=await open(w,h);if(await p.locator('#fly').isVisible())await p.click('#tray');
 for(const s of ['ldac','hfp','unk','gone'])for(const theme of [0,1]){await p.selectOption('#scene',s);await p.click('#theme');for(const g of ['home','presets','apps','eq','codec','diag','set']){if(g==='codec'&&s!=='ldac')continue;await p.click(`#win [data-a="go:${g}"]`);
  const bad=await p.evaluate(()=>{const m=document.querySelector('main'),r=m.getBoundingClientRect();if(document.documentElement.scrollWidth>innerWidth||m.scrollWidth>m.clientWidth)return'overflow';const d=[...m.querySelectorAll('.dots button,.band>:not(.dots)')].map(e=>e.getBoundingClientRect());if(d.some((a,i)=>d.some((b,j)=>i<j&&a.left<b.right-1&&b.left<a.right-1&&a.top<b.bottom-1&&b.top<a.bottom-1)))return'overlap';const e=[...m.querySelectorAll('button,input,.card')].find(e=>{const x=e.getBoundingClientRect();return x.width&&(x.right>r.right+1||x.left<r.left-9)});return e?e.outerHTML.slice(0,80):''});ok(!bad,`${w} ${s} ${g}: ${bad}`);if(!theme)await room(p,`${w} ${s} ${g}`)}}
 await p.click('#tray');const r=await p.locator('#fly').boundingBox();ok(r.x>=0&&r.y>=0&&r.x+r.width<=w&&r.y+r.height<=h-50,'flyout fits '+w);await room(p,w+' flyout');for(const x of ['in','call','out']){await p.click(`#fly [data-a="fly:${x}"]`);await room(p,`${w} flyout ${x}`);await p.click('#fly [data-a="fly:"]')}});
try{await Promise.all([flows,...sizes].map(f=>f()));ok(!errors.length,errors.join('\n'));console.log('PASS',n,'checks')}finally{await b.close()}})().catch(e=>{console.error(e.message);process.exit(1)});
