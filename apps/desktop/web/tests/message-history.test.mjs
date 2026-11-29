import { test } from 'node:test';
import assert from 'node:assert/strict';
import { memoryRevocationLabel, useMessageHistory } from '../src/message-history.ts';
import { messageTimeline } from '../src/message-timeline.ts';
import { frameUpdates, frameList } from '../src/frame-updates.ts';
import { nextMessageBlock } from '../src/message-block.ts';
import { transcriptWindow } from '../src/transcript-window.ts';
import { historyCache } from '../src/history-cache.ts';
import { shallowRef } from 'vue';
import { originalReceipt, recoverDialogue, rememberDialogue } from '../src/dialogue-recovery.ts';

// 在中文、跨块表情、组合字符和连续长段中逐块还原原文。
test('long message blocks preserve original text and make bounded progress', () => {
  for (const tail of ['👩‍💻','e\u0301','\r\n','文','a'+'\u0301'.repeat(5000)]) {
    const text = 'x'.repeat(2047) + tail + 'y'.repeat(4000);
    let offset=0;
    const chunks=[];
    while (offset<text.length) {
      const chunk=nextMessageBlock(text,offset);
      assert.ok(chunk.length>0 && chunk.length<=2048);
      chunks.push(chunk); offset+=chunk.length;
    }
    if (tail.length>1) assert.equal(chunks[0], 'x'.repeat(2047));
    assert.equal(chunks.join(''),text);
  }
});

// 仅凭权限事务留下的原始回执显示实效，投递取消和重启后的未知状态可独立存在。
test('memory revocation stays visible independently of model admission', () => {
  const effect = { reference: 'fixture/1', revision: '2', changed: true };
  for (const state of ['waiting', 'cancelled', 'accepted', 'unknown']) {
    assert.equal(memoryRevocationLabel({ state, memoryRevocation: effect }), '已撤回记忆读取权（权限修订 2）');
  }
  assert.equal(memoryRevocationLabel({ memoryRevocation: { ...effect, changed: false } }), '该记忆的读取权此前已撤回（权限修订 2）');
  assert.equal(memoryRevocationLabel({ state: 'accepted' }), '');
  assert.equal(memoryRevocationLabel({ memoryRevocation: { changed: true } }), '');
});

// 构造带相同原话的不同已提交消息，修订号独立于消息号。
function sample(id, revision = id) {
  return { message: String(id), revision: String(revision), utcMs: 1000 + id, sender: 'user', route: 'send',
    text: '同一句', source: 'desktop', submission: 'test-' + id, receipt: { state: 'accepted' } };
}

// 固定前端桥的收发时序，真实数据协议另由原生集成覆盖。
function fixture() {
  const sent = [];
  const storage = new Map();
  globalThis.sessionStorage = { getItem: key => storage.get(key) ?? null, setItem: (key, value) => storage.set(key, value) };
  const frames = new Map();
  let frame = 0;
  globalThis.window = { chrome: { webview: { postMessage: message => sent.push(message) } },
    requestAnimationFrame: fn => { frames.set(++frame, fn); return frame; }, cancelAnimationFrame: id => frames.delete(id) };
  // 像浏览器一样只执行本帧开始时已登记的任务，下一批留到下一帧。
  const tick = () => { const pending = [...frames.values()]; frames.clear(); for (const draw of pending) draw(); };
  return { sent, storage, tick, frames };
}

