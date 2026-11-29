#include "../src/interaction_probe.hpp"
#include <fstream>

namespace dfy::ui {
// 从正式页面接续较早的同名任务，并确认答复和原草稿都在正确位置。
// 步骤：重读旧卡 → 点选较早原件 → 核对正式答复与草稿。
void InteractionProbe::start_task_resume(const std::filesystem::path& data) {
    std::ifstream proof(data.parent_path()/"task.json",std::ios::binary);
    const auto expected = Json::parse(proof);
    expect("restarted panel is accepting owner messages","document.querySelector('#dialogue-state')?.dataset.accepting==='true'");
    evaluate("open the old task cards","document.querySelector('#old-tasks summary').click(); true");
    expect("two same-name cards with distinct references","document.querySelectorAll('#old-tasks [data-task-reference]').length===2 && "
        "[...document.querySelectorAll('#old-tasks li strong')].every(title=>title.textContent==="+expected.at("goal").dump()+")");
    evaluate("select the older T03 card by its full reference",R"JS(((reference)=>{
        const cards=[...document.querySelectorAll('#old-tasks [data-task-reference]')];
        if(cards[0].dataset.taskReference===reference) return false;
        const selected=cards[1];
        if(selected.dataset.taskReference!==reference) return false;
        const draft=document.querySelector('#dialogue-draft'), button=selected.querySelector('button');
        if(button.disabled || button.textContent!=='接着聊') return false;
        draft.value='保留这条草稿'; draft.dispatchEvent(new Event('input'));
        button.click(); return true;
    })()JS"+expected.at("reference").dump()+")");
    expect("fixed answer delivered to this chat and draft preserved","document.querySelector('.turn .incoming[data-stored-message] p')?.textContent==="
        "'已核对所选任务的原回执。' && document.querySelector('#dialogue-draft').value==='保留这条草稿'");
    next();
}

