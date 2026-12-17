'use strict';
// 只执行内嵌页面的JS，不编译C++、启动网络服务或访问硬件。
const fs=require('fs'), vm=require('vm'), assert=require('assert');
const header=fs.readFileSync(require('path').join(__dirname,'../app/web/web_page.h'),'utf8');
const script=header.split('<script>')[1].split('</script>')[0].replace(/poll\(\);\s*$/,'');
const names=[...header.matchAll(/data-command="([a-z_]+)"/g)].map(match=>match[1]);
const elements=new Map();
function element(){return {value:'',children:[],replaceChildren(){this.children=[];},appendChild(child){this.children.push(child);},textContent:'',className:'',disabled:false,title:'',scrollTop:0,scrollHeight:0,setAttribute(){},addEventListener(){}};}
const buttons=names.map(name=>({...element(),dataset:{command:name}}));
const context=vm.createContext({console,Date,Map,URLSearchParams,AbortController,setTimeout,clearTimeout,
    document:{createElement:()=>element(),querySelectorAll:()=>buttons,getElementById:(name)=>{if(!elements.has(name))elements.set(name,element());return elements.get(name);}},
    fetch:()=>Promise.reject(new Error('no network in test'))});
vm.runInContext(script,context);
context.document.getElementById('draft-codec').value='H264';
context.document.getElementById('draft-size').value='automatic';
context.document.getElementById('draft-bitrate-mode').value='recommended';
function run(code){return vm.runInContext(code,context);}
function state(overrides={}){
    const operations={};for(const name of names)operations[name]={enabled:false,reason:'not_prepared'};
    operations.prepare_preview={enabled:true,reason:'ready'};
    return {accepting:true,pending_requests:0,active_request:'0',polling_rotation:false,state_query_status:0,operations,...overrides};
}
function install(value){context.fixture=value;run('online=true;sending=false;pending.clear();lastStatus=fixture;statusReceivedAt=Date.now();updateButtons();');}
install(state());
assert.strictEqual(buttons.find(b=>b.dataset.command==='start_preview').disabled,true,'未准备时应禁用启动按钮');
assert.strictEqual(buttons.find(b=>b.dataset.command==='prepare_preview').disabled,false,'允许准备未准备的预览');
assert.ok(elements.get('reason-start_preview').textContent.length>0,'禁用原因应在页面可见');
install(state({operations:Object.fromEntries(names.map(name=>[name,{enabled:false,reason:'executing'}]))}));
assert.ok(buttons.every(b=>b.disabled),'其他客户端执行命令时也禁用操作');
install(state());run('statusReceivedAt=Date.now()-10000;updateButtons();');
assert.ok(buttons.every(b=>b.disabled),'过期快照不能继续启用操作');
install(state());run('online=false;updateButtons();');assert.ok(buttons.every(b=>b.disabled),'断线时禁用操作');
install(state());run('sending=true;updateButtons();');assert.ok(buttons.every(b=>b.disabled),'提交期间禁用重复操作');
install(state());run("pending.set('42','prepare_preview');updateButtons();");assert.ok(buttons.every(b=>b.disabled),'当前页面等待结果时禁用重复操作');
install(state({operations:{release_preview:{enabled:true,reason:'ready'}}}));
assert.strictEqual(buttons.find(b=>b.dataset.command==='release_preview').disabled,false,'后端允许的失败清理入口保持可用');
assert.strictEqual(buttons.find(b=>b.dataset.command==='start_preview').disabled,true,'缺失操作提示应默认禁用');
// 业务状态分别呈现在预览、录像卡片，异常清理优先于旧运行标志。
const camera={preview_prepared:true,preview_running:true,preview_cleanup_required:false,
    preview_resources_present:true,preview_output:{width:302,height:170},sensor:{width:3840,height:2160,fps_num:30,fps_den:1},
    recording_prepared:true,recording_running:false,recording_cleanup_required:false,recording_resources_present:true,
    recording:{width:1920,height:1080,codec:'H264',bitrate_bps:20000000},
    source_restore_pending:false,reconfiguration_status:0,automatic_reconfiguration_status:0};
