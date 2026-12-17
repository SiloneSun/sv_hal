'use strict';
const fs=require('fs'),vm=require('vm'),assert=require('assert'),path=require('path');
const root=path.join(__dirname,'..');
const page=fs.readFileSync(path.join(root,'app/web/web_page.h'),'utf8');
const base=page.split('<script>')[1].split('</script>')[0].replace(/poll\(\);\s*$/,'');
const testScript=fs.readFileSync(path.join(root,'app/web/test_page.h'),'utf8').split('R"SVTEST(')[1].split(')SVTEST"')[0];
const elements=new Map();
function element(){return {value:'',textContent:'',disabled:false,hidden:false,children:[],attributes:{},listeners:{},
    setAttribute(name,value){this.attributes[name]=value;},addEventListener(name,fn){this.listeners[name]=fn;},
    replaceChildren(){this.children=[];},appendChild(x){this.children.push(x);},focus(){this.focused=true;}};}
const byId=id=>{if(!elements.has(id))elements.set(id,element());return elements.get(id);};
const names=[...page.matchAll(/data-command="([a-z_]+)"/g)].map(m=>m[1]);
const buttons=names.map(name=>({...element(),dataset:{command:name}}));
const context=vm.createContext({console,Date,Map,URLSearchParams,AbortController,setTimeout,clearTimeout,
    document:{getElementById:byId,querySelectorAll:()=>buttons,createElement:element},fetch:async()=>{throw new Error('unexpected network');}});
const run=s=>vm.runInContext(s,context);
vm.runInContext(base,context);vm.runInContext(testScript,context);
byId('draft-bitrate-mode').value='recommended';
byId('test-case').value='preview_cycle';byId('test-rounds').value='10';byId('test-interval').value='200';byId('test-active').value='1000';
function camera(overrides={}){return {session:'s1',accepting:true,pending_requests:0,active_request:'0',state_query_status:0,
    exclusively_owned:false,polling_rotation:false,camera:{reconfiguration_status:0,automatic_reconfiguration_status:0},
    operations:Object.fromEntries(names.map(name=>[name,{enabled:true,reason:'ready'}])),...overrides};}
function task(overrides={}){return {session:'s1',id:'0',state:'idle',active:false,stop_requested:false,case:'preview_cycle',rounds:10,
    completed_rounds:0,elapsed_ms:0,current_step:'',failure:'',failure_status:0,cleanup_status:0,recent_steps:[],...overrides};}
