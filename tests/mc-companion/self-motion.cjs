const assert = require('node:assert/strict');
const { spawn } = require('node:child_process');
const { once, EventEmitter } = require('node:events');
const { randomUUID, randomBytes } = require('node:crypto');
const { createInterface } = require('node:readline');
const fs = require('node:fs');
const path = require('node:path');
const { observeWorld } = require('../../plugins/mc/bridge/world.cjs');
const { ownerInbox } = require('../../plugins/mc/bridge/chat.cjs');
const { openBridge } = require('../../plugins/mc/bridge/pipe.cjs');
const { partnerService } = require('../../plugins/mc/bridge/partner.cjs');
const { Position } = require('../../plugins/mc/tests/test-position.cjs');

// 让固定玩家向实际伙伴询问接地和下落，游戏替身只产生聊天、物理刻和最终私聊。
// 步骤：连接正式桥接、DLL 和固定模型 → 依次改变现场并注入原话 → 核对每轮技能和玩家实收。
async function run(exe, pkg, temp) {
  fs.mkdirSync(temp,{ recursive:true });
  const root = fs.mkdtempSync(path.join(temp,'motion-'));
  const settings = path.join(root,'user','plugins','mc.companion');
  fs.mkdirSync(settings,{ recursive:true });
  const channel = randomUUID(), key = randomBytes(32).toString('hex'), owner = randomUUID();
  fs.writeFileSync(path.join(settings,'settings.json'),JSON.stringify({ channel, bridgeKey:key }));
  const delivered = [], exits = [];
  const bot = Object.assign(new EventEmitter(), { _client:new EventEmitter(), player:{ uuid:randomUUID() },
    players:{ Alex:{ uuid:owner, username:'Alex' } }, entity:{ id:7, position:new Position(0,64,0) },
    game:{ dimension:'overworld' }, inventory:{ items:() => [] }, blockAt:() => null,
    whisper:(name,text) => delivered.push([name,text]) });
  const world = observeWorld(bot), inbox = ownerInbox(bot,world,owner,false,32,undefined,true);
  const partner = partnerService(bot,world,inbox,{},owner);
  const bridge = await openBridge(channel,world,inbox,key,{ partner, close:() => partner.close() });
  const scenes = [
    { question:'你踩到地面了吗？', ground:true, y:-0.08, answer:'刚才的物理刻显示我已接地。' },
    { question:'你还在往下落吗？', ground:false, y:-0.5, answer:'刚才我还在空中，速度朝下。' },
    { question:'你还在往下落吗？', ground:false, answer:'这次读数还不能确认是否在下落。' },
    { question:'你踩到地面了吗？', teleported:true, answer:'还没有新的运动读数。' },
  ];
  bot.on('partnerSkillExit',event => exits.push([event.order,event.skill,event.result.status]));
  let count = 0, ticking = false;
  const physics = setInterval(() => { bot.emit('time'); if (ticking) bot.emit('physicsTick'); },50);
  // 上一条玩家原话结算后才切换现场，避免下一轮物理刻覆盖正在读取的样本。
  function next() {
    if (count === scenes.length) { fs.writeFileSync(path.join(root,'stop'),''); return; }
    const scene = scenes[count++];
    ticking = !scene.teleported;
    Object.assign(bot.entity,{ onGround:scene.ground, velocity:{y:scene.y} });
    bot.emit(ticking ? 'physicsTick' : 'forcedMove');
    bot._client.emit('playerChat',{ sender:owner, plainMessage:scene.question, verified:true });
  }
  try {
    const child = spawn(exe,[pkg,root,'--vitals-probe'],{ stdio:['ignore','pipe','inherit'], windowsHide:true });
    const lines = createInterface({input:child.stdout});
    lines.on('line',line => {
      if ((!count && line === 'DFY_LISTENING') || (count && line === 'DFY_EVENT_SETTLED ' + (count+1))) next();
    });
    const timer = setTimeout(() => child.kill(),15000);
    try {
      assert.equal((await once(child,'close'))[0],0,'host failed: ' + root);
      assert.deepEqual(delivered,scenes.map(scene => ['Alex',scene.answer]));
      assert.deepEqual(exits,scenes.flatMap((_,i) => [[i+2,'observe','done'],[i+2,'reply','done']]));
    } finally { clearTimeout(timer); lines.close(); }
  } finally { clearInterval(physics); await bridge.close(); }
}

run(...process.argv.slice(2)).catch(error => { console.error(error); process.exitCode = 1; });