// 覆盖固定快照翻页与新回执交错、重新订阅、乱序回包以及刷新后恢复到首条。
test('history resumes from applied pages and preserves independent equal messages', () => {
  const { sent, tick } = fixture();
  let view = useMessageHistory();
  const reply = (event, fields, request = sent.at(-1)) => {
    view.receive({ version: '1', event, request: request.request, conversation: 'logical', instance: 'resident', watermark: '5', ...fields });
    tick();
  };
  view.pulse(undefined);
  reply('messages.subscribed', { watermark: '3' });
  reply('messages.page', { through: '3', next: '2', more: true, records: [sample(3), sample(2)] });
  view.pulse('5');
  reply('messages.page', { through: '5', next: '5', more: false, records: [sample(1, 4), sample(4, 5)] });
  view.earlier();
  assert.equal(sent.at(-1).through, '3');
  assert.equal(sent.at(-1).cursor, '2');
  const outdated = sent.at(-1);
  view.disconnect(); view.pulse(undefined);
  reply('messages.page', { through: '3', next: '1', more: false, records: [sample(1)] }, outdated);
  reply('messages.subscribed', {});
  reply('messages.page', { through: '3', next: '1', more: false, records: [sample(1)] });
  assert.deepEqual(view.rows.value.map(row => [row.message, row.revision]), [['1','4'],['2','2'],['3','3'],['4','5']]);
  view = useMessageHistory(); view.pulse(undefined);
  reply('messages.subscribed', {});
  reply('messages.page', { through: '5', next: '3', more: true, records: [sample(4,5),sample(3)] });
  assert.equal(sent.at(-1).cursor, '3');
  reply('messages.page', { through: '5', next: '1', more: false, records: [sample(2),sample(1,4)] });
  assert.equal(view.rows.value.length, 4);
  assert.equal(view.more.value, false);
});

// 用多帧历史页与交错修订验证积压背压、严格顺序、连接断开和固定预算。
test('history applies a bounded frame before requesting another page', t => {
  const {sent, tick, frames} = fixture(), history = useMessageHistory();
  const receive = (event, data) => history.receive({version:'1', event, request:sent.at(-1).request,
    conversation:'profile', instance:'host', watermark:'24', ...data});
  history.pulse(undefined);
  receive('messages.subscribed',{});
  const rows = Array.from({length:24}, (_,i) => sample(24-i));
  receive('messages.page',{through:'24',next:'1',more:false,records:rows});
  history.pulse('25');
  assert.equal(history.rows.value.length,0);
  assert.equal(sent.length,2);
  assert.equal(frames.size,1);
  let time = 0;
  const clock = t.mock.method(performance,'now',() => time += 5);
  tick();
  assert.equal(history.rows.value.length,1);
  clock.mock.restore();
  let previous = 1;
  while (history.rows.value.length < 24) {
    assert.equal(sent.length,2);
    tick();
    assert.ok(history.rows.value.length - previous <= 6 && history.rows.value.length > previous);
    previous = history.rows.value.length;
  }
  assert.deepEqual(history.rows.value.map(row => row.message),Array.from({length:24},(_,i)=>String(i+1)));
  assert.equal(sent.length,3);
  assert.deepEqual([sent[2].direction,sent[2].cursor,sent[2].through],['changes','24','25']);
  receive('messages.page',{through:'25',next:'25',more:false,records:[sample(3,25)]});
  history.disconnect();
  assert.equal(frames.size,0);
  tick();
  assert.equal(history.rows.value[2].revision,'3');
});

// 窗口轮询与界面编辑总在同一批到达时，待发的首屏与修订读在绘制结束后自行恢复。
test('render backlog releasing starts an archive fetch without another dialogue poll', () => {
  const {tick,sent} = fixture(), frames = frameUpdates();
  const history = useMessageHistory(frames), list = frameList(frames, row => row);
  list.replace(['1']); history.pulse(undefined);
  assert.equal(sent.length,0);
  tick();
  assert.equal(sent.at(-1).type,'messages.subscribe');
  list.replace(['2']);
  history.receive({version:'1',event:'messages.subscribed',request:sent.at(-1).request,
    conversation:'profile',instance:'host',watermark:'0'});
  assert.equal(sent.length,1);
  tick();
  assert.equal(sent.at(-1).type,'messages.read');
});