function install(state){context.fixture=state;run('applyStatus({data:fixture,requestedAt:Date.now()});');}
(async()=>{
    assert.ok(byId('test-start').disabled&&byId('test-stop').disabled,'初始无状态不能启动/停止');
    install(camera());
    let nextTask=task();
    context.fetch=async()=>({ok:true,json:async()=>nextTask});
    await run('refreshTests()');
    assert.strictEqual(byId('test-start').disabled,false);
    assert.strictEqual(byId('test-stop').disabled,true);
    byId('tab-tests').listeners.click();
    assert.strictEqual(byId('tests-panel').hidden,false);assert.strictEqual(byId('camera-panel').hidden,true);
    byId('tab-tests').listeners.keydown({key:'ArrowLeft',preventDefault(){}});
    assert.strictEqual(byId('camera-panel').hidden,false);assert.ok(byId('tab-camera').focused);
    install(camera({exclusively_owned:true,active_request:'77',operations:Object.fromEntries(names.map(name=>[name,{enabled:false,reason:'exclusively_owned'}]))}));
    nextTask=task({id:'9',state:'running',active:true,current_step:'start_recording'});
    await run('refreshTests()');
    assert.ok(byId('test-start').disabled);
    assert.strictEqual(byId('test-stop').disabled,false,'相机操作正在执行时仍可请求停止');
    assert.ok(buttons.every(b=>b.disabled));
    assert.ok(byId('test-summary').textContent.includes('开始录像'));
    const prior=byId('test-summary').textContent;
    context.fetch=async()=>{throw new Error('offline');};await run('refreshTests()');
    assert.strictEqual(byId('test-summary').textContent,prior);
    assert.ok(byId('test-stop').disabled&&byId('test-notice').textContent.includes('断网不会停止'));
    // 重连读回同一个任务，不自动提交新任务。
    const paths=[];
    context.fetch=async(url,options)=>{paths.push([url,options.method||'GET']);return {ok:true,json:async()=>nextTask};};
    await run('refreshTests()');assert.strictEqual(byId('test-stop').disabled,false);
    assert.deepStrictEqual(paths,[['/api/tests/status','GET']]);
    nextTask=task({id:'9',state:'failed',failure:'recording_cleanup_failed',cleanup_status:-4});
    await run('refreshTests()');
    assert.ok(byId('test-summary').textContent.includes('录像文件清理失败'));
    install(camera());await run('refreshTests()');
    byId('test-rounds').value='10001';
    const before=paths.length;await byId('test-start').listeners.click();
    assert.strictEqual(paths.length,before,'超限参数不发请求');
    assert.ok(byId('test-notice').textContent.includes('超出'));
    byId('test-rounds').value='2';
    let starts=0;
    context.fetch=async(url,options)=>{
        if(url==='/api/tests/start'){++starts;assert.strictEqual(options.body.get('rounds'),'2');throw new Error('response lost');}
        return {ok:true,json:async()=>url==='/api/status'?camera({exclusively_owned:true}):task({id:'10',state:'preparing',active:true})};
    };
    await byId('test-start').listeners.click();
    assert.strictEqual(starts,1);assert.ok(byId('test-notice').textContent.includes('不会自动重发'));
    assert.ok(byId('test-start').disabled);assert.strictEqual(byId('test-stop').disabled,false);
    // Monkey参数与生命周期轮数分离；最大uint32种子精确传输，草稿不被状态轮询覆盖。
    install(camera());
    nextTask=task({id:'10',state:'passed',active:false});
    context.fetch=async()=>({ok:true,json:async()=>nextTask});await run('refreshTests()');
    byId('test-case').value='monkey';byId('test-case').listeners.change();
    assert.strictEqual(byId('test-rounds-field').hidden,true);
    assert.strictEqual(byId('test-seed-field').hidden,false);
    assert.ok(byId('test-active-label').textContent.includes('最长'));
    byId('test-operations').value='25';byId('test-seed').value='4294967295';
    let monkeyStarts=0;
    context.fetch=async(url,options)=>{
        if(url==='/api/tests/start'){
            ++monkeyStarts;
            assert.strictEqual(options.body.get('case'),'monkey');
            assert.strictEqual(options.body.get('operations'),'25');
            assert.strictEqual(options.body.get('seed'),'4294967295');
            assert.strictEqual(options.body.has('rounds'),false);
            return {ok:true,json:async()=>({session:'s1',id:'11'})};
        }
        return {ok:true,json:async()=>url==='/api/status'?camera({exclusively_owned:true}):
            task({case:'monkey',id:'11',state:'running',active:true,completed_operations:7,operations:25,seed:4294967295,algorithm_version:1,
                recent_steps:[{number:'8',round:0,action_number:7,operation:'stop_recording',status:0,elapsed_ms:100,random_state:12,forced:true,before_state:'recording=1,1',after_state:'recording=1,0'}]})};
    };
    await byId('test-start').listeners.click();
    assert.strictEqual(monkeyStarts,1);
    assert.ok(byId('test-summary').textContent.includes('完成操作：7 / 25'));
    assert.ok(byId('test-summary').textContent.includes('4294967295'));
    assert.ok(byId('test-summary').textContent.includes('算法版本：1'));
    assert.ok(byId('test-steps').textContent.includes('到时停止'));
    assert.ok(byId('test-steps').textContent.includes('后：recording=1,0'));
    install(camera());nextTask=task({id:'11',case:'monkey',state:'stopped',active:false});
    context.fetch=async()=>({ok:true,json:async()=>nextTask});await run('refreshTests()');
    byId('test-seed').value='4294967296';
    let rejectedRequests=0;context.fetch=async()=>{++rejectedRequests;throw new Error('unexpected');};
    await byId('test-start').listeners.click();
    assert.strictEqual(rejectedRequests,0,'种子溢出不提交');
    byId('test-seed').value='0';byId('test-operations').value='0';
    await byId('test-start').listeners.click();assert.strictEqual(rejectedRequests,0,'零次操作不提交');
    install(camera());nextTask=task({id:'11',state:'passed'});
    context.fetch=async()=>({ok:true,json:async()=>nextTask});await run('refreshTests()');
    byId('test-case').value='rotation_cycle';byId('test-case').listeners.change();
    assert.ok(byId('test-start').disabled&&byId('test-notice').textContent.includes('未接入模拟方向'));
    const supported=camera();supported.camera.orientation_test_supported=true;
    install(supported);await run('refreshTests()');
    assert.strictEqual(byId('test-start').disabled,false);
    assert.strictEqual(byId('test-rounds-field').hidden,false);
    // 服务会话变化时不接受旧任务状态，也不向新任务发送停止。
    nextTask=task({session:'old',id:'10',active:true});
    context.fetch=async()=>({ok:true,json:async()=>nextTask});await run('refreshTests()');
    assert.ok(byId('test-stop').disabled);
    run('clearTimeout(freshnessTimer);');
    console.log('测试中心页面行为测试通过。');
})().catch(error=>{console.error(error);process.exitCode=1;});
