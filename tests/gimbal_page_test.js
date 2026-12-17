'use strict';
const fs=require('fs'),vm=require('vm'),assert=require('assert');
const source=fs.readFileSync('app/web/gimbal_page.h','utf8').match(/<script>([\s\S]*?)<\/script>/)[1];
const elements=new Map(),actions=['initialize','release','enable','disable','refresh','recenter','stop'].map(operation=>({dataset:{operation},disabled:true,listeners:{},addEventListener(name,fn){this.listeners[name]=fn;}}));
function element(id){if(!elements.has(id))elements.set(id,{value:id==='speed'?'50':'',textContent:'',style:{},listeners:{},setAttribute(k,v){this[k]=v;},addEventListener(k,fn){this.listeners[k]=fn;},setPointerCapture(){},getBoundingClientRect(){return{left:0,top:0,width:240,height:240};}});return elements.get(id);}
const requests=[],timers=[],events={},documentEvents={};
let deferredAcquire=null,deferAcquire=false;
const device={session:'session1',supported:true,accepting:true,busy:false,owned:false,stop_unconfirmed:false,initialized:true,motors_known:true,motors_enabled:true,link_fault:false,minimum_speed:.1,yaw:true,pitch:true,roll:true,recenter:true,completed_id:'0',cancelled_id:'0',completed_status:0};
const context=vm.createContext({URLSearchParams,Math,Date,JSON,String,Error,console,
    document:{hidden:false,getElementById:element,querySelectorAll:()=>actions,addEventListener(k,fn){documentEvents[k]=fn;}},
    window:{addEventListener(k,fn){events[k]=fn;}},setInterval(fn,ms){timers.push({fn,ms});return timers.length;},
    fetch:async(url,options)=>{
        if(url==='/api/gimbal/status')return{ok:true,json:async()=>({...device})};
        const params=Object.fromEntries(options.body);requests.push(params);
        if(params.operation==='acquire'&&deferAcquire)return new Promise(resolve=>{deferredAcquire=()=>resolve({ok:true,json:async()=>({token:'7'})});});
        return{ok:true,json:async()=>params.operation==='acquire'?{token:'8'}:{id:'12',status:0}};
    }});
const flush=async()=>{for(let i=0;i<12;++i)await Promise.resolve();await new Promise(setImmediate);};
async function run(){
    vm.runInContext(source,context);await flush();
    assert.equal(element('pad')['aria-disabled'],'false');
    const pointer={pointerId:1,currentTarget:element('pad'),clientX:240,clientY:120,preventDefault(){}};
    deferAcquire=true;element('pad').listeners.pointerdown(pointer);await flush();
    element('pad').listeners.pointerup(pointer);deferredAcquire();await flush();
    assert(requests.some(x=>x.operation==='relinquish'&&x.token==='7'));
    assert(!requests.some(x=>x.operation==='input')); // 申请尚未完成时松手不能发出移动。
    deferAcquire=false;element('pad').listeners.pointerdown(pointer);await flush();
    let inputs=requests.filter(x=>x.operation==='input');assert.equal(inputs.length,1);assert.equal(inputs[0].yaw,'100');assert.equal(inputs[0].speed,'50');
    element('speed').value='80';element('speed').listeners.input();await flush();
    inputs=requests.filter(x=>x.operation==='input');assert.equal(inputs.at(-1).speed,'80');assert.equal(inputs.at(-1).sequence,'2');
    events.blur();await flush();const count=requests.filter(x=>x.operation==='input').length;
    await timers.find(x=>x.ms===100).fn();await flush();assert.equal(requests.filter(x=>x.operation==='input').length,count);
    assert(requests.some(x=>x.operation==='relinquish'&&x.token==='8'));
    device.stop_unconfirmed=true;await timers.find(x=>x.ms===400).fn();await flush();
    assert.equal(element('pad')['aria-disabled'],'true');assert(element('notice').textContent.includes('停止未确认'));
    console.log('云台页面行为测试通过。');
}
run().catch(error=>{console.error(error);process.exitCode=1;});
