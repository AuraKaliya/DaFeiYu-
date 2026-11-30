#include "../src/interaction_probe.hpp"
#include "ui_fixture_messages.hpp"
#include "ui_main_panel_fixture.hpp"
#include <algorithm>
#include <dafeiyu/model_client.hpp>
#include <dafeiyu/model_protocol.hpp>
#include <dafeiyu/composer_message.hpp>
#include <cstdio>

namespace dfy::tests {
// 构造空插件应用，固定模型可阻塞至原生验收放行并检查清空后的真实请求。
std::unique_ptr<app::Application> open_panel_fixture(const std::filesystem::path& work, std::shared_ptr<UiDialogueGate> gate) {
    auto application = std::make_unique<app::Application>(model::Config{},work/"plugins",work/"user",model::Backend{
        // 依据约定原话制造失败或在途答复，并核对后继请求使用的上下文。
        // 步骤：选择固定响应 → 按场景等待放行或核验历史 → 归还实际答复。
        [gate](const auto&, const auto& request) -> model::Response {
            const auto messages = fixture_business_messages(request.messages);
            const auto& text = messages.back().content;
            if (text.starts_with(model::composer_prefix)) {
                const auto parts=nlohmann::json::parse(model::encode_request_fields(request,false)).at("messages");
                for (const auto& row:parts) if (row.at("content").is_array() && row.at("content").size()==2 &&
                    row.at("content")[0].at("text").get<std::string>().find("附件正文")!=std::string::npos &&
                    row.at("content")[1].at("image_url").at("url").get<std::string>().starts_with("data:image/png;base64,"))
                    return {{model::Role::assistant,"收到文本文件和图片"}};
                throw std::runtime_error("UI fixture received incomplete attachments");
            }
            if (text == "晚上好") throw model::MissingCredential("DEEPSEEK_API_KEY");
            if (text == "等待桌面停止") {
                ++gate->entered;
                if (!gate->release.try_acquire_for(std::chrono::seconds(15))) throw std::runtime_error("UI fixture gate timed out");
            }
            if (text == "检查清空后的上下文" && std::ranges::count_if(messages,[](const auto& message) {
                return message.role == model::Role::user || message.role == model::Role::assistant;
            }) != 1) throw std::runtime_error("UI fixture found prior dialogue");
            if (text == "窗口补充，保持同一轮") {
                const auto count = messages.size();
                if (count<3 || messages[count-3].content!="等待桌面停止" ||
                    messages[count-2].role!=model::Role::assistant || messages[count-2].content!="固定回复：等待桌面停止")
                    throw std::runtime_error("UI fixture missing original same-turn context");
            }
            return {{model::Role::assistant,"固定回复："+text}};
        }});
    const auto layout = application->room().layout();
    gate->room = layout.room.instance;
    gate->body = application->room().self(layout.room)->body;
    return application;
}
}

