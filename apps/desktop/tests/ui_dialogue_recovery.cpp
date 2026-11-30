#include "../src/interaction_probe.hpp"
#include "ui_main_panel_fixture.hpp"

namespace dfy::ui {
// 在正式页面提交和撤回一份记忆，等固定在途模型退出后重载原提交。
// 步骤：取得真实原件号 → 追加撤权 → 核对实时回合 → 模拟回执到账前刷新并只读原号。
void InteractionProbe::check_memory_revocation(std::shared_ptr<tests::UiDialogueGate> gate) {
    evaluate("save an owner memory through the composer",R"JS((async()=>{
        // 使用页面当前选定的去向输入原话。
        window.typeRevokeFixture=async text=>{
            const box=document.querySelector('#dialogue-draft');
            box.value=text; box.dispatchEvent(new Event('input')); await Promise.resolve();
            const send=document.querySelector('#dialogue-send'); if(send.disabled) return false;
            send.click(); return true;
        };
        return await typeRevokeFixture('记住 窗口回执：临时记忆原件');
    })())JS");
    expect("owner memory retained under the original ID",
        "document.querySelector('#dialogue-state')?.dataset.accepting==='true' && [...document.querySelectorAll('.outgoing[data-stored-message]')]"
        ".some(row=>row.querySelector('p')?.textContent==='记住 窗口回执：临时记忆原件')");
    evaluate("hold one real owner turn before revocation",R"JS((async()=>{
        const note=[...document.querySelectorAll('.outgoing[data-stored-message]')].find(row=>row.querySelector('p')?.textContent==='记住 窗口回执：临时记忆原件');
        window.revokeText='撤回记忆 '+history.state.dialogue.conversation+'/'+note.dataset.storedMessage;
        return await typeRevokeFixture('等待桌面停止');
    })())JS");
    wait_for("owner turn entered the fixed backend",[gate]{return gate->entered==6;});
    expect("empty composer offers stop", "document.querySelector('#dialogue-send[data-action=stop]')?.disabled===false");
    evaluate("capture the original pending intent at submission",R"JS((async()=>{
        if(!await typeRevokeFixture(revokeText)) return false;
        const pending=history.state.dialogue, input=pending.commands[0];
        if(input?.type!=='dialogue.append' || input.text!==revokeText) return false;
        sessionStorage.setItem('fixture-revoke-pending',JSON.stringify(pending));
        sessionStorage.setItem('fixture-submission',input.submission);
        return true;
    })())JS");
    expect("cancellation of admitted append reaches the original input",
        "[...document.querySelectorAll('.turn-input[data-stored-message]')].some(row=>row.querySelector('p')?.textContent===revokeText && row.dataset.state==='cancelled')");
    wait_for("release the cancelled owner's backend",[gate]{gate->release.release(); return true;});
    expect("live command polling leaves no completed revocation in the composer",
        "history.state?.dialogue?.commands.length===0 && document.querySelector('#dialogue-draft')?.value==='' && "
        "!document.querySelector('.panel-compose output')?.textContent.includes('未被接纳')");
    expect("live append shows actual revocation and unsent input without a replay action",R"JS((()=>{
        const row=[...document.querySelectorAll('.turn-input')].find(el=>el.querySelector('p')?.textContent===revokeText);
        return row?.textContent.includes('已撤回记忆读取权') && row.textContent.includes('未带入') && !row.querySelector('button');
    })())JS");
    call("restore the captured pending intent before the next page starts",L"Page.addScriptToEvaluateOnNewDocument",{{"source",R"JS((()=>{
        const saved=sessionStorage.getItem('fixture-revoke-pending');
        if (!saved) return;
        const dialogue=JSON.parse(saved);
        history.replaceState({...history.state,dialogue},'');
        sessionStorage.setItem('dafeiyu.panel.draft',dialogue.commands[0].text);
        sessionStorage.removeItem('fixture-revoke-pending');
    })())JS"}});
    call("reload the panel with the original revocation pending",L"Page.reload",Json::object());
    expect("recovered revocation clears the unchanged draft without re-submitting",R"JS((()=>{
        const status=document.querySelector('output[aria-live]')?.textContent;
        return history.state?.dialogue?.commands.length===0 && document.querySelector('#dialogue-draft')?.value==='' &&
            status?.includes('已撤回记忆读取权') && status.includes('补充未带入') && window.recoveryTraffic?.includes('messages.receipt') &&
            !recoveryTraffic.includes('dialogue.append');
    })())JS");
}