// 活动回合与队列共用帧额度，在途刷新保留最新快照且任何中间帧只渲染一次原身份。
test('live turns and queued messages share frame work and finish the latest snapshot', () => {
  const {tick} = fixture(), frames = frameUpdates();
  const turns = frameList(frames, s => s), queue = frameList(frames, s => s);
  const original = Array.from({length:12}, (_,i) => String(i));
  turns.replace(original); queue.replace(original);
  tick();
  assert.ok(turns.rows.value.length > 0 && queue.rows.value.length > 0);
  assert.ok(turns.rows.value.length + queue.rows.value.length <= 6);
  queue.replace(['obsolete']); queue.replace(['8','2','new']);
  while (frames.busy) {
    tick();
    for (const {rows} of [turns,queue]) assert.equal(new Set(rows.value).size,rows.value.length);
  }
  assert.deepEqual(turns.rows.value,original);
  assert.deepEqual(queue.rows.value,['8','2','new']);
  turns.replace([]); queue.replace(['late']); turns.close(); queue.close();
  assert.equal(frames.busy,false);
});

// 向更早、更新和不重叠窗口移动时，每一个中间绘制也应保持已提交消息的顺序。
test('displayed archive stays in order on every intermediate navigation frame', () => {
  const {tick}=fixture(), frames=frameUpdates(), list=frameList(frames,row=>String(row));
  for(const start of [100,124,100,300,1]){
    const target=Array.from({length:72},(_,i)=>start+i);
    list.replace(target);
    while(frames.busy){
      tick();
      assert.ok(list.rows.value.every((id,at,rows)=>!at || id>rows[at-1]));
    }
    assert.deepEqual(list.rows.value,target);
  }
});

// 对三万条原件计数数组读取，深处定位只访问二分索引和当前三页，原锚仍可往返。
test('timeline input never walks the full retained archive when navigating or restoring', () => {
  const data=Array.from({length:30000},(_,i)=>sample(i+1));
  let reads=0;
  const source=shallowRef(new Proxy(data,{get(target,property,receiver){
    if(typeof property==='string' && /^\d+$/.test(property)) ++reads;
    return Reflect.get(target,property,receiver);
  }}));
  const window=transcriptWindow(source);
  assert.equal(window.view.value.rows.length,72);
  assert.equal(reads,72);
  assert.equal(window.view.value.rows.at(-1).message,'30000');
  reads=0;
  assert.ok(window.reveal('997'));
  assert.ok(window.view.value.rows.some(row=>row.message==='997'));
  assert.ok(reads>=72 && reads<120);
  window.earlier(()=>assert.fail('should not fetch a cached page'));
  assert.ok(window.view.value.rows.some(row=>row.message==='997'));
  window.newer(); window.latest();
  assert.equal(window.view.value.newer,false);
  assert.equal(window.view.value.rows.length,72);
});

