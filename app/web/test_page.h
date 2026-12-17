#ifndef SX_APP_WEB_TEST_PAGE_H
#define SX_APP_WEB_TEST_PAGE_H
namespace sx_app {
inline constexpr char kTestPageScript[] = R"SVTEST(
'use strict';
(()=>{
    const byId=id=>document.getElementById(id);
    const states={idle:'尚未开始',preparing:'正在清理初始资源',running:'测试中',cleaning:'正在清理',passed:'控制流程通过',failed:'测试失败',stopped:'已停止'};
    const cases={rotation_cycle:'模拟横竖屏切换循环',monkey:'Monkey 随机操作',preview_cycle:'预览生命周期循环',recording_cycle:'录像生命周期循环',combined_cycle:'预览与录像交叉操作'};
    const failures={monkey_state_unavailable:'Monkey检测到状态异常或待恢复资源',monkey_no_action:'当前没有可选择的测试动作，请核对动作目录与相机状态',cleanup_step_failed:'清理曾返回错误，后续资源释放成功也不代表录像完整',step_timeout:'操作超过30秒；等待调用返回后清理',step_failed:'接口返回失败或业务状态不符合预期',recording_size_limit:'录像文件超过测试大小限制',insufficient_recording_space:'录像存储剩余空间不足32 MiB',initial_cleanup_failed:'初始资源未完全释放',round_cleanup_failed:'本轮结束后仍有资源或文件未释放',resource_cleanup_failed:'资源清理失败，请返回相机控制页恢复',recording_cleanup_failed:'本轮录像文件清理失败',command_rejected:'控制入口拒绝测试步骤',control_release_failed:'未能释放相机控制权'};
    let task=null, taskSession=null, receivedAt=0, connected=false, submitting=false;
    function selectTab(tests){
        byId('camera-panel').hidden=tests;byId('tests-panel').hidden=!tests;
        for(const id of ['tab-camera','tab-tests']){
            const selected=(id==='tab-tests')===tests;
            byId(id).setAttribute('aria-selected',String(selected));
            byId(id).tabIndex=selected?0:-1;
        }
    }
    for(const id of ['tab-camera','tab-tests']){
        byId(id).addEventListener('click',()=>selectTab(id==='tab-tests'));
        byId(id).addEventListener('keydown',event=>{
            if(event.key==='ArrowLeft'||event.key==='ArrowRight'||event.key==='Home'||event.key==='End'){
                event.preventDefault();const tests=event.key==='End'||(event.key!=='Home'&&id==='tab-camera');
                selectTab(tests);byId(tests?'tab-tests':'tab-camera').focus();
            }
        });
    }
    function fresh(){return connected&&task&&taskSession===session&&Date.now()-receivedAt<kStateFreshnessMs;}
    function update(){
        const current=fresh();
        const cameraFresh=online&&lastStatus&&Date.now()-statusReceivedAt<kStateFreshnessMs;
        const c=cameraFresh&&lastStatus.camera;
        const rotationUnsupported=byId('test-case').value==='rotation_cycle'&&c&&c.orientation_test_supported!==true;
        const cameraBusy=rotationUnsupported||!cameraFresh||!lastStatus.accepting||lastStatus.exclusively_owned||lastStatus.state_query_status!==0||
            lastStatus.active_request!=='0'||lastStatus.pending_requests>0||lastStatus.polling_rotation||
            (c&&(c.recording_running||c.recording_runtime_active||c.preview_cleanup_required||c.recording_cleanup_required||
                 c.source_restore_pending||c.preview_preparation_restore_pending||c.reconfiguration_status!==0||c.automatic_reconfiguration_status!==0));
        byId('test-start').disabled=!current||submitting||sending||pending.size>0||task.active||cameraBusy;
        // 停止任务不受相机操作忙/普通控制按钮禁用的限制。
        byId('test-stop').disabled=!current||submitting||!task.active||task.stop_requested;
        for(const id of ['test-case','test-rounds','test-interval','test-active','test-operations','test-seed'])byId(id).disabled=submitting||(current&&task.active);
        const monkey=byId('test-case').value==='monkey';
        byId('test-rounds-field').hidden=monkey;
        byId('test-operations-field').hidden=!monkey;byId('test-seed-field').hidden=!monkey;
        byId('test-active-label').textContent=monkey?'录像最长保持（ms，1000～5000）':'每次启动后保持（ms，1000～5000）';
        if(!current)byId('test-notice').textContent='测试状态未确认或已过期，保留上次显示内容。断网不会停止板端任务，请重新连接查询。';
        else if(submitting)byId('test-notice').textContent='正在提交；收到响应前不要重复操作。';
        else if(task.stop_requested&&task.active)byId('test-notice').textContent='停止已请求，等待当前操作结束并清理。';
        else if(task.active)byId('test-notice').textContent='任务在板端执行；普通相机操作暂不可用，关闭网页不停止。';
        else if(rotationUnsupported)byId('test-notice').textContent='当前平台未接入模拟方向能力，不能启动横竖屏切换循环。';
        else if(cameraBusy)byId('test-notice').textContent='相机正在执行其他操作、录像或需要恢复，请先在相机控制页处理。';
        else byId('test-notice').textContent='可开始测试；结束后预览和录像资源保持已释放。';
    }
    function renderTask(value){
        task=value;taskSession=value.session;receivedAt=Date.now();connected=true;
        byId('test-badge').textContent=states[value.state]||'未知状态';
        byId('test-badge').className='badge '+(value.active?'busy':value.state==='failed'?'bad':value.state==='passed'?'good':'');
        byId('test-summary').textContent='任务 #'+value.id+' · '+(cases[value.case]||value.case)+
            (value.case==='monkey'?'\n完成操作：'+value.completed_operations+' / '+value.operations+
                '；随机种子：'+value.seed+'；算法版本：'+value.algorithm_version:
                '\n完成轮数：'+value.completed_rounds+' / '+value.rounds)+'；耗时：'+value.elapsed_ms+' ms'+
            '\n当前步骤：'+(labels[value.current_step]||value.current_step||'无')+
            '\n结果：'+(states[value.state]||value.state)+
            '\n失败原因：'+(failures[value.failure]||value.failure||'无')+'（'+value.failure_status+'）'+
            '\n清理结果：'+(value.cleanup_status===0?'无已报告清理错误':'失败，请检查残留资源/测试文件')+'（'+value.cleanup_status+'）';
        byId('test-steps').textContent=(value.recent_steps||[]).map(step=>
            '#'+step.number+' '+(step.action_number?'动作'+step.action_number+(step.forced?'（到时停止）':''):step.round?'第'+step.round+'轮':'资源清理')+' '+(labels[step.operation]||step.operation)+
            '：'+(step.status===0?'成功':errorText(step.status)+'（'+step.status+'）')+'，'+step.elapsed_ms+' ms'+
            (value.case==='monkey'?'，随机状态 '+step.random_state+'\n  前：'+step.before_state+'\n  后：'+step.after_state:'')).join('\n');
        update();
    }
    async function refreshTask(){
        const queriedSession=session, requestedAt=Date.now();
        try{
            const value=await request('/api/tests/status');
            if(value.session!==queriedSession||session!==queriedSession)throw new Error('服务会话变化');
            renderTask(value);receivedAt=requestedAt;update();
        }catch(e){connected=false;update();}
    }
    function number(id,min,max){
        const text=byId(id).value;
        if(!/^\d+$/.test(text)||!Number.isSafeInteger(Number(text))||Number(text)<min||Number(text)>max)throw new Error('测试参数超出允许范围');
        return text;
    }
    async function command(stop){
        update();
        if(byId(stop?'test-stop':'test-start').disabled)return;
        let form;
        try{
            if(stop)form=new URLSearchParams({id:task.id});
            else{
                const selected=byId('test-case').value;
                form=new URLSearchParams({case:selected,interval_ms:number('test-interval',100,60000),active_ms:number('test-active',1000,5000)});
                if(selected==='monkey'){
                    form.set('seed',number('test-seed',0,4294967295));
                    form.set('operations',number('test-operations',1,10000));
                }else form.set('rounds',number('test-rounds',1,10000));
            }
        }catch(e){byId('test-notice').textContent=e.message;return;}
        const submittedSession=session;
        submitting=true;sending=true;updateButtons();
        let message='';
        try{
            const result=await request('/api/tests/'+(stop?'stop':'start'),{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded','X-SV-HAL-Session':submittedSession},body:form});
            if(result.session!==submittedSession||session!==submittedSession)throw new Error('服务会话变化，提交结果未知');
            message=stop?'已请求停止；等待当前步骤结束和清理。':'测试任务 #'+result.id+' 已接收，开始前会释放现有资源。';
        }catch(e){message=e.status?'请求被拒绝，请核对设备状态：'+e.message:'提交结果未知，请刷新核对板端任务；不会自动重发。';}
        finally{submitting=false;sending=false;await refresh();updateButtons();byId('test-notice').textContent=message;}
    }
    byId('test-case').addEventListener('change',update);
    byId('test-start').addEventListener('click',()=>command(false));
    byId('test-stop').addEventListener('click',()=>command(true));
    globalThis.refreshTests=refreshTask;
    globalThis.updateTestButtons=update;
    update();
})();
)SVTEST";
}
#endif