install(state({camera}));run('render(fixture)');
assert.strictEqual(elements.get('preview-badge').textContent,'运行中');
assert.strictEqual(elements.get('recording-badge').textContent,'已准备');
assert.ok(elements.get('preview-summary').textContent.includes('302×170'));
assert.ok(elements.get('recording-summary').textContent.includes('20000000 bit/s'),'显示实际码率单位');
assert.ok(elements.get('sensor-summary').textContent.includes('3840×2160'));
install(state({camera:{...camera,preview_cleanup_required:true}}));run('render(fixture)');
assert.strictEqual(elements.get('preview-badge').textContent,'异常，待清理');
assert.ok(elements.get('recovery-summary').textContent.includes('未完成的资源清理'));
install(state({camera:{...camera,preview_prepared:false,preview_resources_present:false,preview_preparation_restore_pending:true}}));run('render(fixture)');
assert.ok(elements.get('recovery-summary').textContent.includes('原录像预热尚待恢复'),'预览尚未准备成功也显示旧录像恢复提示');
run('online=false;updateButtons()');
assert.ok(elements.get('status-notice').textContent.includes('保留上次显示内容'),'断线时明确标注旧状态');
install(state({camera}));run('statusReceivedAt=Date.now()-10000;updateButtons()');
assert.ok(elements.get('status-notice').textContent.includes('状态已过期'));

// 草稿仅在准备时传输，支持列表不改变当前录像配置。
context.document.getElementById('draft-size').value='automatic';
assert.strictEqual(run("recordingForm('prepare_recording').get('size_mode')"),'automatic');
assert.strictEqual(run("recordingForm('prepare_recording').get('bitrate_mode')"),'recommended');
assert.strictEqual(run("recordingForm('start_recording').size"),1,'启动不携带草稿配置');
context.caps={codec:'H264',fps_num:30,fps_den:1,sensor:{width:3840,height:2160},profiles:[{width:1920,height:1080,recommended_bitrate_bps:31457280}]};
install(state({camera}));run('acceptCapabilities(caps)');
context.document.getElementById('draft-size').value='1920x1080';
context.document.getElementById('draft-bitrate-mode').value='explicit';
context.document.getElementById('draft-bitrate').value='20000000';
assert.strictEqual(run("recordingForm('prepare_recording').get('width')"),'1920');
assert.strictEqual(run("recordingForm('prepare_recording').get('bitrate_bps')"),'20000000','bit/s不重复换算');
context.document.getElementById('draft-bitrate').value='4294967296';
assert.throws(()=>run("recordingForm('prepare_recording')"));
context.document.getElementById('draft-bitrate').value='-1';
assert.throws(()=>run("recordingForm('prepare_recording')"));
context.document.getElementById('draft-bitrate-mode').value='recommended';
context.fixture=state({session:'test-session',camera:{...camera,sensor:{width:1728,height:3072,fps_num:30,fps_den:1}}});
run('applyStatus({data:fixture,requestedAt:Date.now()})');
assert.strictEqual(run('capabilityCache'),null,'Sensor变化清除旧列表');
assert.strictEqual(context.document.getElementById('draft-size').value,'automatic');

// 结果完成后必须再次读取状态，不能用命令执行前的快照启用按钮。
(async()=>{
    const before=state({session:'test-session',camera:{}});
    const after=state({session:'test-session',camera:{}});
    after.operations.start_preview={enabled:true,reason:'ready'};
    after.operations.prepare_preview={enabled:false,reason:'already_prepared'};
    const responses=[before,{session:'test-session',state:'completed',camera_status:0},after];
    const paths=[];
    context.fetch=async(path)=>{paths.push(path);const body=responses.shift();assert.ok(body,'没有预料之外的请求');return {ok:true,json:async()=>body};};
    install(before);
    run("session='test-session';pending.set('42','prepare_preview');");
    await run('refresh()');
    assert.deepStrictEqual(paths,['/api/status','/api/requests/42?session=test-session','/api/status']);
    assert.strictEqual(buttons.find(b=>b.dataset.command==='start_preview').disabled,false,'结果完成后使用最新快照');
    assert.strictEqual(buttons.find(b=>b.dataset.command==='prepare_preview').disabled,true,'新状态禁止重复准备');
    assert.ok(elements.get('operation-progress').textContent.includes('执行成功'),'执行成功独立展示');
    // 排队和执行中结果保持跟踪，不误报为成功；网络失败不抹去最近设备状态。
    const executing=state({session:'test-session',camera});
    context.fetch=async(path)=>({ok:true,json:async()=>path==='/api/status'?executing:
        {session:'test-session',state:'executing',camera_status:null}});
    run("pending.set('43','start_preview');");
    await run('refresh()');
    assert.ok(elements.get('operation-progress').textContent.includes('正在执行'));
    assert.strictEqual(run('pending.size'),1,'执行中的请求继续查询');
    const retained=elements.get('preview-summary').textContent;
    context.fetch=async()=>{throw new Error('disconnected');};
    await run('refresh()');
    assert.strictEqual(elements.get('preview-summary').textContent,retained);
    assert.ok(elements.get('status-notice').textContent.includes('保留上次显示内容'));
    assert.ok(buttons.every(button=>button.disabled));
    run('clearTimeout(freshnessTimer);');
    console.log('Web按钮行为测试通过。');
})().catch(error=>{console.error(error);process.exitCode=1;});