// 用有空洞的持久号往返浏览 2,400 条原件，核对淘汰、相邻回读和刷新时实际请求的页数。
test('bounded archive pages in both directions and reopens directly at the saved row', () => {
  const {sent,storage,tick,frames}=fixture();
  let history=useMessageHistory(), handled=0, peak=0;
  const total=2400, last=total*2;
  const data=Array.from({length:total},(_,i)=>({...sample(2*i+2),text:String(i).padEnd(4096,'x')}));
  // 按正式协议发送固定上界内的一页，并让共享的浏览器帧调度器排空。
  function settle() {
    while (handled<sent.length || frames.size) {
      if (frames.size) { tick(); continue; }
      const request=sent[handled++], envelope={version:'1',request:request.request,conversation:'chat',instance:'A',watermark:String(last)};
      if (request.type==='messages.subscribe') { history.receive({...envelope,event:'messages.subscribed'}); continue; }
      const id=Number(request.cursor), forward=request.direction==='newer';
      const eligible=forward ? data.filter(row=>Number(row.message)>id) : data.filter(row=>!id || Number(row.message)<id).reverse();
      const records=eligible.slice(0,request.limit);
      history.receive({...envelope,event:'messages.page',through:request.through,records,next:records.at(-1)?.message ?? request.cursor,more:eligible.length>records.length});
    }
    peak=Math.max(peak,history.rows.value.length);
    assert.ok(history.rows.value.length<=144 && history.viewport.view.value.rows.length<=72);
  }
  history.pulse(); settle();
  const visited=new Set();
  while (true) {
    for (const row of history.viewport.view.value.rows) visited.add(row.message);
    if (!history.more.value && !history.viewport.view.value.start) break;
    history.viewport.pin(); history.viewport.earlier(history.earlier); settle();
  }
  assert.equal(visited.size,total);
  assert.equal(peak,144);
  const returning=new Set();
  while (true) {
    for (const row of history.viewport.view.value.rows) returning.add(row.message);
    if (!history.newerOnDisk.value && !history.viewport.view.value.newer) break;
    history.newer(); settle();
  }
  assert.equal(returning.size,total);
  storage.set('dafeiyu.panel.history-position',JSON.stringify({conversation:'chat',message:'448',offset:-3}));
  const start=sent.length;
  history=useMessageHistory(); history.pulse(); settle();
  const reads=sent.slice(start).filter(q=>q.type==='messages.read');
  assert.deepEqual(reads.map(q=>[q.direction,q.cursor]),[['history','449'],['newer','448'],['newer','496']]);
  assert.ok(history.viewport.view.value.rows.some(row=>row.message==='448'));
  history.latestPage(); settle();
  assert.equal(history.rows.value.at(-1).message,String(last));
  assert.equal(sent.at(-1).cursor,'0');
  storage.set('dafeiyu.panel.history-position',JSON.stringify({conversation:'chat',message:'447',offset:-3}));
  history=useMessageHistory(); history.pulse(); settle();
  assert.equal(history.rows.value.at(-1).message,String(last));
  assert.equal(history.restoring.value,false);
});

// 多字节正文先触发字节限额；未显示的回执优先回收，单条超额和重复修订都有确定边界。
test('text bytes, detached receipts and the displayed anchor have independent bounds', () => {
  const cache=historyCache(), large='文'.repeat(256*1024);
  for(let i=1;i<=12;++i) { cache.show(cache.retain({...sample(i),text:large})); cache.trim(false); }
  assert.deepEqual(cache.rows.value.map(r=>r.message),['8','9','10','11','12']);
  cache.retain({...sample(3,14),text:large});
  assert.equal(cache.trim(false).watermark,14n);
  assert.equal(cache.get('3'),undefined);
  cache.show(cache.retain({...sample(13),text:large})); cache.trim(false,'8');
  assert.equal(cache.rows.value[0].message,'8'); assert.equal(cache.get('13'),undefined);
  cache.show(cache.retain({...sample(20),text:'大'.repeat(1500000)})); cache.trim(false);
  assert.deepEqual(cache.rows.value.map(r=>r.message),['20']);
  cache.show(cache.retain(sample(21))); cache.trim(false);
  assert.deepEqual(cache.rows.value.map(r=>r.message),['21']);
});

// 复查在旧页进入帧队列后才返回且立即被淘汰时，原请求必须升到已见修订再显示。
test('an evicted receipt still guards a queued older page against stale state', () => {
  const {sent,tick,frames}=fixture(), history=useMessageHistory();
  const envelope={version:'1',conversation:'chat',instance:'A',watermark:'5'};
  history.pulse(); history.receive({...envelope,event:'messages.subscribed',request:sent.at(-1).request});
  history.receive({...envelope,event:'messages.page',request:sent.at(-1).request,through:'5',next:'4',more:true,records:[sample(5),sample(4)]});
  while(frames.size) tick();
  history.earlier();
  history.receive({...envelope,event:'messages.page',request:sent.at(-1).request,through:'5',next:'3',more:false,records:[sample(3)]});
  let returned;
  history.receipt('desktop','test-3',row=>{returned=row;});
  history.receive({...envelope,watermark:'7',event:'messages.receipt',request:sent.at(-1).request,record:{...sample(3,7),text:'z'.repeat(4194305)}});
  assert.equal(returned.revision,'7');
  while(frames.size) tick();
  assert.equal(history.rows.value.some(row=>row.message==='3'),false);
  assert.deepEqual([sent.at(-1).direction,sent.at(-1).cursor,sent.at(-1).through],['history','4','7']);
});

