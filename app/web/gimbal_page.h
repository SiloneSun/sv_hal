#ifndef APP_WEB_GIMBAL_PAGE_H
#define APP_WEB_GIMBAL_PAGE_H
namespace sx_app {
inline constexpr char kGimbalPage[] = R"GIMBAL(<!doctype html>
<html lang="zh-CN"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>云台控制</title><style>
body{font:16px/1.6 system-ui;max-width:900px;margin:auto;padding:24px;color:#24354b;background:#f3f6fa}section{background:white;border:1px solid #dce4ee;border-radius:12px;padding:20px;margin-top:20px}button{font:inherit;padding:10px 16px;margin:6px;border:1px solid #aebfd3;border-radius:7px;cursor:pointer}button:disabled{opacity:.45;cursor:default}a{color:#163e68}#pad{position:relative;width:240px;height:240px;border-radius:50%;background:#edf2f8;border:2px solid #aebfd3;touch-action:none;user-select:none;display:grid;place-items:center}#knob{position:absolute;width:40px;height:40px;border-radius:50%;background:#4285d4;pointer-events:none;left:100px;top:100px}#pad[aria-disabled="true"]{opacity:.4}#movement{display:flex;gap:28px;align-items:center;flex-wrap:wrap}.roll{touch-action:none;user-select:none}pre{white-space:pre-wrap;overflow-wrap:anywhere}.hint{color:#58697c;font-size:14px}#notice{min-height:50px}
</style></head><body>
<nav><a href="/">相机控制 / 测试中心</a> · 云台控制</nav><h1>云台控制</h1>
<p class="hint">独立于预览和录像。初始化只建立通信；电机需要单独开启。设备物理供电须已就绪。</p>
<section><h2>通信与电机</h2><div id="actions">
<button data-operation="initialize" disabled>初始化通信</button><button data-operation="release" disabled>释放通信</button>
<button data-operation="enable" disabled>开启电机</button><button data-operation="disable" disabled>关闭电机</button>
<button data-operation="refresh" disabled>刷新设备状态</button><button data-operation="recenter" disabled>回中</button>
<button data-operation="stop" disabled>停止手动移动</button></div><p id="notice" role="status">正在读取状态…</p>
<p class="hint">请求接收与执行成功分开显示。回中成功仅表示指令收到应答；零速应答不证明机械已经静止，也不保证取消其他自动动作。电机状态未确认时，可稍后刷新设备状态。</p></section>
<section><h2>摇杆</h2><label>速度：<output id="speed-label">50%</output> <input id="speed" type="range" min="0" max="100" value="50"></label>
<p class="hint" id="deadzone">速度为归一化百分比，不是度/秒。</p><div id="movement"><div id="pad" aria-label="按住拖动控制航向与俯仰" aria-disabled="true"><span>航向 / 俯仰</span><div id="knob"></div></div>
<div><button class="roll" id="roll-minus" disabled>按住：横滚 −</button><button class="roll" id="roll-plus" disabled>按住：横滚 ＋</button></div></div>
<p class="hint">按住持续移动，松开、失焦或离开页面请求停止。断连后板端按输入有效期请求停止，不保证在该时间内机械静止。轴正负方向须以上板结果核对。</p></section>
<section><h2>设备状态</h2><p class="hint">显示最近一次通信结果，不是持续测量；电机状态可用“刷新设备状态”重新查询。</p><pre id="state">尚未读取</pre></section>
<script>
'use strict';
let session=null, snapshot=null, freshAt=0, hold=null, localBusy=false, polling=false, command=null;
const byId=id=>document.getElementById(id), actionButtons=[...document.querySelectorAll('[data-operation]')];
function show(text){byId('notice').textContent=text;}
function ready(){return snapshot&&session&&Date.now()-freshAt<1500&&snapshot.accepting&&snapshot.supported;}
function movable(){return ready()&&!localBusy&&!command&&!snapshot.busy&&!snapshot.stop_unconfirmed&&!snapshot.link_fault&&snapshot.initialized&&snapshot.motors_known&&snapshot.motors_enabled;}
function render(){
    const active=ready(), s=snapshot||{};
    for(const button of actionButtons){
        const op=button.dataset.operation;
        let allowed=active&&!localBusy&&!command&&!s.busy&&!hold;
        if(op==='initialize')allowed=allowed&&!s.initialized;
        else allowed=allowed&&s.initialized;
        if(['enable','disable','refresh','recenter'].includes(op))allowed=allowed&&!s.link_fault;
        if(op==='recenter')allowed=allowed&&s.recenter&&s.motors_known&&s.motors_enabled&&!s.stop_unconfirmed;
        if(op==='stop')allowed=active&&s.initialized;
        button.disabled=!allowed;
    }
    byId('pad').setAttribute('aria-disabled',String(!movable()||!s.yaw||!s.pitch));
    byId('roll-minus').disabled=byId('roll-plus').disabled=!movable()||!s.roll;
    if(s.minimum_speed!==undefined)byId('deadzone').textContent='归一化速度，绝对值低于 '+Math.round(s.minimum_speed*100)+'% 按停止处理；小幅拖动或低速度设置可能不移动。';
}
async function post(operation, params={}, currentSession=session){
    const response=await fetch('/api/gimbal/control',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded','X-SV-HAL-Session':currentSession},body:new URLSearchParams({operation,...params}),cache:'no-store',keepalive:operation==='relinquish'});
    const value=await response.json();if(!response.ok)throw new Error(value.error||('操作失败：'+(value.status??response.status)));return value;
}
function endHold(){
    const previous=hold;hold=null;
    byId('knob').style.transform='translate(0px,0px)';
    if(previous){previous.active=false;if(previous.token)post('relinquish',{token:previous.token},previous.session).catch(()=>show('停止请求未送达；等待板端输入超时处理。'));}
    render();
}
async function beginHold(event, axes){
    event.preventDefault();if(hold||!movable())return;
    const current={active:true,token:null,sequence:0,axes,session,pointer:event.pointerId,sending:false};hold=current;
    event.currentTarget.setPointerCapture(event.pointerId);
    try{
        const value=await post('acquire',{},current.session);current.token=value.token;
        if(!current.active||hold!==current){await post('relinquish',{token:current.token},current.session);return;}
        await pump();
    }catch(error){if(hold===current)endHold();show(error.message);}
    render();
}
async function pump(){
    const current=hold;if(!current||!current.active||!current.token||current.sending)return;
    if(!ready()||session!==current.session){endHold();return;}
    current.sending=true;
    try{await post('input',{token:current.token,sequence:String(++current.sequence),yaw:String(Math.round(current.axes.yaw*100)),pitch:String(Math.round(current.axes.pitch*100)),roll:String(Math.round(current.axes.roll*100)),speed:byId('speed').value},current.session);}
    catch(error){if(hold===current)endHold();show(error.message);}
    finally{current.sending=false;}
}
function padAxes(event){
    const rect=byId('pad').getBoundingClientRect();let yaw=(event.clientX-rect.left-rect.width/2)/(rect.width/2),pitch=-(event.clientY-rect.top-rect.height/2)/(rect.height/2);
    const scale=Math.max(1,Math.hypot(yaw,pitch));yaw/=scale;pitch/=scale;
    byId('knob').style.transform='translate('+(yaw*90)+'px,'+(-pitch*90)+'px)';return{yaw,pitch,roll:0};
}
async function poll(){
    if(polling)return;polling=true;
    try{
        const response=await fetch('/api/gimbal/status',{cache:'no-store'});if(!response.ok)throw new Error('云台控制不可用');const value=await response.json();
        if(session&&value.session!==session){endHold();command=null;show('服务已重启，请重新操作。');}
        session=value.session;snapshot=value;freshAt=Date.now();byId('state').textContent=JSON.stringify(value,null,2);
        if(command){
            if(value.cancelled_id===command.id){show('请求 #'+command.id+' 已被停止操作取消。');command=null;}
            else if(value.completed_id===command.id){show('请求 #'+command.id+(value.completed_status===0?' 执行成功（协议结果）':' 执行失败：'+value.completed_status));command=null;}
            else if(Date.now()-command.at>10000){show('等待结果超时；不自动重发，请查看设备状态。');command=null;}
        }else if(value.stop_unconfirmed)show('停止未确认；请检查通信，禁止继续摇杆移动。');
        else if(!value.supported)show('当前平台未实现云台。');
        else if(!value.initialized&&!localBusy)show('通信未初始化。');
    }catch(error){freshAt=0;endHold();show(error.message);}
    finally{polling=false;render();}
}
async function issue(operation){
    if(operation==='stop')endHold();else if(localBusy||command)return;
    localBusy=true;render();
    try{const value=await post(operation);command={id:value.id,at:Date.now()};show('请求 #'+value.id+' 已接收，等待执行。');}
    catch(error){show(error.message);}finally{localBusy=false;render();}
}
for(const button of actionButtons)button.addEventListener('click',()=>issue(button.dataset.operation));
byId('pad').addEventListener('pointerdown',event=>{if(movable())beginHold(event,padAxes(event));});
byId('pad').addEventListener('pointermove',event=>{if(hold&&hold.pointer===event.pointerId)hold.axes=padAxes(event);});
for(const [id,roll]of [['roll-minus',-1],['roll-plus',1]])byId(id).addEventListener('pointerdown',event=>beginHold(event,{yaw:0,pitch:0,roll}));
for(const id of ['pad','roll-minus','roll-plus'])for(const name of ['pointerup','pointercancel','lostpointercapture'])byId(id).addEventListener(name,event=>{if(hold&&hold.pointer===event.pointerId)endHold();});
byId('speed').addEventListener('input',()=>{byId('speed-label').textContent=byId('speed').value+'%';pump();});
window.addEventListener('blur',endHold);window.addEventListener('pagehide',endHold);
document.addEventListener('visibilitychange',()=>{if(document.hidden)endHold();});
setInterval(pump,100);setInterval(poll,400);setInterval(()=>{if(!ready()){endHold();render();}},200);poll();
</script></body></html>)GIMBAL";
}
#endif