namespace dfy::ui {
// 通过正式页面读取原生房间，核对显式退出和意外退出的不同回执。
// 步骤：等待真实后台数据 → 核对本窗日志和目录操作 → 按场景提交退出或观察原进程丢失。
void InteractionProbe::start_observer(bool stop, bool log_error, const std::filesystem::path& replacement_ready) {
    expect("resident observer ready","document.querySelector('#dialogue-state')?.dataset.accepting==='true' && document.querySelector('#room-location')?.textContent==='书房 · 书桌旁'");
    evaluate("inspect resident settings","document.querySelector('#board-settings').click(); document.querySelector('#settings-runtime').click(); true");
    expect("window log status",log_error ? "document.querySelector('#log-status')?.textContent.includes('写入日志失败，系统错误码')" :
        "document.querySelector('#log-status')?.textContent.includes('已写入运行日志')");
    evaluate("open configured log folder","document.querySelector('#open-logs').click(); true");
    expect("log folder result",log_error ? "document.querySelector('#log-status')?.textContent.includes('无法打开日志目录，系统错误码 267')" :
        "document.querySelector('#log-status')?.textContent.includes('系统已接收打开目录请求')");
    evaluate("inspect stop confirmation","document.querySelector('#host-stop').click(); true");
    expect("confirmation visible","document.querySelector('#host-stop-title').closest('dialog').open");
    evaluate("leave resident running","document.querySelector('#host-stay').click(); !document.querySelector('#host-stop-title').closest('dialog').open");
    if (stop) {
        evaluate("request explicit completion","document.querySelector('#host-stop').click(); document.querySelector('#host-confirm-stop').click(); true");
    }
    if (!replacement_ready.empty()) {
        wait_for("fixture may end its own resident",[] { std::fputs("Observer ready for unexpected exit\n",stderr); std::fflush(stderr); return true; });
        expect("unexpected exit is visible with diagnostics","document.querySelector('#dialogue-state').textContent==='本体意外退出' && "
            "document.querySelector('#host-shutdown-status').textContent.includes('退出码') && document.querySelector('#host-stop').disabled");
        evaluate("retain original process evidence","sessionStorage.setItem('fixture-original-exit',document.querySelector('#host-shutdown-status').textContent.trim()); true");
        wait_for("replacement has acquired the old directory",[replacement_ready] { return std::filesystem::is_regular_file(replacement_ready); });
        call("reload with replacement resident online",L"Page.reload",Json::object());
        expect("retained original peer after replacement and reload","document.querySelector('#dialogue-state')?.textContent==='本体意外退出' && "
            "document.querySelector('#host-shutdown-status').textContent.trim()===sessionStorage.getItem('fixture-original-exit') && document.querySelector('#host-stop').disabled");
        evaluate("inspect settings after loss","document.querySelector('#board-settings').click(); document.querySelector('#settings-runtime').click(); true");
        evaluate("open local log after loss","document.querySelector('#open-logs').click(); true");
        expect("local log is still available","document.querySelector('#log-status')?.textContent.includes('系统已接收打开目录请求')");
    }
    next();
}

// 在空插件正式会话上验证真实输入与按原回合停止、清空的执行结果。
// 步骤：发送原话并比对回执 → 核对来源、失败与刷新 → 阻塞原请求并停止 → 放行迟到结果并核实清空。
void InteractionProbe::start_main_panel(std::shared_ptr<const FrameChecks> checks, std::shared_ptr<tests::UiDialogueGate> gate) {
    expect("main dialogue ready","document.querySelector('#dialogue-state')?.dataset.accepting === 'true'");
    expect("room position rendered","document.querySelector('#room-location')?.textContent==='书房 · 书桌旁'");
    evaluate("room and chat share a desktop row",R"JS((()=>{
        const room=document.querySelector('.room-view').getBoundingClientRect();
        const chat=document.querySelector('.chat-pane').getBoundingClientRect();
        return room.width>0 && chat.width>0 && room.right<=chat.left+1 && room.top===chat.top;
    })())JS");
    evaluate("visit settings with a draft",R"JS((()=>{
        const draft=document.querySelector('#dialogue-draft');
        draft.value='切换时保留的草稿'; draft.dispatchEvent(new Event('input'));
        document.querySelector('#board-settings').click(); return true;
    })())JS");
    expect("settings takes the full workspace","document.querySelector('#board-settings').getAttribute('aria-current')==='page' && "
        "!document.querySelector('.chat-pane').getClientRects().length && "
        "document.querySelector('.settings-view').getBoundingClientRect().right===innerWidth");
    evaluate("open the user avatar page","document.querySelector('#settings-avatar').click(); true");
    expect("both avatar cards align in the wide editor",R"JS((()=>{
        const cards=[...document.querySelectorAll('[data-avatar-owner]')].map(c=>c.getBoundingClientRect());
        return cards.length===2 && cards[0].width>0 && cards[0].right<=cards[1].left && cards[0].top===cards[1].top &&
            ['user','assistant'].every(owner=>!document.getElementById('avatar-file-'+owner).disabled) &&
            document.querySelector('[data-avatar-owner=assistant] img')?.naturalWidth>0;
    })())JS");
    evaluate("preview two distinct local images independently",R"JS((async()=>{
        for(const owner of ['user','assistant']){
            const canvas=document.createElement('canvas'); canvas.width=12; canvas.height=8;
            const ctx=canvas.getContext('2d'); ctx.fillStyle=owner==='user'?'#dd6832':'#217e72'; ctx.fillRect(0,0,12,8);
            const blob=await new Promise(done=>canvas.toBlob(done));
            const files=new DataTransfer(); files.items.add(new File([blob],'avatar.png',{type:'image/png'}));
            const input=document.getElementById('avatar-file-'+owner); input.files=files.files; input.dispatchEvent(new Event('change'));
        }
        return true;
    })())JS");
    expect("both previews are pending","!!document.querySelector('#avatar-save-user') && !!document.querySelector('#avatar-save-assistant') && !document.querySelector('#avatar-reset-user')");
    evaluate("save the user avatar","document.querySelector('#avatar-save-user').click(); true");
    expect("saving the user leaves the fish preview intact","!!document.querySelector('#avatar-reset-user') && !!document.querySelector('#avatar-save-assistant')");
    evaluate("save the fish avatar","document.querySelector('#avatar-save-assistant').click(); true");
    expect("both saves acknowledged","['user','assistant'].every(o=>document.getElementById('avatar-feedback-'+o)?.textContent.includes('已保存') && document.getElementById('avatar-reset-'+o))");
    call("narrow the avatar editor",L"Emulation.setDeviceMetricsOverride",{{"width",390},{"height",710},{"deviceScaleFactor",1},{"mobile",false}});
    expect("narrow avatar cards stack without horizontal scrolling",R"JS((()=>{
        const cards=[...document.querySelectorAll('[data-avatar-owner]')].map(c=>c.getBoundingClientRect());
        return cards[0].bottom<=cards[1].top && cards[1].right<=innerWidth && document.documentElement.scrollWidth<=innerWidth;
    })())JS");
    call("restore the desktop viewport",L"Emulation.clearDeviceMetricsOverride",Json::object());
    evaluate("return to room","document.querySelector('#board-room').click(); true");
    expect("same draft on return","document.querySelector('#dialogue-draft').value==='切换时保留的草稿' && "
        "document.querySelector('#board-room').getAttribute('aria-current')==='page'");
    evaluate("clear test draft","const draft=document.querySelector('#dialogue-draft'); draft.value=''; draft.dispatchEvent(new Event('input')); true");
    call("enable document lifecycle events",L"Page.enable",Json::object());
    call("hold first room query in the reloaded document",L"Page.addScriptToEvaluateOnNewDocument",{{"source",R"JS(document.addEventListener('readystatechange',()=>{
        if (document.readyState!=='interactive' || location.origin!=='https://panel.dafeiyu.invalid' || sessionStorage.getItem('fixture-room-drop')) return;
        sessionStorage.setItem('fixture-room-drop','1');
        const bridge=window.chrome.webview, post=bridge.postMessage.bind(bridge);
        window.fixtureRoomReads=0;
        Object.defineProperty(bridge,'postMessage',{configurable:true,value:fields=>{
            if (fields.type==='room.read' && (++window.fixtureRoomReads===1 || window.fixtureHoldRoom)) return;
            post(fields);
        }});
    }))JS"}});
    call("reload before room read",L"Page.reload",Json::object());
    expect("lost room query is recovered without leaving the panel","window.fixtureRoomReads>=2 && "
        "document.querySelector('#room-location')?.textContent==='书房 · 书桌旁' && !document.querySelector('.turn')");
    expect("native room coordinates and activity are readable","document.querySelector('[data-source=room]')?.textContent.includes('(4, 0)') && "
        "document.querySelector('[data-source=room]').textContent.includes('停留') && !document.querySelector('.changes li')");
    evaluate("hold room updates and retain last confirmed position",R"JS((async()=>{
        window.fixtureHoldRoom=true;
        const end=performance.now()+6500;
        while (document.querySelector('[data-source=room]').dataset.current!=='false' && performance.now()<end)
            await new Promise(r=>setTimeout(r,50));
        return document.querySelector('[data-source=room]').textContent.includes('数据过期') &&
            document.querySelector('#room-location')?.textContent==='书房 · 书桌旁' &&
            document.querySelector('[data-source=conversation]').dataset.current==='true';
    })())JS");
    evaluate("resume real room queries","window.fixtureHoldRoom=false; true");
    expect("room snapshot is current again","document.querySelector('[data-source=room]').dataset.current==='true'");
    call("room matches original application body",L"Runtime.evaluate",{{"expression","({...document.querySelector('#room-location').dataset})"},{"returnByValue",true}},
        [gate](const Json& reply) {
            const auto& data = reply.at("result").at("value");
            if (data.at("room")!=std::to_string(gate->room.load()) || data.at("body")!=std::to_string(gate->body.load()))
                throw std::runtime_error("UI location differs from native room binding");
        });
    evaluate("observe dialogue bridge replies",R"JS((()=>{
        const bridge = window.chrome.webview;
        const replies = new Map();
        const post = bridge.postMessage.bind(bridge), heldPages=[];
        let holdPages=true;
        Object.defineProperty(bridge,'postMessage',{configurable:true,value:fields=>{
            if (holdPages && fields.type==='messages.read' && fields.direction==='changes') heldPages.push(fields);
            else post(fields);
        }});
        window.releaseHistory=()=>{holdPages=false; for(const page of heldPages) post(page);};
        bridge.addEventListener('message',({data})=>{ if(data.request?.startsWith('probe-')) replies.set(data.request,data); });
        window.dialogueReplies = replies;
        window.dialoguePost = (request, fields) => bridge.postMessage({ ...fields, request, version:'1' });
        window.dialogueAsk = async (request, fields) => {
            window.dialoguePost(request, fields);
            const end = performance.now() + 1800;
            while (!replies.has(request) && performance.now() < end) await new Promise(r=>setTimeout(r,20));
            return replies.get(request);
        };
        return true;
    })())JS");
    const std::string prompt = "你好，大肥鱼 <b>验证</b>";
    evaluate("the formal mailbox reports an incomplete read through the native client",R"JS((async()=>{
        const result=await dialogueAsk('probe-incomplete-mail',{type:'mailbox.read'});
        return result?.event==='management.error' && result.version==='1' && result.request==='probe-incomplete-mail';
    })())JS");
    evaluate("the formal plugin directory returns native request errors",R"JS((async()=>{
        const result=await dialogueAsk('probe-invalid-plugins',{type:'plugins.list',revision:'1'});
        return result?.event==='management.error' && result.request==='probe-invalid-plugins';
    })())JS");
    evaluate("opening room does not start a model turn","(async()=>{const s=await dialogueAsk('probe-idle',{type:'state.read',topic:'run'});return s.run===null;})()");
    const auto text = Json(prompt).dump();
    call("focus emulation",L"Emulation.setFocusEmulationEnabled",{{"enabled",true}});
    evaluate("focus composer","document.querySelector('#dialogue-draft').focus(); document.activeElement.id === 'dialogue-draft'");
    key("focus the first composer tool","Tab",9);
    expect("keyboard focus exposes the standard tool card",R"JS((()=>{
        const button=document.activeElement,svg=button?.querySelector('svg'),tip=button?.parentElement.querySelector('.tool-tip');
        return button?.id==='compose-image' && button.getBoundingClientRect().width===36 && button.getBoundingClientRect().height===36 &&
            svg?.getBoundingClientRect().width===19 && button.textContent.trim()==='' && button.ariaLabel==='添加图片' &&
            getComputedStyle(button,'::after').opacity!=='0' && getComputedStyle(tip).visibility==='visible';
    })())JS");
    evaluate("return to composer for IME","document.querySelector('#dialogue-draft').focus(); document.activeElement.id==='dialogue-draft'");
    call("compose Chinese",L"Input.imeSetComposition",{{"text","你好"},{"selectionStart",2},{"selectionEnd",2}});
    evaluate("composition not submitted","!document.querySelector('.turn') && document.querySelector('#dialogue-send').disabled");
    call("commit entered prompt",L"Input.insertText",{{"text",prompt}});
    evaluate("send once on rapid double click","const button=document.querySelector('#dialogue-send'); button.click(); "
        "window.original=history.state.dialogue.commands[0]; button.click(); !!original.submission && Number.isSafeInteger(original.sourceUtcMs)");
    expect("a completed model result is not presented before channel delivery","document.querySelector('.turn')?.dataset.exit==='succeeded' && "
        "document.querySelector('.turn .turn-status')?.textContent.includes('答复投递待核对') && !document.querySelector('.incoming p')");
    evaluate("release the original committed history page","window.releaseHistory(); true");
    expect("one text answer with real exit","document.querySelectorAll('.turn').length === 1 && "
        "document.querySelector('.turn').dataset.exit === 'succeeded' && document.querySelector('.outgoing p').textContent === "+text+
        " && document.querySelector('.incoming p')?.textContent === "+Json("固定回复："+prompt).dump()+
        " && !document.querySelector('.incoming p b') && !document.querySelector('#dialogue-draft').value");
    expect("saved avatar survives reload and only text occupies the outgoing bubble",R"JS((()=>{
        const row=document.querySelector('.outgoing'), bubble=row?.querySelector('.message-bubble'), pic=row?.querySelector('img');
        const fish=document.querySelector('.incoming .chat-avatar img');
        return pic?.naturalWidth===96 && fish?.naturalWidth===96 && fish.src!==pic.src && row.querySelector('time') && !row.querySelector('b') &&
            bubble?.querySelector('p') && !bubble.querySelector('time, img, b, .input-receipt') &&
            !getComputedStyle(row,'::before').content.includes('你');
    })())JS");
    evaluate("same command reuses real turn and durable message", R"JS((async()=>{
        const receipt=(await dialogueAsk('probe-repeat',original)).receipt;
        const {conversation}=await dialogueAsk('probe-subscription',{type:'messages.subscribe'});
        const {record}=await dialogueAsk('probe-stored',{type:'messages.receipt',conversation,source:'desktop',submission:original.submission});
        return receipt.state==='accepted' && receipt.turn===document.querySelector('.turn').dataset.turn &&
            receipt.storedMessage===record.message && record.text===original.text && record.sourceUtcMs===original.sourceUtcMs;
    })())JS");
    expect("changes are attributed to the observed conversation","[...document.querySelectorAll('.changes li')].some(item=>"
        "item.textContent.includes('最近回合：尚无回合 → ') && item.textContent.includes('主会话 · 修订'))");
    evaluate("different text conflicts",R"JS((async()=>{
        const r = await window.dialogueAsk('probe-conflict',{type:'dialogue.submit',command:'1',text:'conflicting text'});
        return r.receipt.state === 'conflict';
    })())JS");
    evaluate("public status contains no dialogue text","(async()=>{ const r=await window.dialogueAsk('probe-run',"
        "{type:'state.read',topic:'run'}); return r.run.result==='succeeded' && !JSON.stringify(r).includes("+text+"); })()");
    evaluate("create separate probe document",R"JS((()=>{
        const bridge = window.chrome.webview;
        bridge.addEventListener('message',({data})=>{
            if(data.event !== 'frame.opened') return;
            const frame=document.createElement('iframe'); frame.src=data.url+'#verify'; document.body.append(frame);
        });
        bridge.postMessage({type:'frame.open'});
        return true;
    })())JS");
    wait_for("child cannot submit or read dialogue",[checks] {
        return checks->decisions[4] == 4 && checks->verified();
    });
    evaluate("remove probe document","document.querySelector('iframe').remove(); true");
    wait_for("separate document exited",[checks] { return checks->destroyed == 1 && !checks->active; });
    evaluate("enter a fixed failure request","const box=document.querySelector('#dialogue-draft'); box.focus(); box.value='晚上好'; box.dispatchEvent(new Event('input')); true");
    key("send failure using Enter","Enter",13);
    expect("failed round without exception text","document.querySelectorAll('.turn').length === 2 && document.querySelector(':nth-last-child(1 of .turn)').dataset.result === 'failed' && "
        "document.querySelector(':nth-last-child(1 of .turn) .turn-status').textContent.includes('DEEPSEEK_API_KEY') && document.querySelector('.failure-notice').textContent.includes('重新启动')");
    call("open other top document",L"Page.navigate",{{"url",utf8(std::wstring(center_url)+L"#room-idle")}});
    expect("other local document loaded","!!document.querySelector('#room-draft')");
    evaluate("other top document cannot submit or read dialogue",R"JS((async()=>{
        const bridge = window.chrome.webview;
        const replies = new Map();
        bridge.addEventListener('message',({data})=>replies.set(data.request,data));
        bridge.postMessage({type:'dialogue.submit',version:'1',request:'other-write',command:'3',text:'wrong document'});
        bridge.postMessage({type:'dialogue.read',version:'1',request:'other-read',command:'',revision:''});
        bridge.postMessage({type:'room.read',version:'1',request:'other-room'});
        bridge.postMessage({type:'messages.subscribe',version:'1',request:'other-subscription'});
        bridge.postMessage({type:'messages.read',version:'1',request:'other-history',conversation:'main',direction:'history',cursor:'0',through:'0',limit:24});
        bridge.postMessage({type:'messages.receipt',version:'1',request:'other-receipt',conversation:'main',source:'desktop',submission:'previous'});
        bridge.postMessage({type:'mailbox.list',version:'1',request:'other-mail-directory'});
        bridge.postMessage({type:'plugins.list',version:'1',request:'other-plugin-directory'});
        bridge.postMessage({type:'settings.read',version:'1',request:'other-host-settings',owner:'host',instance:'original'});
        bridge.postMessage({type:'settings.receipt',version:'1',request:'other-host-save-receipt',owner:'host',instance:'original',submission:'unrelated'});
        bridge.postMessage({type:'settings.save',version:'1',request:'other-host-save',owner:'host',instance:'original',revision:'1',submission:'unrelated',changes:{timeout_ms:1000}});
        bridge.postMessage({type:'plugins.receipt',version:'1',request:'other-plugin-receipt',instance:'original',operation:'held'});
        bridge.postMessage({type:'plugins.load',version:'1',request:'other-plugin-load',instance:'original',command:'1',id:'test.one',revision:'1',generation:'0'});
        bridge.postMessage({type:'plugins.unload',version:'1',request:'other-plugin-unload',instance:'original',command:'2',id:'test.one',revision:'1',generation:'1'});
        bridge.postMessage({type:'mailbox.read',version:'1',request:'other-mail-source',instance:'original',source:'room'});
        for (const kind of ['cancel','clear']) bridge.postMessage({type:'dialogue.'+kind,version:'1',request:'other-'+kind,command:'3',session:'1',turn:'1'});
        for (const kind of ['append','enqueue']) bridge.postMessage({type:'dialogue.'+kind,version:'1',request:'other-'+kind,command:'3',session:'1',turn:'1',text:'wrong document'});
        for (const kind of ['remove','resume']) bridge.postMessage({type:'dialogue.'+kind,version:'1',request:'other-'+kind,command:'3',session:'1',message:'1'});
        bridge.postMessage({type:'state.read',version:'1',request:'other-barrier',topic:'run'});
        const end=performance.now()+1800;
        while (!replies.has('other-barrier') && performance.now()<end) await new Promise(r=>setTimeout(r,20));
        return location.origin==='https://center.dafeiyu.invalid' && !history.state?.dialogue &&
            replies.get('other-barrier')?.run?.result === 'failed' &&
            ['write','read','room','subscription','history','receipt','mail-directory','mail-source','cancel','clear','append','enqueue','remove','resume'].every(key=>!replies.has('other-'+key));
    })())JS");
    call("return to dialogue document",L"Page.navigate",{{"url",utf8(main_panel_url)}});
    expect("return preserves only the accepted turns","document.querySelectorAll('.turn').length === 2 && !!document.querySelector('.incoming p')");
    call("reload same main document",L"Page.reload",Json::object());
    expect("reload restores same completed turns","document.querySelectorAll('.turn').length === 2 && document.querySelector('.incoming p')?.textContent.startsWith('固定回复：') && "
        "document.querySelector(':nth-last-child(1 of .turn)').dataset.result === 'failed'");
    evaluate("install numbered command checks",R"JS((()=>{
        const bridge=window.chrome.webview, replies=new Map();
        let sequence=0;
        bridge.addEventListener('message',({data})=>{ if(data.request?.startsWith('control-')) replies.set(data.request,data); });
        // 在同一受信文档上获取一次真实请求回包。
        async function ask(fields) {
            const request='control-'+ ++sequence;
            bridge.postMessage({...fields,version:'1',request});
            const end=performance.now()+2000;
            while(!replies.has(request) && performance.now()<end) await new Promise(r=>setTimeout(r,10));
            return replies.get(request);
        }
        // 等待原命令的业务回执，排队期间只读不重投。
        window.panelCommand=async fields=>{
            let {receipt}=await ask(fields);
            const end=performance.now()+2000;
            while(receipt?.state==='queued' && performance.now()<end)
                ({receipt}=await ask({type:'dialogue.read',command:fields.command,revision:''}));
            return receipt;
        };
        return true;
    })())JS");
    evaluate("submit controlled slow round",R"JS((async()=>{
        const r=await panelCommand({type:'dialogue.submit',command:'3',text:'等待桌面停止'});
        window.held={session:r.session,turn:r.turn};
        window.control=(kind,id,target=held)=>panelCommand({type:'dialogue.'+kind,command:id,...target});
        return r.state==='accepted';
    })())JS");
    wait_for("fixed backend holds original request",[gate] { return gate->entered.load() == 1; });
    evaluate("reject stale stop and busy clear",R"JS((async()=>{
        const stale=await control('cancel','4',{session:held.session,turn:'1'});
        const busy=await control('clear','5');
        return stale.state==='stale' && busy.state==='busy';
    })())JS");
    evaluate("reuse stop receipt for the original turn",R"JS((async()=>{
        const r=await control('cancel','6'), same=await control('cancel','6'), conflict=await control('clear','6');
        return r.state==='accepted' && r.turn===held.turn && same.turn===held.turn && same.state==='accepted' && conflict.state==='conflict';
    })())JS");
    expect("cancelled output precedes exit","document.querySelector(':nth-last-child(1 of .turn)')?.dataset.result==='cancelled' && "
        "document.querySelector(':nth-last-child(1 of .turn)').dataset.exit==='pending' && document.querySelector('#dialogue-state').dataset.accepting==='false'");
    wait_for("release late fixed reply",[gate] { gate->release.release(); return true; });
    expect("original cancellation survives late reply","document.querySelector('#dialogue-state').dataset.accepting==='true' && "
        "document.querySelector(':nth-last-child(1 of .turn)').dataset.result==='cancelled' && document.querySelector(':nth-last-child(1 of .turn)').dataset.exit!=='pending' && !document.querySelector(':nth-last-child(1 of .turn) .incoming')");
    evaluate("clear exact idle history and repeat original receipt",R"JS((async()=>{
        return (await control('clear','7')).state==='accepted' && (await control('clear','7')).state==='accepted';
    })())JS");
    expect("cleared display","document.querySelectorAll('.turn').length===0");
    evaluate("send from cleared history",R"JS((async()=>{
        return (await panelCommand({type:'dialogue.submit',command:'8',text:'检查清空后的上下文'})).state==='accepted';
    })())JS");
    expect("new context answers while durable history remains","document.querySelectorAll('.turn').length===1 && "
        "document.querySelector('.turn .incoming p')?.textContent==='固定回复：检查清空后的上下文' && "
        "[...document.querySelectorAll('.history-message p')].some(p=>p.textContent===" + text + ")");
    evaluate("old clear cannot erase new dialogue",R"JS((async()=>{
        return (await control('clear','7')).state==='accepted' && (await control('clear','9')).state==='stale';
    })())JS");
    expect("new dialogue remains visible","document.querySelectorAll('.turn').length===1 && !!document.querySelector('.incoming p')");
    call("reopen functional controls",L"Page.reload",Json::object());
    expect("reloaded composer and reset are available","document.querySelector('#dialogue-state')?.dataset.accepting==='true' && "
        "document.querySelector('#dialogue-clear')?.disabled===false");
    evaluate("open real clear confirmation","document.querySelector('#dialogue-clear').click(); document.querySelector('dialog').open");
    key("dismiss clear with escape","Escape",27);
    expect("dismissal leaves history","!document.querySelector('dialog').open && document.querySelectorAll('.turn').length===1");
    call("narrow composer",L"Emulation.setDeviceMetricsOverride",{{"width",320},{"height",560},{"deviceScaleFactor",1},{"mobile",false}});
    evaluate("submit slow dialogue through the composer",R"JS((()=>{
        const draft=document.querySelector('#dialogue-draft');
        draft.value='等待桌面停止'; draft.dispatchEvent(new Event('input'));
        return Promise.resolve().then(()=>{document.querySelector('#dialogue-send').click(); return true;});
    })())JS");
    wait_for("second fixed reply is in flight",[gate] { return gate->entered.load() == 2; });
    expect("narrow viewport keeps the shared stop accessible","document.querySelector('#dialogue-send[data-action=stop]')?.disabled===false && "
        "document.querySelector('#dialogue-send').getBoundingClientRect().bottom<=innerHeight && document.documentElement.scrollWidth<=innerWidth && document.querySelector('#dialogue-clear').disabled");
    evaluate("stop and then edit while waiting for real exit",R"JS((()=>{
        document.querySelector('#dialogue-send[data-action=stop]').click();
        const draft=document.querySelector('#dialogue-draft');
        draft.value='留给下一轮'; draft.dispatchEvent(new Event('input')); return true;
    })())JS");
    expect("visible closing state while worker still holds the call","document.querySelector('#dialogue-state').textContent==='正在收尾' && "
        "document.querySelector(':nth-last-child(1 of .turn) .turn-status').textContent==='已停止回复' && document.querySelector('#dialogue-send').disabled");
    wait_for("release second cancelled reply",[gate] { gate->release.release(); return true; });
    expect("actual exit enables idle controls","document.querySelector('#dialogue-send[data-action=send]') && document.querySelector('#dialogue-clear')?.disabled===false && "
        "document.querySelector('#dialogue-state').textContent==='可以聊天' && document.querySelector('#dialogue-draft').value==='留给下一轮'");
    evaluate("confirm clear with a retained draft",R"JS((()=>{
        document.querySelector('#dialogue-clear').click();
        const box=document.querySelector('dialog');
        if (!box.open || !box.textContent.includes('草稿会保留')) return false;
        document.querySelector('#dialogue-confirm-clear').click(); return true;
    })())JS");
    expect("clear removes history but preserves editable draft","!document.querySelector('.turn') && !document.querySelector('dialog').open && "
        "document.querySelector('#room-location')?.textContent==='书房 · 书桌旁' && document.querySelector('#dialogue-draft').value==='留给下一轮' && document.activeElement.id==='dialogue-draft'");
    check_dialogue_queue(gate);
    check_dialogue_recovery();
    check_memory_revocation(gate);
    evaluate("select a file then paste an image into the empty composer",R"JS((async()=>{
        const box=document.querySelector('#dialogue-draft'); box.value=''; box.dispatchEvent(new Event('input'));
        const transfer=new DataTransfer(), picker=document.querySelector('.compose-tools input[type=file]:not([accept])');
        transfer.items.add(new File(['附件正文'],'设计笔记.txt',{type:'text/plain'})); picker.files=transfer.files; picker.dispatchEvent(new Event('change'));
        const canvas=document.createElement('canvas'); canvas.width=64; canvas.height=44;
        const ctx=canvas.getContext('2d'); ctx.fillStyle='#d9ebf1'; ctx.fillRect(0,0,64,44);
        ctx.fillStyle='#447c91'; ctx.beginPath(); ctx.moveTo(0,36); ctx.lineTo(22,16); ctx.lineTo(35,26); ctx.lineTo(48,13); ctx.lineTo(64,29); ctx.lineTo(64,44); ctx.lineTo(0,44); ctx.fill();
        ctx.fillStyle='#f5ce87'; ctx.beginPath(); ctx.arc(47,9,5,0,Math.PI*2); ctx.fill();
        const blob=await new Promise(done=>canvas.toBlob(done));
        const clipboard=new DataTransfer(); clipboard.items.add(new File([blob],'配色参考.png',{type:'image/png'}));
        box.dispatchEvent(new ClipboardEvent('paste',{clipboardData:clipboard,bubbles:true,cancelable:true})); return true;
    })())JS");
    expect("file and image previews can send without caption","document.querySelectorAll('.panel-compose .composer-files li').length===2 && "
        "document.querySelector('.panel-compose .composer-files img')?.naturalWidth===64 && !document.querySelector('#dialogue-send').disabled");
    call("reload the unsent multipart draft",L"Page.reload",Json::object());
    expect("draft image and attachment survive reload","document.querySelectorAll('.panel-compose .composer-files li').length===2 && "
        "document.querySelector('.panel-compose .composer-files img')?.naturalWidth===64 && !document.querySelector('#dialogue-send').disabled");
    evaluate("send the fixed attachments","document.querySelector('#dialogue-send').click(); true");
    expect("accepted attachment draft is cleared","!document.querySelector('.panel-compose .composer-files')");
    expect("new message is available or past reading position is pinned","document.querySelector('#history-latest') || !!document.querySelector('.outgoing .composer-files')");
    evaluate("return to the latest message if reading older history","document.querySelector('#history-latest')?.click(); true");
    expect("image and file reached the model input and history","!document.querySelector('.panel-compose .composer-files') && "
        "[...document.querySelectorAll('.incoming p')].some(p=>p.textContent==='收到文本文件和图片') && !!document.querySelector('.outgoing .composer-files img')");
    evaluate("dialogue bridge honors application byte limits",R"JS((async()=>{
        const bridge=window.chrome.webview, replies=new Map();
        const collect=({data})=>{ if(data.request?.startsWith('size-')) replies.set(data.request,data); };
        bridge.addEventListener('message',collect);
        let serial=0;
        // 从真实文档取得一条限定时间内返回的宿主消息。
        async function ask(fields) {
            const request='size-'+ ++serial;
            bridge.postMessage({...fields,version:'1',request});
            const end=performance.now()+1800;
            while(!replies.has(request) && performance.now()<end) await new Promise(r=>setTimeout(r,10));
            return replies.get(request);
        }
        try {
            const read={type:'dialogue.read',command:'',revision:''};
            let command=BigInt((await ask(read)).latestCommand)+1n;
            const excess=await ask({type:'dialogue.submit',command:String(command++),text:'x'.repeat(1024*1024+1)});
            if(excess?.receipt?.state!=='rejected') return false;
            const text=('窗边\n"\u0001').repeat(10000), id=String(command);
            const accepted=await ask({type:'dialogue.submit',command:id,text});
            if(!['queued','accepted'].includes(accepted?.receipt?.state)) return false;
            const end=performance.now()+2500;
            while(performance.now()<end) {
                const s=await ask({...read,command:id}), turn=s?.turns?.at(-1);
                if(turn?.prompt===text && turn.exit==='succeeded')
                    return s.receipt?.turn===turn.turn && turn.answer==='固定回复：'+text;
            }
            return false;
        } finally { bridge.removeEventListener('message',collect); }
    })())JS");
    next();
}

