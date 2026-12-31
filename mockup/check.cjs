// Self-check for audio-control.html. Run: node mockup/check.cjs (needs Playwright and Chrome).
const assert=require('node:assert/strict'),url=require('url').pathToFileURL(__dirname+'/audio-control.html').href;
(async()=>{const b=await require('playwright').chromium.launch({channel:'chrome'});let n=0;const errors=[];
const ok=(v,l)=>{assert(v,l);n++};
const open=async(width,height)=>{const p=await b.newPage({viewport:{width,height},reducedMotion:'reduce'});p.setDefaultTimeout(3000);p.on('pageerror',e=>errors.push(String(e)));p.on('requestfailed',r=>errors.push(r.url()));await p.goto(url);return p};
const flows=async()=>{const p=await open(1390,740),W=a=>p.click(`#win [data-a="${a}"]`),F=a=>p.click(`#fly [data-a="${a}"]`),M=a=>p.click(`#menu [data-a="${a}"]`);
 const hero=()=>p.locator('#fly .hero').innerText(),win=()=>p.locator('#win').innerText(),state=v=>p.selectOption('#scene',v);
 for(const [s,t] of [['aac','AAC'],['aptx','aptX'],['sbc','SBC'],['hfp','Hands-free'],['wait','Codec appears'],['unk','Codec unknown'],['ldac','990 kbps']]){await state(s);ok((await hero()).includes(t)&&(await win()).includes(t),'codec '+s)}
 ok(await p.locator('#fly img[alt=LDAC]').count()===1,'LDAC logo');ok(await p.evaluate(()=>[...document.images].every(i=>i.complete&&i.naturalWidth>0)),'pictures load');
 await F('fly:out');await F('out:spk');await p.waitForTimeout(450);ok((await hero()).includes('Speakers')&&!/LDAC|kbps|AAC|Codec/.test(await hero()),'wired output has no codec');
 await state('unk');await F('ask');await p.click('#cover [data-a=yes]');ok((await hero()).includes('AAC'),'show codec');
 await F('preset:2');ok((await p.locator('#fly').innerText()).includes('Zoom applied'),'preset');ok((await hero()).includes('55'),'preset volume');await F('undo');ok((await hero()).includes('64'),'undo');
 await F('fly:in');await F('in:wh');await p.waitForTimeout(450);ok((await win()).includes('lowers music quality'),'headset mic warning');
 await state('gone');ok((await hero()).includes('Speakers'),'fallback');await F('preset:0');ok((await win()).includes('Nothing was changed')&&(await hero()).includes('Speakers'),'preset without its device');
 await state('ldac');await W('go:codec');await p.click('#tray');ok(await p.locator('[data-a=capply]').isDisabled(),'nothing to apply');await W('cod:XQ');ok((await win()).includes('990'),'draft only');await W('capply');await W('go:home');ok((await win()).includes('SBC XQ'),'codec applied');
 await state('aac');ok(await p.locator('#win [data-a="go:codec"]').count()===0,'codec page needs the add-on');
 await W('outs');await p.keyboard.press('Escape');ok(await p.locator('#menu').isHidden(),'Escape closes the list');ok(await p.evaluate(()=>document.activeElement.dataset.a)==='outs','focus returns');
 const v=p.locator('#win [data-r=vol]');await v.focus();await p.keyboard.press('ArrowRight');ok(await v.inputValue()==='66','2% steps');
 await W('go:eq');const before=await p.locator('#graph path').last().getAttribute('d');await p.fill('#win [data-r=g]','6');ok(await p.locator('#graph path').last().getAttribute('d')!==before,'curve follows the numbers');
 await W('go:presets');await W('p:out');await M('opt:2');ok((await win()).includes('Speakers'),'preset editor');await W('current');ok((await win()).includes('EDIFIER'),'current setup');
 await state('noapo');await W('go:eq');ok((await win()).includes('Equalizer APO'),'Equalizer APO missing')};
const sizes=[[1390,740],[1024,700],[700,760],[430,780]].map(([w,h])=>async()=>{const p=await open(w,h);if(await p.locator('#fly').isVisible())await p.click('#tray');
 for(const s of ['ldac','hfp','unk','gone'])for(const theme of [0,1]){await p.selectOption('#scene',s);await p.click('#theme');for(const g of ['home','presets','apps','eq','codec','diag','set']){if(g==='codec'&&s!=='ldac')continue;await p.click(`#win [data-a="go:${g}"]`);
  const bad=await p.evaluate(()=>{const m=document.querySelector('main'),r=m.getBoundingClientRect();if(document.documentElement.scrollWidth>innerWidth||m.scrollWidth>m.clientWidth)return'overflow';const d=[...m.querySelectorAll('.dots button,.band>:not(.dots)')].map(e=>e.getBoundingClientRect());if(d.some((a,i)=>d.some((b,j)=>i<j&&a.left<b.right-1&&b.left<a.right-1&&a.top<b.bottom-1&&b.top<a.bottom-1)))return'overlap';const e=[...m.querySelectorAll('button,input,.card')].find(e=>{const x=e.getBoundingClientRect();return x.width&&(x.right>r.right+1||x.left<r.left-9)});return e?e.outerHTML.slice(0,80):''});ok(!bad,`${w} ${s} ${g}: ${bad}`)}}
 await p.click('#tray');const r=await p.locator('#fly').boundingBox();ok(r.x>=0&&r.y>=0&&r.x+r.width<=w&&r.y+r.height<=h-50,'flyout fits '+w)});
try{await Promise.all([flows,...sizes].map(f=>f()));ok(!errors.length,errors.join('\n'));console.log('PASS',n,'checks')}finally{await b.close()}})().catch(e=>{console.error(e.message);process.exit(1)});