// 同一原生回合的新实例和独立消息不会因正文相同而相互覆盖。
test('timeline associates final deliveries with their original instance and turn', () => {
  const a = sample(1), b = sample(2);
  a.receipt = { state: 'accepted', instance:'old', session:'1', turn:'1', nativeMessage:'0' };
  b.receipt = { ...a.receipt, instance: 'new' };
  const current = { session:'1', turn:'1', queuedMessage:'0', inputs:[] };
  const final = { ...sample(3), sender:'assistant', source:'main', route:'reply', instance:'new', session:'1', turn:'1',
    delivery:'new/1/1/final', receipt:{state:'delivered'} };
  const separate = { ...final, message:'4', delivery:'another-notice' };
  const blocks = messageTimeline([a,b,final,separate],[current],'new');
  assert.equal(blocks.length, 3);
  assert.equal(blocks[0].row.message,'1');
  assert.equal(blocks[1].prompt.message,'2');
  assert.deepEqual(blocks[1].answers.map(row=>row.message),['3']);
  assert.equal(blocks[2].row.message,'4');
});

// 显式发言和最终文本都以实际投递号显示，同文的其他回合及多次正式发言各有自己的消息。
test('explicit and final deliveries render once per stored row, never from a model result alone', () => {
  const turns = [1,2,3].map(i=>({session:'1',turn:String(i),queuedMessage:'0',inputs:[],answer:'同一回答'}));
  const delivered = (id,turn,suffix)=>({ ...sample(id), sender:'assistant', source:'main', route:'reply', text:'同一回答',
    instance:'resident', session:'1', turn:String(turn), delivery:'resident/1/'+turn+'/'+suffix, receipt:{state:'delivered'} });
  const rows = [delivered(1,1,'tool-first'), delivered(2,2,'tool-second'), delivered(3,2,'final'),
    {...delivered(4,3,'final'),receipt:{state:'pending'}}];
  const blocks = messageTimeline(rows,turns,'resident');
  assert.deepEqual(blocks.map(entry=>entry.answers.map(r=>r.message)),[['1'],['2','3'],[]]);
});

// 刷新后的每种持久回执沿用原窗口命令语义，仅肯定接纳才清除未改草稿。
test('recovered submissions agree with native command receipts', () => {
  const fields = { type:'dialogue.append', command:'9', text:'旧补充', submission:'original', sourceUtcMs:80,
    instance:'original-host', session:'3', turn:'8' };
  const row = { ...sample(1), submission:fields.submission, text:fields.text, sourceUtcMs:80, route:'append',
    target:{instance:fields.instance, session:fields.session, turn:fields.turn} };
  for (const [expected, states] of Object.entries({ pending:['pending','dispatching'], accepted:['accepted','waiting','queued','submitted'],
    full:['full','limit'], stale:['stale','closed','removed'], unavailable:['unknown','unavailable'],
    rejected:['cancelled','deadline','failed','rejected','future-unrecognized-state'] })) {
    for (const state of states) assert.deepEqual(originalReceipt(fields,{ ...row, receipt:{state} }),{state:expected,effect:''},state);
  }
  assert.equal(originalReceipt(fields,{ ...row, sourceUtcMs:81 }).state, 'conflict');
  assert.equal(originalReceipt(fields,{ ...row, target:{ ...row.target, instance:'replacement' } }).state, 'conflict');
  const prefix = `${'a'.repeat(32)}/task/`;
  const original = { ...sample(1), resumeTask: prefix + '1' };
  const resume = { type:'dialogue.submit', command:'10', submission:original.submission, text:original.text, resumeTask:original.resumeTask };
  assert.equal(originalReceipt(resume,original).state,'accepted');
  assert.equal(originalReceipt(resume,{ ...original, resumeTask:prefix + '2' }).state,'conflict');
});

