#ifndef SX_APP_WEB_PAGE_H
#define SX_APP_WEB_PAGE_H

namespace sx_app {
inline constexpr char kCameraWebPage[] = R"SVWEB(<!doctype html>
<html lang="zh-CN"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>相机调试控制台</title><style>
:root{font-family:system-ui,-apple-system,sans-serif;color:#24354b;background:#f3f6fa;line-height:1.5}*{box-sizing:border-box}body{max-width:1120px;margin:0 auto;padding:28px 20px 48px}header,.section-heading{display:flex;justify-content:space-between;align-items:center;gap:16px}h1{font-size:26px;margin:0}h2{font-size:19px;margin:0}p{margin:8px 0;color:#58697c}section,.overview{background:#fff;border:1px solid #dce4ee;border-radius:12px;padding:22px;margin-top:18px}.overview{display:grid;grid-template-columns:repeat(3,1fr);gap:20px}.metric-label{display:block;font-size:13px;color:#63758b;margin-bottom:5px}.metric-value{font-size:16px;font-weight:600}.feature-grid{display:grid;grid-template-columns:1fr 1fr;gap:18px}.feature-grid section{min-width:0}.feature-info{min-height:64px;margin:16px 0;color:#344b65;white-space:pre-line}.row{display:flex;flex-wrap:wrap;align-items:flex-start;gap:12px}.actions{display:grid;grid-template-columns:1fr 1fr;gap:14px}.action{display:flex;flex-direction:column;gap:6px;min-width:0}select,input{font:inherit;max-width:100%;padding:8px;border:1px solid #aebfd3;border-radius:6px}label{display:flex;flex-direction:column;gap:5px;font-size:13px}.draft{margin:16px 0;padding:14px;background:#f5f8fc;border-radius:8px}.draft .row{margin:10px 0}button{font:inherit;font-size:14px;padding:10px 14px;border:1px solid #aebfd3;border-radius:7px;background:#f5f8fc;color:#163e68;cursor:pointer}button:hover:enabled{background:#e8f0fa}button:focus-visible,summary:focus-visible{outline:3px solid #4285d4;outline-offset:3px}button:disabled{color:#7f8b9b;background:#f3f5f7;border-color:#e1e6ec;cursor:default}.reason{font-size:12px;min-height:36px;color:#64748b}.badge{display:inline-block;padding:5px 10px;border-radius:6px;background:#edf1f6;font-size:13px;white-space:nowrap}.good{color:#17633c;background:#e7f4ec}.bad{color:#a52d28;background:#fbeceb}.busy{color:#805c13;background:#fff3d8}#status-notice{padding:10px 14px;border-radius:8px;margin-top:16px;background:#edf2f8;color:#53677f}#operation-progress{font-weight:600;margin:14px 0}pre{white-space:pre-wrap;word-break:break-word;font:13px/1.7 ui-monospace,monospace;color:#52657c}#events{max-height:260px;overflow:auto;margin-bottom:0;border-top:1px solid #edf0f4;padding-top:12px}details{margin-top:18px}summary{cursor:pointer;font-weight:600}small{color:#64748b}.secondary{background:white} @media(max-width:720px){body{padding:20px 14px}.feature-grid{grid-template-columns:1fr;gap:0}.overview{grid-template-columns:1fr;gap:14px}header{align-items:flex-start}section,.overview{padding:18px}.section-heading{flex-wrap:wrap}}
[hidden]{display:none!important}.tabs{display:flex;gap:10px;margin-top:18px}.tabs [aria-selected="true"]{background:#163e68;color:white}.test-log{max-height:320px;overflow:auto}
</style></head><body>
<header><div><h1>相机调试控制台</h1><p>预览与录像控制 · 画面显示在设备屏幕上</p></div><span id="connection" class="badge" role="status">连接中…</span></header>
<div id="status-notice" role="status">正在读取设备状态，操作暂不可用。</div>
<nav class="tabs" role="tablist" aria-label="调试功能">
<button id="tab-camera" role="tab" aria-controls="camera-panel" aria-selected="true">相机控制</button>
<button id="tab-tests" role="tab" aria-controls="tests-panel" aria-selected="false" tabindex="-1">测试中心</button>
<a href="/gimbal">云台控制</a>
</nav>
<div id="camera-panel" role="tabpanel" aria-labelledby="tab-camera">
<div class="overview" aria-label="相机概况">
<div><span class="metric-label">当前 Sensor 输出</span><span class="metric-value" id="sensor-summary">等待状态</span></div>
<div><span class="metric-label">相机控制</span><span class="metric-value" id="control-summary">等待状态</span></div>
<div><span class="metric-label">最近一次状态更新</span><span class="metric-value" id="updated-at">尚未更新</span></div>
</div>
<div class="feature-grid">
<section><div class="section-heading"><h2>预览</h2><span id="preview-badge" class="badge">等待状态</span></div>
<div id="preview-summary" class="feature-info">等待设备响应</div><div class="actions">
<div class="action"><button disabled data-command="prepare_preview" aria-describedby="reason-prepare_preview">准备预览</button><span class="reason" id="reason-prepare_preview"></span></div><div class="action"><button disabled data-command="start_preview" aria-describedby="reason-start_preview">启动预览</button><span class="reason" id="reason-start_preview"></span></div><div class="action"><button disabled data-command="stop_preview" aria-describedby="reason-stop_preview">停止预览</button><span class="reason" id="reason-stop_preview"></span></div><div class="action"><button disabled data-command="release_preview" aria-describedby="reason-release_preview">释放预览</button><span class="reason" id="reason-release_preview"></span></div>
</div><small>准备仅申请资源；停止后保留资源，释放后回收资源。</small></section>
<section><div class="section-heading"><h2>录像</h2><span id="recording-badge" class="badge">等待状态</span></div>
<div id="recording-summary" class="feature-info">等待设备响应</div><details class="draft" open><summary>下次准备参数</summary><p><small>仅在“准备录像”时生效；修改已准备的录像需先停止、释放。当前帧率固定 30 fps。</small></p>
<div class="row"><label>编码格式<select id="draft-codec"><option>H264</option><option>H265</option><option>MJPEG</option></select></label><label>录像尺寸<select id="draft-size"><option value="automatic">自动最大尺寸</option></select></label></div>
<div class="row"><label>码率方式<select id="draft-bitrate-mode"><option value="recommended">建议码率</option><option value="explicit">手动码率</option></select></label><label>手动码率（bit/s）<input id="draft-bitrate" type="number" min="1" max="4294967295" step="1" value="20000000" disabled></label></div>
<div class="action"><button disabled data-command="query_recording_capabilities" aria-describedby="reason-query_recording_capabilities">查询支持尺寸</button><span class="reason" id="reason-query_recording_capabilities"></span></div><small id="capability-note">尚未查询；可先用自动参数准备录像，再查询支持尺寸。列表可保留到释放后，用于下一次准备。</small></details><div class="actions">
<div class="action"><button disabled data-command="prepare_recording" aria-describedby="reason-prepare_recording">准备录像</button><span class="reason" id="reason-prepare_recording"></span></div><div class="action"><button disabled data-command="start_recording" aria-describedby="reason-start_recording">开始录像</button><span class="reason" id="reason-start_recording"></span></div><div class="action"><button disabled data-command="stop_recording" aria-describedby="reason-stop_recording">停止录像</button><span class="reason" id="reason-stop_recording"></span></div><div class="action"><button disabled data-command="release_recording" aria-describedby="reason-release_recording">释放录像</button><span class="reason" id="reason-release_recording"></span></div>
</div><small>准备时自动选择当前方向的最大支持尺寸和建议码率。</small></section>
</div>
<section><div class="section-heading"><h2>最近操作</h2><button id="refresh" class="secondary">立即刷新状态</button></div>
<div id="operation-progress" role="status" aria-live="polite">尚未提交操作</div>
<small>请求已接收不代表执行成功；连接中断或等待超时不会自动重发。</small>
<pre id="events" aria-label="操作记录"></pre></section>
<section><h2>恢复与诊断</h2><p id="recovery-summary">等待设备状态</p><div class="row">
<div class="action"><button disabled data-command="retry_reconfiguration" aria-describedby="reason-retry_reconfiguration">恢复重配前配置</button><span class="reason" id="reason-retry_reconfiguration"></span></div>
</div><details><summary>查看详细状态与错误码</summary><pre id="state">等待设备响应</pre></details></section>
</div>
<div id="tests-panel" role="tabpanel" aria-labelledby="tab-tests" hidden>
<section><div class="section-heading"><h2>板端自动测试</h2><span id="test-badge" class="badge">等待状态</span></div>
<p>开始前停止预览并释放现有资源；正在录像时不能开始。结束后保持资源已释放。关闭网页不停止测试。</p>
<div class="row">
<label>测试用例<select id="test-case"><option value="preview_cycle">预览生命周期循环</option><option value="recording_cycle">录像生命周期循环</option><option value="combined_cycle">预览与录像交叉操作</option><option value="rotation_cycle">模拟横竖屏切换循环</option><option value="monkey">Monkey 随机操作</option></select></label>
<label id="test-rounds-field">轮数（1～10000）<input id="test-rounds" type="number" min="1" max="10000" step="1" value="10"></label>
<label>步骤间隔（ms，100～60000）<input id="test-interval" type="number" min="100" max="60000" step="1" value="200"></label>
<label id="test-operations-field" hidden>随机操作数（1～10000）<input id="test-operations" type="number" min="1" max="10000" step="1" value="100"></label>
<label id="test-seed-field" hidden>随机种子（0～4294967295）<input id="test-seed" type="number" min="0" max="4294967295" step="1" value="1"></label>
<label><span id="test-active-label">每次启动后保持（ms，1000～5000）</span><input id="test-active" type="number" min="1000" max="5000" step="1" value="1000"></label>
</div><div class="row" style="margin-top:16px"><button id="test-start" disabled>开始测试</button><button id="test-stop" disabled>停止测试并清理</button></div>
<p id="test-notice" role="status">正在查询板端测试状态</p>
<small>失败即停；每步超时30秒，正在执行的硬件调用不能被强制打断。录像测试使用2 Mbit/s，每次关闭后删除本轮文件。结果只验证接口与状态，不验证画质或录像完整性。</small>
</section>
<section><h2>任务进度与结果</h2><pre id="test-summary">尚未查询</pre><pre id="test-steps" class="test-log" aria-label="最近测试步骤"></pre>
<small>仅保留最近64个步骤；详细过程写入现有轮换日志。进程重启后不续跑，页面重连后以板端当前任务为准。Monkey仅选择当前状态允许尝试的操作，遇到异常即停；同种子与相同状态便于重放，硬件时序和屏幕方向仍会影响结果。支持模拟方向的平台上，Monkey会加入横竖屏动作；正在录像时不模拟旋转。测试退出恢复真实方向读取。模块专项和非法调用测试后续接入。</small></section>
</div>
<script>
'use strict';
const kStateFreshnessMs=2000;
let session=null, online=false, sending=false, refreshing=false, timer=null;
let lastStatus=null, statusReceivedAt=0, freshnessTimer=null;
let capabilityCache=null;
const pending=new Map(), buttons=[...document.querySelectorAll('[data-command]')];
const labels={test_portrait:'模拟竖屏并检查',test_landscape:'模拟横屏并检查',test_orientation_release:'恢复真实屏幕方向来源',query_recording_capabilities:'查询支持尺寸',prepare_preview:'准备预览',start_preview:'启动预览',stop_preview:'停止预览',release_preview:'释放预览',prepare_recording:'准备录像',start_recording:'开始录像',stop_recording:'停止录像',release_recording:'释放录像',retry_reconfiguration:'恢复重配前配置'};
const errors={'-1':'能力不支持','-2':'参数无效','-3':'版本不兼容','-4':'状态不允许或操作异常','-5':'操作忙，请确认状态后再操作','-6':'资源占用或配置冲突','-7':'内存不足','-8':'节点创建失败'};
const reasons={exclusively_owned:'测试任务正在使用相机，请到测试中心停止任务',closed:'控制入口正在关闭',executing:'正在执行相机操作',rotating:'正在协调屏幕方向',queued:'已有操作等待执行',state_unavailable:'状态尚未确认，请刷新',not_prepared:'请先准备此功能',already_prepared:'已经准备完成',already_running:'已经在运行',not_running:'当前没有运行',stop_first:'请先停止此功能',no_resources:'没有需要释放的资源',preview_cleanup_required:'请先释放预览的异常资源',recording_cleanup_required:'请先释放录像并恢复源配置',recovery_required:'请先恢复重配前配置',recovery_unavailable:'无法直接恢复，请先清理残留资源',nothing_to_recover:'没有待恢复的重配'};

function errorText(code){return errors[String(code)]||'操作失败';}
function append(message){
    const el=document.getElementById('events');
    const lines=el.textContent.split('\n').filter(Boolean);
    lines.push(new Date().toLocaleTimeString()+' '+message);
    el.textContent=lines.slice(-40).join('\n');
    el.scrollTop=el.scrollHeight;
}
function showProgress(message,tone=''){
    const el=document.getElementById('operation-progress');
    el.textContent=message;
    el.className=tone;
}
function updateStatusNotice(){
    let message='状态已更新，可根据按钮提示操作。';
    if(!online)message='连接中断或状态未确认，保留上次显示内容；操作暂不可用。';
    else if(!lastStatus||Date.now()-statusReceivedAt>=kStateFreshnessMs)message='状态已过期，显示内容可能发生变化；请刷新或等待重新连接。';
    else if(lastStatus.exclusively_owned)message='测试任务正在使用相机，普通操作暂不可用；可到测试中心查看或停止。';
    else if(!lastStatus.accepting)message='控制入口正在关闭，暂不接受新操作。';
    else if(lastStatus.state_query_status!==0)message='相机状态查询失败，当前显示可能为旧状态；请等待刷新。';
    else if(lastStatus.active_request!=='0')message='相机正在执行请求 #'+lastStatus.active_request+'，显示上一次完成后的状态。';
    else if(lastStatus.polling_rotation)message='正在协调屏幕方向，完成后自动更新状态。';
    else if(lastStatus.pending_requests>0)message='已有 '+lastStatus.pending_requests+' 项操作排队，等待执行。';
    document.getElementById('status-notice').textContent=message;
}
function clearCapabilities(message){
    capabilityCache=null;
    const select=document.getElementById('draft-size');
    select.replaceChildren();
    const option=document.createElement('option');option.value='automatic';option.textContent='自动最大尺寸';select.appendChild(option);select.value='automatic';
    document.getElementById('capability-note').textContent=message;
}
function acceptCapabilities(caps){
    if(!caps||caps.codec!==document.getElementById('draft-codec').value||caps.fps_num!==30||caps.fps_den!==1||!caps.sensor||!Array.isArray(caps.profiles))return;
    const sensor=lastStatus&&lastStatus.camera.sensor;
    if(sensor&&(sensor.width!==caps.sensor.width||sensor.height!==caps.sensor.height))return;
    clearCapabilities('已查询 '+caps.profiles.length+' 项尺寸。列表为查询时快照，准备时重新校验；建议码率单位 bit/s。');
    capabilityCache=caps;
    const select=document.getElementById('draft-size');
    for(const profile of caps.profiles){
        if(!Number.isInteger(profile.width)||!Number.isInteger(profile.height)||profile.width<=0||profile.height<=0)continue;
        const option=document.createElement('option');option.value=profile.width+'x'+profile.height;
        option.textContent=profile.width+'×'+profile.height+' · 建议 '+profile.recommended_bitrate_bps+' bit/s';select.appendChild(option);
    }
}
function recordingForm(operation){
    const form=new URLSearchParams({operation});
    if(operation!=='prepare_recording'&&operation!=='query_recording_capabilities')return form;
    form.set('codec',document.getElementById('draft-codec').value);form.set('fps_num','30');form.set('fps_den','1');
    if(operation==='query_recording_capabilities')return form;
    const size=document.getElementById('draft-size').value;
    if(size==='automatic'){form.set('size_mode','automatic');}
    else{
        const profile=capabilityCache&&capabilityCache.profiles.find(p=>p.width+'x'+p.height===size);
        if(!profile)throw new Error('所选尺寸缺少有效支持列表，请重新查询');
        form.set('size_mode','explicit');form.set('width',String(profile.width));form.set('height',String(profile.height));
    }
    const mode=document.getElementById('draft-bitrate-mode').value;form.set('bitrate_mode',mode);
    if(mode==='explicit'){
        const text=document.getElementById('draft-bitrate').value;
        if(!/^[0-9]+$/.test(text)||!Number.isSafeInteger(Number(text))||Number(text)<1||Number(text)>4294967295)throw new Error('码率须为 1～4294967295 的整数，单位 bit/s');
        form.set('bitrate_bps',text);
    }
    return form;
}
function buttonBlockReason(operation){
    if(!online)return '设备未连接，正在查询';
    if(sending)return '正在提交操作';
    if(pending.size)return '等待当前操作执行结果';
    if(!lastStatus||Date.now()-statusReceivedAt>=kStateFreshnessMs)return '状态尚未确认，请刷新';
    if(!lastStatus.accepting)return reasons.closed;
    const hint=lastStatus.operations&&lastStatus.operations[operation];
    if(!hint||hint.enabled!==true)return (hint&&reasons[hint.reason])||reasons.state_unavailable;
    return '';
}
function updateButtons(){
    updateStatusNotice();
    if(typeof updateTestButtons==='function')updateTestButtons();
    const draftBusy=!online||sending||pending.size>0;
    for(const id of ['draft-codec','draft-size','draft-bitrate-mode'])document.getElementById(id).disabled=draftBusy;
    document.getElementById('draft-bitrate').disabled=draftBusy||document.getElementById('draft-bitrate-mode').value!=='explicit';
    for(const button of buttons){
        const reason=buttonBlockReason(button.dataset.command);
        button.disabled=reason!=='';
        button.title=reason;
        document.getElementById('reason-'+button.dataset.command).textContent=reason;
    }
}
async function request(path,options={}){
    const controller=new AbortController();
    const timeout=setTimeout(()=>controller.abort(),4000);
    try{
        const response=await fetch(path,{...options,cache:'no-store',signal:controller.signal});
        let data;
        try{data=await response.json();}catch(e){throw new Error('设备返回了无法解析的响应');}
        if(!response.ok){const error=new Error(data.error||('HTTP '+response.status));error.status=response.status;throw error;}
        return data;
    }finally{clearTimeout(timeout);}
}
function size(value){return value?value.width+'×'+value.height:'不可用';}
function featureState(prepared,running,cleanup){return cleanup?'异常，待清理':running?'运行中':prepared?'已准备':'未准备';}
function render(data){
    const c=data.camera;
    const rec=c.recording?size(c.recording)+' / '+c.recording.codec+' / '+c.recording.bitrate_bps+' bit/s':'未准备';
    const busy=data.exclusively_owned?'测试任务使用中':data.active_request!=='0'?'正在执行 #'+data.active_request:(data.polling_rotation?'正在协调屏幕方向':'空闲');
    document.getElementById('sensor-summary').textContent=size(c.sensor)+(c.sensor?' · '+c.sensor.fps_num+'/'+c.sensor.fps_den+' fps':'');
    document.getElementById('control-summary').textContent=busy+' · 排队 '+data.pending_requests+' 项';
    document.getElementById('updated-at').textContent=new Date().toLocaleTimeString();
    for(const feature of ['preview','recording']){
        const badge=document.getElementById(feature+'-badge');
        const cleanup=c[feature+'_cleanup_required'],running=c[feature+'_running'],prepared=c[feature+'_prepared'];
        badge.textContent=featureState(prepared,running,cleanup);
        badge.className='badge '+(cleanup?'bad':running?'good':prepared?'busy':'');
    }
    document.getElementById('preview-summary').textContent='输出尺寸：'+size(c.preview_output)+'\n资源：'+(c.preview_resources_present?'已保留':'未申请');
    document.getElementById('recording-summary').textContent=c.recording?'编码尺寸：'+size(c.recording)+' · '+c.recording.codec+'\n码率：'+c.recording.bitrate_bps+' bit/s':'尚未选择生效的录像配置';
    let recovery='当前没有需要恢复的重配。';
    if(c.test_rotation!==undefined&&c.test_rotation!==null&&!data.exclusively_owned)recovery='测试清理未完成，仍保留模拟屏幕方向。请停止并释放残留资源，完成后自动恢复真实方向读取。';
    else if(c.preview_preparation_restore_pending)recovery='预览准备失败，原录像预热尚待恢复。请恢复配置或释放预览完成清理。';
    else if(c.source_restore_pending)recovery='录像准备未完成，源配置需要恢复。请按按钮提示释放录像或恢复配置。';
    else if(c.reconfiguration_status!==0||c.automatic_reconfiguration_status!==0)recovery='屏幕方向调整遇到问题，请按按钮提示恢复重配前配置。';
    else if(c.preview_cleanup_required||c.recording_cleanup_required)recovery='存在未完成的资源清理，请先使用对应功能的停止或释放按钮。';
    document.getElementById('recovery-summary').textContent=recovery;
    document.getElementById('state').textContent=[
        '控制：'+busy+'；排队 '+data.pending_requests+' 项',
        '预览：'+featureState(c.preview_prepared,c.preview_running,c.preview_cleanup_required)+'；输出 '+size(c.preview_output),
        'Sensor：'+size(c.sensor)+(c.sensor?' / '+c.sensor.fps_num+'/'+c.sensor.fps_den+' fps':''),
        '录像：'+featureState(c.recording_prepared,c.recording_running,c.recording_cleanup_required)+'；'+rec,
        '预览资源保留：'+c.preview_resources_present+'；录像资源保留：'+c.recording_resources_present,
        '录像失败标志：'+c.recording_failed+'；源配置待恢复：'+c.source_restore_pending,
        '状态查询：'+data.state_query_status+'；Sensor查询：'+c.sensor_query_status+'；预览输出查询：'+c.preview_query_status,
        '预览清理：'+c.preview_cleanup_status+'；录像清理：'+c.recording_cleanup_status,
        '重配恢复：'+c.reconfiguration_status+'；自动调整：'+c.automatic_reconfiguration_status+'；方向轮询：'+data.rotation_poll_status
    ].join('\n');
}
async function readStatus(){
    const requestedAt=Date.now();
    const data=await request('/api/status');
    if(!data||typeof data.session!=='string'||!data.camera||!data.operations)throw new Error('状态响应不完整');
    return {data,requestedAt};
}
function applyStatus(value){
    const data=value.data;
    if((session&&session!==data.session)||(capabilityCache&&data.camera.sensor&&(data.camera.sensor.width!==capabilityCache.sensor.width||data.camera.sensor.height!==capabilityCache.sensor.height)))clearCapabilities('服务或Sensor模式变化，请重新查询支持尺寸。');
    if(session&&session!==data.session){append('服务已重启，旧请求结果不可再查询；请先核对当前状态。');if(pending.size)showProgress('服务已重启，旧操作结果无法确认','bad');pending.clear();}
    session=data.session;
    lastStatus=data;
    // 从请求开始计时，慢响应不能把已经过旧的快照重新变成新状态。
    statusReceivedAt=value.requestedAt;
    online=true;
    render(data);
    const badge=document.getElementById('connection');
    badge.textContent=data.accepting?'已连接':'正在关闭';
    badge.className='badge '+(data.accepting?'good':'bad');
    clearTimeout(freshnessTimer);
    freshnessTimer=setTimeout(updateButtons,Math.max(0,kStateFreshnessMs-(Date.now()-statusReceivedAt)));
}
async function checkResults(){
    let finished=false;
    const queriedSession=session;
    for(const [id,operation] of [...pending]){
        try{
            const result=await request('/api/requests/'+id+'?session='+encodeURIComponent(queriedSession));
            if(result.session!==queriedSession){pending.delete(id);finished=true;showProgress('#'+id+' 服务会话变化，结果无法确认','bad');append('#'+id+' 服务会话变化，结果无法确认；不会自动重发。');continue;}
            if(result.state==='completed'){
                if(operation==='query_recording_capabilities'&&result.camera_status===0)acceptCapabilities(result.capabilities);
                showProgress('#'+id+' '+labels[operation]+'：'+(result.camera_status===0?'执行成功':errorText(result.camera_status)+'（'+result.camera_status+'）'),result.camera_status===0?'good':'bad');
                append('#'+id+' '+labels[operation]+'：'+(result.camera_status===0?'成功':errorText(result.camera_status)+'，状态码 '+result.camera_status));
                pending.delete(id);finished=true;
            }else if(result.state==='cancelled'){
                showProgress('#'+id+' '+labels[operation]+'：已取消','bad');
                append('#'+id+' 已因应用关闭取消');pending.delete(id);finished=true;
            }else if(result.state==='executing'||result.state==='queued'){
                showProgress('#'+id+' '+labels[operation]+'：'+(result.state==='executing'?'正在执行':'等待执行'),'busy');
            }
        }catch(e){
            if(e.status===404||e.status===409){showProgress('#'+id+' 结果已过期或会话变化，无法确认','bad');append('#'+id+' 结果已过期或服务会话变化，无法确认结果；不会自动重发。');pending.delete(id);finished=true;}
            else{throw e;}
        }
    }
    return finished;
}
async function refresh(){
    if(refreshing)return;
    refreshing=true;
    try{
        applyStatus(await readStatus());
        // 结果可能比刚收到的状态新，完成后再取一次状态才能恢复按钮。
        if(await checkResults()){
            lastStatus=null;
            updateButtons();
            applyStatus(await readStatus());
        }
        if(typeof refreshTests==='function')await refreshTests();
    }catch(e){
        online=false;lastStatus=null;statusReceivedAt=0;
        document.getElementById('connection').textContent='连接中断或状态未确认，稍后自动查询';
        document.getElementById('connection').className='badge bad';
    }finally{refreshing=false;updateButtons();}
}
async function submit(operation){
    if(buttonBlockReason(operation)!=='')return;
    let form;
    try{form=recordingForm(operation);}catch(e){showProgress(e.message,'bad');return;}
    sending=true;
    showProgress(labels[operation]+'：正在提交','busy');
    const submittedSession=session;
    lastStatus=null;
    updateButtons();
    try{
        const data=await request('/api/commands',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded','X-SV-HAL-Session':submittedSession},body:form});
        if(data.session!==submittedSession||session!==submittedSession){showProgress('提交期间服务会话变化，结果无法确认','bad');append('提交期间服务会话变化，无法确认旧请求结果；不会自动重发。');return;}
        pending.set(data.id,operation);
        showProgress('#'+data.id+' '+labels[operation]+'：已接收，等待执行','busy');
        append('#'+data.id+' '+labels[operation]+'：已接收，等待执行');
    }catch(e){
        if(e.status){showProgress(labels[operation]+'：请求被拒绝','bad');append(labels[operation]+'：请求被拒绝，'+e.message);}
        else{showProgress(labels[operation]+'：提交结果未知，请核对状态','bad');append(labels[operation]+'：连接超时或中断，是否接收未知；不会自动重发，请核对设备状态。');}
    }finally{sending=false;await refresh();updateButtons();}
}
buttons.forEach(button=>button.addEventListener('click',()=>submit(button.dataset.command)));
document.getElementById('refresh').addEventListener('click',refresh);
document.getElementById('draft-codec').addEventListener('change',()=>clearCapabilities('编码格式变化，请重新查询支持尺寸。'));
document.getElementById('draft-bitrate-mode').addEventListener('change',updateButtons);
updateButtons();
async function poll(){await refresh();timer=setTimeout(poll,500);}poll();
</script><script src="/testing.js"></script></body></html>)SVWEB";
}
#endif