// 让原回合实际保持在途，核对设置中的退出进度与等待提示。
// 步骤：启动并确认原回合 → 通过设置退出 → 核对等待对象和持续时间 → 放行原工作。
void InteractionProbe::start_panel_shutdown(std::shared_ptr<tests::UiDialogueGate> gate) {
    expect("ready to start shutdown fixture","document.querySelector('#dialogue-state')?.dataset.accepting==='true'");
    evaluate("start blocked turn for host shutdown",R"JS((async()=>{
        const draft=document.querySelector('#dialogue-draft'); draft.value='等待桌面停止'; draft.dispatchEvent(new Event('input'));
        await Promise.resolve(); document.querySelector('#dialogue-send').click(); return true;
    })())JS");
    wait_for("fixed model is processing original turn",[gate] { return gate->entered.load()==1; });
    expect("record original active turn","document.querySelector(':nth-last-child(1 of .turn)')?.dataset.exit==='pending' && "
        "(window.fixtureStopTurn=document.querySelector(':nth-last-child(1 of .turn)').dataset.turn)");
    evaluate("confirm shutdown during active turn","document.querySelector('#board-settings').click(); document.querySelector('#settings-runtime').click(); document.querySelector('#host-stop').click(); document.querySelector('#host-confirm-stop').click(); true");
    expect("show verified original turn during shutdown","document.querySelector('#host-shutdown-status')?.textContent.includes('的回合 '+window.fixtureStopTurn+' 退出')");
    evaluate("show long wait while the worker is still in flight",R"JS((async()=>{
        const end=performance.now()+12000;
        while(performance.now()<end) {
            if(document.querySelector('#host-shutdown-status').textContent.includes('已等待 10 秒以上')) return true;
            await new Promise(resolve=>setTimeout(resolve,100));
        }
        return false;
    })())JS");
    wait_for("release original turn after progress is visible",[gate] { gate->release.release(); return true; });
    next();
}
}