// 用真实面板制造两种刷新边界，在新页面按原编号验证唯一回合及草稿。
// 步骤：截住发送或后续读回 → 刷新主文档 → 核对原命令的实际回合和回复。
void InteractionProbe::check_dialogue_recovery() {
    call("count recovery lookups and original deliveries",L"Page.addScriptToEvaluateOnNewDocument",{{"source",R"JS(document.addEventListener('readystatechange',()=>{
        if (document.readyState!=='interactive' || !sessionStorage.getItem('fixture-submission')) return;
        const bridge=window.chrome.webview, post=bridge.postMessage.bind(bridge);
        window.recoveryTraffic=[];
        Object.defineProperty(bridge,'postMessage',{configurable:true,value:fields=>{
            if(fields.submission===sessionStorage.getItem('fixture-submission')) window.recoveryTraffic.push(fields.type);
            post(fields);
        }});
    }))JS"}});
    for (const bool delivered : {false,true}) {
        const auto prompt = delivered ? "已提交，回执待恢复" : "登记前刷新";
        const auto text = Json(prompt).dump();
        evaluate("hold one command or its receipt across reload",std::string("(async()=>{const delivered=")+(delivered?"true":"false")+",text="+text+R"JS(;
            const bridge=window.chrome.webview, post=bridge.postMessage.bind(bridge);
            let held=false;
            Object.defineProperty(bridge,'postMessage',{configurable:true,value:fields=>{
                if(fields.type==='dialogue.submit' && fields.text===text) {
                    held=true;
                    sessionStorage.setItem('fixture-original',fields.command);
                    sessionStorage.setItem('fixture-submission',fields.submission);
                    if(delivered) post(fields);
                    return;
                }
                if(!held || fields.type!=='dialogue.read') post(fields);
            }});
            const box=document.querySelector('#dialogue-draft');
            box.value=text; box.dispatchEvent(new Event('input')); await Promise.resolve();
            document.querySelector('#dialogue-send').click();
            if(delivered) { box.value='另一个草稿'; box.dispatchEvent(new Event('input')); }
            const original=history.state.dialogue.commands[0];
            return held && original.command===sessionStorage.getItem('fixture-original') && original.submission?.length===36 &&
                original.submission===sessionStorage.getItem('fixture-submission') && Number.isSafeInteger(original.sourceUtcMs);
        })())JS");
        call("reload pending main document",L"Page.reload",Json::object());
        expect("only one restored command reaches its own final turn",
            "location.origin==='https://panel.dafeiyu.invalid' && history.state?.dialogue?.commands.length===0 && "
            "[...document.querySelectorAll('.outgoing p')].filter(p=>p.textContent==="+text+").length===1 && "
            "document.querySelector(':nth-last-child(1 of .turn) .incoming p')?.textContent==="+Json(std::string("固定回复：")+prompt).dump()+
            " && document.querySelector('#dialogue-draft').value==="+Json(delivered?"另一个草稿":"").dump());
        evaluate("check stored receipt before replaying only a missing submission",
            "window.recoveryTraffic?.[0]==='messages.receipt' && recoveryTraffic.filter(t=>t==='dialogue.submit').length==="+std::to_string(delivered ? 0 : 1));
        evaluate("recovered receipt matches original command",R"JS((async()=>{
            const bridge=window.chrome.webview, id=sessionStorage.getItem('fixture-original');
            const found=new Promise(resolve=>{
                const receive=({data})=>{
                    if(data.request!=='recovery-original') return;
                    bridge.removeEventListener('message',receive); resolve(data.receipt);
                };
                bridge.addEventListener('message',receive);
            });
            bridge.postMessage({type:'dialogue.read',version:'1',request:'recovery-original',command:id,revision:''});
            const receipt=await Promise.race([found,new Promise(resolve=>setTimeout(()=>resolve(null),1200))]);
            return receipt?.command===id && receipt.state==='accepted' && receipt.turn===document.querySelector(':nth-last-child(1 of .turn)').dataset.turn;
        })())JS");
    }
}
}