// 多个真实窗口共用一个独立的固定响应后台，测试信号只用于控制关闭和断连的边界。
// 步骤：发送窗提交长对话 → 观察窗从原游标追赶 → 新窗口翻到首条并刷新 → 重启后复查原号。
void InteractionProbe::start_history(std::wstring_view mode, const std::filesystem::path& data) {
    const auto marker = [&](const char* file) {
        wait_for(file,[path=data/file] { std::ofstream(path).put('1'); return true; });
    };
    const auto await_marker = [&](const char* file) {
        wait_for(file,[path=data/file] { return std::filesystem::is_regular_file(path); });
    };
    const std::string ready = "document.querySelector('#dialogue-state')?.dataset.accepting==='true'";
    const std::string last = "document.querySelector(':nth-last-child(1 of .turn)')";
    const std::string all = R"JS((()=>{
        const rows=[...document.querySelectorAll('[data-stored-message]')], texts=rows.map(r=>r.querySelector('p')?.textContent);
        return rows.length===38 && new Set(rows.map(r=>r.dataset.storedMessage)).size===38 && rows.every((r,i)=>
            Number.isFinite(Date.parse(r.querySelector('time')?.dateTime)) && (!i || BigInt(r.dataset.storedMessage)>BigInt(rows[i-1].dataset.storedMessage))) &&
            texts[0]==='历史窗口 1' && texts[1]==='固定回复：历史窗口 1' && texts.at(-1)==='固定回复：两个窗口关闭后再回答' &&
            texts.filter(t=>t==='两次独立的同一句').length===2 && texts.filter(t=>t==='固定回复：两次独立的同一句').length===2;
    })())JS";
    expect("formal composer is connected",ready);
    if (mode==L"history-send") {
        await_marker("watch-ready");
        evaluate("bind fixture to the formal send button",R"JS((()=>{
            window.sendFixture=async text=>{
                window.beforeTurn=document.querySelector(':nth-last-child(1 of .turn)')?.dataset.turn;
                const draft=document.querySelector('#dialogue-draft'), button=document.querySelector('#dialogue-send');
                draft.value=text; draft.dispatchEvent(new Event('input')); await Promise.resolve();
                if(button.disabled) return false;
                button.click(); button.click(); return true;
            };
            return true;
        })())JS");
        for (int i=1; i<=18; ++i) {
            const auto prompt = i>16 ? "两次独立的同一句" : "历史窗口 "+std::to_string(i);
            evaluate("send round "+std::to_string(i),"sendFixture("+Json(prompt).dump()+")");
            expect("stored answer "+std::to_string(i),ready+" && "+last+"?.dataset.turn!==window.beforeTurn && "+
                last+"?.querySelector('.incoming[data-stored-message] p')?.textContent==="+Json("固定回复："+prompt).dump());
            if (i==1) { marker("first-stored"); await_marker("watch-disconnected"); }
            if (i==10) { marker("ten-stored"); await_marker("selection-ready"); }
            if (i==12) { marker("twelve-stored"); await_marker("older-ready"); }
        }
        evaluate("submit the delayed question","sendFixture('两个窗口关闭后再回答')");
        await_marker("reply-held");
        await_marker("watch-caught-up");
    } else if (mode==L"history-watch") {
        marker("watch-ready");
        await_marker("first-stored");
        expect("second window independently sees the first pair","document.querySelectorAll('[data-stored-message]').length===2");
        evaluate("hold the observer connection until the UI detects loss",R"JS((async()=>{
            const bridge=window.chrome.webview, post=bridge.postMessage.bind(bridge);
            window.holdReads=true; window.catchup=[];
            Object.defineProperty(bridge,'postMessage',{configurable:true,value:fields=>{
                if(window.holdReads && fields.type==='dialogue.read') return;
                if(!window.holdReads && (fields.type==='messages.subscribe' || fields.direction==='changes')) window.catchup.push(fields);
                post(fields);
            }});
            const end=performance.now()+6500;
            while (document.querySelector('#dialogue-state').dataset.ready==='true' && performance.now()<end)
                await new Promise(done=>setTimeout(done,40));
            return document.querySelector('#dialogue-state').dataset.ready==='false' && document.querySelectorAll('[data-stored-message]').length===2;
        })())JS");
        marker("watch-disconnected");
        await_marker("ten-stored");
        evaluate("resume the original observer","window.holdReads=false; true");
        call("ten pairs reached the observer",L"Runtime.evaluate",{{"returnByValue",true},{"awaitPromise",true},{"expression",R"JS((async()=>{
            const end=performance.now()+6000;
            while(document.querySelectorAll('[data-stored-message]').length!==20 && performance.now()<end)
                await new Promise(done=>setTimeout(done,25));
            return {count:document.querySelectorAll('[data-stored-message]').length,newer:!!document.querySelector('#history-latest'),
                status:document.querySelector('#dialogue-state').textContent,requests:catchup.map(q=>[q.type,q.cursor])};
        })())JS"}},[](const Json& reply){
            const auto result=reply.at("result").value("value",Json::object());
            if(result.value("count",0)!=20) throw std::runtime_error("ten delivered pairs: "+result.dump());
        });
        evaluate("select the last delivered reply at the bottom",R"JS((async()=>{
            const list=document.querySelector('.transcript');
            list.scrollTop=list.scrollHeight; await new Promise(done=>requestAnimationFrame(done));
            const p=[...list.querySelectorAll('.incoming p')].at(-1), range=document.createRange();
            range.selectNodeContents(p); const sel=getSelection(); sel.removeAllRanges(); sel.addRange(range);
            window.chosen={node:p,text:sel.toString(),y:p.getBoundingClientRect().top,scroll:list.scrollTop};
            return chosen.text==='固定回复：历史窗口 10';
        })())JS");
        marker("selection-ready");
        await_marker("twelve-stored");
        expect("new replies preserve the selected node, text and reading position",R"JS((()=>{
            const list=document.querySelector('.transcript');
            return !!list.querySelector('#history-latest') && chosen.node.isConnected && getSelection().toString()===chosen.text &&
                getSelection().containsNode(chosen.node,true) && Math.abs(chosen.node.getBoundingClientRect().top-chosen.y)<2 &&
                Math.abs(list.scrollTop-chosen.scroll)<2;
        })())JS");
        evaluate("release selection and explicitly follow the most recent reply",
            "getSelection().removeAllRanges(); document.querySelector('#history-latest').click(); true");
        expect("the latest view catches both pairs","document.querySelectorAll('[data-stored-message]').length===24");
        evaluate("scroll back to an earlier reply with no text selected",R"JS((async()=>{
            const list=document.querySelector('.transcript'), row=list.querySelectorAll('[data-stored-message]')[5];
            list.scrollTop+=row.getBoundingClientRect().top-list.getBoundingClientRect().top+7;
            await new Promise(done=>requestAnimationFrame(done));
            window.reading={node:row,y:row.getBoundingClientRect().top,scroll:list.scrollTop};
            return getSelection().isCollapsed && Math.abs(reading.y-list.getBoundingClientRect().top+7)<2;
        })())JS");
        marker("older-ready");
        await_marker("reply-held");
        expect("incoming replies preserve the earlier message and its pixel offset",R"JS((()=>{
            const list=document.querySelector('.transcript');
            return !!list.querySelector('#history-latest') && reading.node.isConnected &&
                Math.abs(reading.node.getBoundingClientRect().top-reading.y)<2 && Math.abs(list.scrollTop-reading.scroll)<2;
        })())JS");
        evaluate("return to live reading","document.querySelector('#history-latest').click(); true");
        expect("second window catches every missed row from its prior cursor",R"JS((()=>{
            const list=document.querySelector('.transcript'), rows=[...list.querySelectorAll('[data-stored-message]')];
            return rows.length===37 && new Set(rows.map(r=>r.dataset.storedMessage)).size===37 &&
                rows.filter(r=>r.querySelector('p').textContent==='两次独立的同一句').length===2 &&
                rows.at(-1).querySelector('p').textContent==='两个窗口关闭后再回答' &&
                Math.abs(list.scrollHeight-list.clientHeight-list.scrollTop)<2 &&
                catchup[0]?.type==='messages.subscribe' && catchup.some(r=>r.direction==='changes' && BigInt(r.cursor)>0n);
        })())JS");
        marker("watch-caught-up");
    } else if (mode==L"history-reopen") {
        expect("newest page includes the closed-window answer","document.querySelector('#history-earlier') && "+
            last+"?.querySelector('.incoming[data-stored-message] p')?.textContent==='固定回复：两个窗口关闭后再回答' && "+
            "![...document.querySelectorAll('.outgoing p')].some(p=>p.textContent==='历史窗口 1')");
        evaluate("page back from the real transcript","document.querySelector('#history-earlier').click(); true");
        expect("first page and all committed pairs",all);
        evaluate("read an older message partway down the first page",R"JS((()=>{
            const list=document.querySelector('.transcript'), top=list.getBoundingClientRect().top;
            const row=list.querySelectorAll('[data-stored-message]')[5];
            list.scrollTop+=row.getBoundingClientRect().top-top+8;
            const first=[...list.querySelectorAll('[data-stored-message]')].find(el=>el.getBoundingClientRect().bottom>top);
            sessionStorage.setItem('fixture-position',JSON.stringify([first.dataset.storedMessage,first.getBoundingClientRect().top-top]));
            window.fixtureBeforeRefresh=true; return first===row;
        })())JS");
        call("refresh the same window after reading the oldest page",L"Page.reload",Json::object());
        expect("refresh restores the loaded range","!window.fixtureBeforeRefresh && "+all);
        expect("refresh restores the same visible message and pixel offset",R"JS((()=>{
            const [message,offset]=JSON.parse(sessionStorage.getItem('fixture-position')), list=document.querySelector('.transcript');
            const row=list.querySelector('[data-stored-message="'+message+'"]');
            return !!row && Math.abs(row.getBoundingClientRect().top-list.getBoundingClientRect().top-offset)<2;
        })())JS");
    } else {
        expect("uncertain prior delivery retains its original text","document.querySelector('[data-receipt=unknown] button') && "
            "document.querySelector('[data-receipt=unknown]').parentElement.querySelector('p').textContent==='重启前待核对的原话'");
        evaluate("capture only the user-requested receipt check",R"JS((()=>{
            const bridge=window.chrome.webview, post=bridge.postMessage.bind(bridge);
            window.rechecked=[]; window.writes=0;
            Object.defineProperty(bridge,'postMessage',{configurable:true,value:fields=>{
                if(fields.type==='messages.receipt') window.rechecked.push(fields);
                if(fields.type==='dialogue.submit') ++window.writes;
                post(fields);
            }});
            document.querySelector('[data-receipt=unknown] button').click(); return true;
        })())JS");
        expect("unknown is rechecked under the original submission without resending",R"JS(rechecked.length===1 &&
            rechecked[0].source==='desktop' && rechecked[0].submission==='interrupted-original' && writes===0 &&
            document.querySelector('[data-receipt=unknown]')?.textContent.includes('已核对，结果仍未知'))JS");
        std::ifstream proof(data/"revoke-intent.json",std::ios::binary);
        const auto dialogue=Json::parse(proof);
        call("enable document lifecycle events for receipt recovery",L"Page.enable",Json::object());
        call("restore the original submission and observe only its WebView traffic",L"Page.addScriptToEvaluateOnNewDocument",
            {{"source","(()=>{const dialogue="+dialogue.dump()+R"JS(;
                history.replaceState({...history.state,dialogue},'');
                sessionStorage.setItem('dafeiyu.panel.draft',dialogue.draft);
                window.revocationTraffic=[];
                document.addEventListener('readystatechange',()=>{
                    if(document.readyState!=='interactive') return;
                    const bridge=window.chrome.webview, post=bridge.postMessage.bind(bridge);
                    Object.defineProperty(bridge,'postMessage',{configurable:true,value:fields=>{
                        if(fields.submission===dialogue.commands[0].submission) revocationTraffic.push(fields.type);
                        post(fields);
                    }});
                });
            })())JS"}});
        call("reload after the original host exited",L"Page.reload",Json::object());
        expect("revocation recovery preserves the newer draft","document.querySelector('#dialogue-draft')?.value==='刷新前编辑的另一段草稿'");
        expect("revocation recovery completes its matching intent","history.state?.dialogue?.commands.length===0");
        expect("unknown delivery has its distinct composer notice",
            "document.querySelector('.panel-compose output')?.textContent.includes('已撤回记忆读取权') && "
            "document.querySelector('.panel-compose output').textContent.includes('投递结果待核对')");
        expect("unknown historic revocation can be checked by original ID",R"JS([...document.querySelectorAll('[data-receipt=unknown]')]
            .some(el=>el.textContent.includes('已撤回记忆读取权') && el.querySelector('button')))JS");
        expect("identical text on a different source message cannot inherit the revocation",R"JS((()=>{
            const rows=[...document.querySelectorAll('.outgoing[data-stored-message]')].filter(el=>el.querySelector('p')?.textContent.startsWith('撤回记忆 '));
            return rows.length===2 && rows[0].dataset.storedMessage!==rows[1].dataset.storedMessage &&
                rows[0].querySelector('p').textContent===rows[1].querySelector('p').textContent &&
                rows.filter(el=>el.textContent.includes('已撤回记忆读取权')).length===1 &&
                rows.some(el=>el.querySelector('[data-receipt=stale]') && !el.textContent.includes('已撤回记忆读取权'));
        })())JS");
        expect("restored window only read the original submission",
            "window.revocationTraffic?.length>0 && revocationTraffic.every(type=>type==='messages.receipt')");
        evaluate("check original permission and delivery again",R"JS((()=>{
            window.beforeManualRead=revocationTraffic.length;
            [...document.querySelectorAll('[data-receipt=unknown]')].find(el=>el.textContent.includes('已撤回记忆读取权')).querySelector('button').click(); return true;
        })())JS");
        expect("manual lookup retains the separation of effects without a new submission",R"JS(
            revocationTraffic.length>beforeManualRead && revocationTraffic.every(type=>type==='messages.receipt') && [...document.querySelectorAll('[data-receipt=unknown]')]
                .some(el=>el.textContent.includes('已撤回记忆读取权') && el.textContent.includes('原消息的投递结果仍未知')))JS");
        // 在实际归档气泡验证初始排版、逐帧追加、首块身份和复制使用的完整原文。
        expect("long original uses a bounded preview", "document.querySelector('.history-message .long-message button')?.textContent==='展开全文'");
        evaluate("expand the same original incrementally and copy its complete text", R"JS((async()=>{
            const box=document.querySelector('.history-message .long-message'), body=box.querySelector('p');
            const [expand,copy]=box.querySelectorAll('button'), first=body.firstChild;
            const raw='x'.repeat(2047)+'👩‍💻\r\n'+'y'.repeat(32000)+'末尾';
            if(body.textContent!=='x'.repeat(2047)) return false;
            let copied;
            Object.defineProperty(navigator,'clipboard',{configurable:true,value:{writeText:async text=>{copied=text}}});
            try { copy.click(); await Promise.resolve(); } finally { delete navigator.clipboard; }
            if(copied!==raw) return false;
            expand.click();
            let count=1;
            const deadline=performance.now()+6000;
            while(body.textContent!==raw && performance.now()<deadline){
                await new Promise(done=>requestAnimationFrame(done));
                if(body.childElementCount>count+1 || body.firstChild!==first) return false;
                count=body.childElementCount;
            }
            if(body.textContent!==raw || count<10) return false;
            expand.click(); await Promise.resolve();
            return body.firstChild===first && body.childElementCount===1;
        })())JS");
        // 用实际渲染的持久号逐帧核对变动，同时连续向旧页移动并固定一个深处的像素锚点。
        call("measure real transcript frames",L"Runtime.evaluate",{{"returnByValue",true},{"awaitPromise",true},{"expression",R"JS((async()=>{
            const list=document.querySelector('.transcript'), pick=()=>[...list.querySelectorAll('[data-entry]')];
            const paint=()=>new Promise(resolve=>requestAnimationFrame(resolve));
            const contents=elements=>new Map(elements.map(el=>[el.dataset.entry,el.textContent]));
            let previous=contents(pick()), clickedAt=-Infinity, before=performance.now();
            const proof={frames:0,peakRows:0,mostAdded:0,mostRemoved:0,mostEdited:0,longestFrameMs:0,pages:0};
            const end=before+18000;
            while(performance.now()<end){
                const at=await paint(), elements=pick(), rows=contents(elements);
                const ids=elements.filter(el=>el.classList.contains('history-message')).map(el=>BigInt(el.querySelector('[data-stored-message]').dataset.storedMessage));
                if(rows.size!==elements.length || !ids.every((id,i)=>!i || ids[i-1]<id)) throw Error('repeated or unordered visible row');
                const added=[...rows.keys()].filter(k=>!previous.has(k)).length;
                const removed=[...previous.keys()].filter(k=>!rows.has(k)).length;
                const updated=[...rows].filter(([k,v])=>previous.has(k) && previous.get(k)!==v).length;
                proof.frames++; proof.peakRows=Math.max(proof.peakRows,rows.size);
                proof.mostAdded=Math.max(proof.mostAdded,added); proof.mostRemoved=Math.max(proof.mostRemoved,removed);
                proof.mostEdited=Math.max(proof.mostEdited,updated+Math.max(added,removed));
                proof.longestFrameMs=Math.max(proof.longestFrameMs,at-before);previous=rows;before=at;
                const target=elements.find(el=>el.querySelector('p')?.textContent==='多页档案 72');
                if(target && at-clickedAt>320){
                    const anchor=target.querySelector('[data-stored-message]')??target;
                    const top=list.getBoundingClientRect().top;
                    list.scrollTop+=anchor.getBoundingClientRect().top-top+6;
                    const first=[...list.querySelectorAll('[data-stored-message]')].find(el=>el.getBoundingClientRect().bottom>top);
                    if(!first)throw Error('no visible anchor');
                    sessionStorage.setItem('long-archive-anchor',JSON.stringify([first.dataset.storedMessage,first.getBoundingClientRect().top-top]));
                    return proof;
                }
                const older=document.querySelector('#history-earlier');
                if(!target && older && !older.disabled && at-clickedAt>320){older.click();clickedAt=at;proof.pages++;}
            }
            throw Error('deep history was not reached');
        })())JS"}},[data](const Json& reply){
            if (reply.contains("exceptionDetails")) throw std::runtime_error("long transcript navigation did not finish");
            const auto& result=reply.at("result").at("value");
            std::ofstream(data/"frame-budget.json")<<result.dump();
            if (result.at("pages").get<unsigned>()<10 || result.at("peakRows").get<unsigned>()>96 ||
                result.at("mostEdited").get<unsigned>()>6)
                throw std::runtime_error("visible transcript exceeded the per-frame or window budget");
        });
        call("reload the deep reading position",L"Page.reload",Json::object());
        call("the real archive reopens at the same durable row and pixel offset",L"Runtime.evaluate",
            {{"returnByValue",true},{"awaitPromise",true},{"expression",R"JS((async()=>{
            const end=performance.now()+18000;
            while(performance.now()<end){
                const saved=sessionStorage.getItem('long-archive-anchor'),list=document.querySelector('.transcript');
                if(saved && list){
                    const [id,y]=JSON.parse(saved), row=list.querySelector('[data-stored-message="'+id+'"]');
                    if(row && Math.abs(row.getBoundingClientRect().top-list.getBoundingClientRect().top-y)<2 &&
                        list.querySelector('#history-latest')) return {matched:true};
                }
                await new Promise(done=>setTimeout(done,25));
            }
            const list=document.querySelector('.transcript'), saved=JSON.parse(sessionStorage.getItem('long-archive-anchor')??'null');
            const row=saved&&list?.querySelector('[data-stored-message="'+saved[0]+'"]');
            return {matched:false,saved,position:sessionStorage.getItem('dafeiyu.panel.history-position'),
                boundary:sessionStorage.getItem('dafeiyu.panel.history'),current:row?row.getBoundingClientRect().top-list.getBoundingClientRect().top:null,
                newer:!!list?.querySelector('#history-latest'),first:list?.querySelector('[data-stored-message]')?.dataset.storedMessage};
        })())JS"}},[](const Json& reply){
            const auto result=reply.at("result").value("value",Json::object());
            if (!result.value("matched",false)) throw std::runtime_error("restored reading position differs: "+result.dump());
        });
        evaluate("return to newly submitted messages without showing a backwards pair",R"JS((async()=>{
            document.querySelector('#history-latest').click();
            const end=performance.now()+3000;
            while(performance.now()<end){
                await new Promise(resolve=>requestAnimationFrame(resolve));
                const ids=[...document.querySelectorAll('.history-message [data-stored-message]')].map(el=>BigInt(el.dataset.storedMessage));
                if(!ids.every((id,i)=>!i || ids[i-1]<id)) return false;
                if(document.querySelector('.transcript [data-receipt=unknown]')) return true;
            }
            return false;
        })())JS");
        // 在浏览器桥延迟一份聊天轮询，房间仍走原通道，归还原请求后正常接收回包。
        evaluate("a slow dialogue poll stays unique while room requests continue",R"JS((async()=>{
            const bridge=window.chrome.webview, original=bridge.postMessage.bind(bridge), waiting=[];
            let rooms=0;
            Object.defineProperty(bridge,'postMessage',{configurable:true,value:fields=>{
                if(fields.type==='dialogue.read' && !fields.command){waiting.push(fields);return;}
                if(fields.type==='room.read')rooms++;
                original(fields);
            }});
            await new Promise(resolve=>setTimeout(resolve,1400));
            Object.defineProperty(bridge,'postMessage',{configurable:true,value:original});
            waiting.forEach(original);
            return waiting.length===1 && rooms>=1;
        })())JS");
        expect("latest original returns inside a bounded DOM",R"JS(!document.querySelector('#history-latest') &&
            document.querySelector('.transcript [data-receipt=unknown]') && document.querySelectorAll('.transcript [data-entry]').length<=96)JS");
    }
    next();
}
}