// 用原提交匹配已撤回但未送模的命令，同文的另一份消息不能代为结算草稿。
test('matched revocation settles its original intent independently of delivery', () => {
  const fields = { type:'dialogue.append', command:'9', text:'撤回记忆 archive/1', submission:'original',
    sourceUtcMs:80, instance:'first-host', session:'3', turn:'8' };
  const effect = {reference:'archive/1',revision:'2',changed:true};
  const row = { ...sample(1), submission:fields.submission, text:fields.text, sourceUtcMs:80, route:'append',
    target:{instance:fields.instance,session:fields.session,turn:fields.turn}, receipt:{state:'cancelled',memoryRevocation:effect} };
  assert.deepEqual(originalReceipt(fields,row),{state:'rejected',effect:'已撤回记忆读取权（权限修订 2）。本轮已停止，补充未带入'});
  assert.deepEqual(originalReceipt(fields,{...row,receipt:{state:'unknown',memoryRevocation:effect}}),
    {state:'unavailable',effect:'已撤回记忆读取权（权限修订 2）。投递结果待核对'});
  assert.deepEqual(originalReceipt(fields,{...row,submission:'other',message:'2'}),{state:'conflict',effect:''});
  assert.deepEqual(originalReceipt(fields,{...row,receipt:{state:'unknown',memoryRevocation:{}}}),{state:'unavailable',effect:''});
});

// 操作已知持久号随原窗口恢复，旧版草稿和无关命令号均可按原规则读取。
test('reloading only restores the observed storage identity of pending text', () => {
  fixture();
  const savedHistory = Object.getOwnPropertyDescriptor(globalThis,'history');
  Object.defineProperty(globalThis,'history',{configurable:true,value:{state:{},replaceState(state){this.state=state;}}});
  try {
    const command={type:'dialogue.submit',command:'8',text:'原稿',submission:'original'};
    rememberDialogue('新草稿',[command],'archive',new Map([['8','9007199254740993'],['9','4']]));
    assert.deepEqual(recoverDialogue(),{draft:'新草稿',commands:[command],conversation:'archive',stored:{8:'9007199254740993'}});
    delete history.state.dialogue.stored;
    assert.deepEqual(recoverDialogue().stored,{});
  } finally {
    if (savedHistory) Object.defineProperty(globalThis,'history',savedHistory); else delete globalThis.history;
  }
});

// 手动核对与恢复只读同一原号；断连及迟到的旧文档回复不能表示记录不存在。
test('receipt lookups share a read and preserve the distinction between missing and disconnected', () => {
  const { sent } = fixture();
  const view = useMessageHistory(), results = [];
  view.pulse(undefined);
  const reply = { version:'1', conversation:'logical', instance:'resident', watermark:'1' };
  view.receive({ ...reply, event:'messages.subscribed', request:sent.at(-1).request });
  view.receipt('desktop','test-1', r=>results.push(r));
  const original = sent.at(-1);
  view.receipt('desktop','test-1', r=>results.push(r));
  assert.equal(sent.at(-1),original);
  view.disconnect();
  view.receive({ ...reply,event:'messages.receipt',request:original.request,record:null });
  assert.deepEqual(results,[undefined,undefined]);
  view.pulse(undefined);
  view.receive({ ...reply,event:'messages.subscribed',request:sent.at(-1).request });
  view.receipt('desktop','test-1', r=>results.push(r));
  view.receive({ ...reply,event:'messages.receipt',request:sent.at(-1).request,record:null });
  assert.equal(results.at(-1),null);
});
