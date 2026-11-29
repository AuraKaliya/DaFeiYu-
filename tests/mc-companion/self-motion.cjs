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
const { mealTransport } = require('./meal-transport.cjs');
const { conditionScenes } = require('./conditions-scenes.cjs');
const { gameModeTransport } = require('./game-mode-scenes.cjs');
const { restScenes } = require('./rest-scenes.cjs');

// 让固定玩家向实际伙伴询问接地和下落，游戏替身只产生聊天、物理刻和最终私聊。
// 步骤：连接正式桥接、DLL 和固定模型 → 依次改变现场并注入原话 → 核对每轮技能和玩家实收。
async function run(exe, pkg, temp, variant) {
  fs.mkdirSync(temp,{ recursive:true });
  const root = fs.mkdtempSync(path.join(temp,'motion-'));
  const settings = path.join(root,'user','plugins','mc.companion');
  fs.mkdirSync(settings,{ recursive:true });
  const channel = randomUUID(), key = randomBytes(32).toString('hex'), owner = randomUUID();
  fs.writeFileSync(path.join(settings,'settings.json'),JSON.stringify({ channel, bridgeKey:key }));
  const delivered = [], exits = [];
  const air = { name:'air', shapes:[] }, stone = {name:'stone',shapes:[[0,0,0,1,1,1]]};
  const slab = {name:'oak_slab',shapes:[[0,0,0,1,0.5,1]]};
  let terrain = () => air;
  const bot = Object.assign(new EventEmitter(), { _client:new EventEmitter(), player:{ uuid:randomUUID() },
    players:{ Alex:{ uuid:owner, username:'Alex' } }, entity:{ id:7, position:new Position(0,64,0) },
    game:{ dimension:'overworld' }, registry:{effects:[{id:0,name:'Speed'},{id:1,name:'Slowness'}]},
    physics:{playerHalfWidth:0.3}, inventory:{ items:() => [] }, blockAt:p => terrain(p),
    whisper:(name,text) => delivered.push([name,text]) });
  const world = observeWorld(bot), inbox = ownerInbox(bot,world,owner,false,32,undefined,true);
  const partner = partnerService(bot,world,inbox,{},owner);
  const bridge = await openBridge(channel,world,inbox,key,{ partner, close:() => partner.close() });
  const meal = variant === 'meal' && mealTransport(bot);
  const gameMode = variant === 'game-mode' && gameModeTransport(bot,world);
  const scenes = meal ? meal.scenes : gameMode ? gameMode.scenes : variant === 'rest' ? restScenes(bot) : variant === 'conditions' ? conditionScenes : [
    { question:'你踩到地面了吗？', ground:true, y:-0.08, answer:'刚才的物理刻显示我已接地。' },
    { question:'你还在往下落吗？', ground:false, y:-0.5, answer:'刚才我还在空中，速度朝下。' },
    { question:'你还在往下落吗？', ground:false, answer:'这次读数还不能确认是否在下落。' },
    { question:'你踩到地面了吗？', teleported:true, answer:'还没有新的运动读数。' },
    { question:'你现在踩着什么方块？', ground:true, feet:[0.5,64,0.5], terrain:p => p.y === 63 ? stone : air, answer:'我脚底接触的是石头。' },
    { question:'你脚下是半砖吗？', ground:true, feet:[0.5,63.5,0.5], terrain:p => p.y === 63 ? slab : air, answer:'脚底贴着橡木台阶的半高碰撞面。' },
    { question:'你现在踩着什么方块？', ground:true, feet:[0,64,0.5], terrain:p => p.y === 63 ? p.x < 0 ? stone : {...slab,shapes:[[0,0.5,0,1,1,1]]} : air,
      answer:'我的脚跨在两块方块的接触面上。' },
    { question:'你现在踩着什么方块？', ground:true, feet:[0,64,0.5], terrain:p => p.x < 0 ? null : p.y === 63 ? stone : air,
      answer:'脚边只读到石头，另一侧地形还不清楚。' },
    { question:'缓慢效果还在吗？', answer:'这次还没有读到我的缓慢效果记录。' },
    { question:'你为什么走得慢？', effect:['entityEffect',{id:1,amplifier:1,duration:600}], answer:'读到了缓慢二级，它可能影响我的移动速度。' },
    { question:'缓慢效果还在吗？', effect:['entityEffect',{id:1,amplifier:1,duration:0}], answer:'按标称时长估算已经到期，还没收到移除记录。' },
    { question:'缓慢效果还在吗？', effect:['entityEffectEnd',{id:1}], answer:'我收到了缓慢效果的移除记录。' },
  ];
  bot.on('partnerSkillExit',event => exits.push([event.order,event.skill,event.result.status]));
  let count = 0, settled = 0, ticking = false;
  const physics = setInterval(() => {
    bot.emit('time');
    if (ticking) bot.emit('physicsTick');
    if (count && settled === count+1 && delivered.length === count) { settled = 0; next(); }
  },50);
  // 上一条玩家原话结算后才切换现场，避免下一轮物理刻覆盖正在读取的样本。
  function next() {
    if (count === scenes.length) { fs.writeFileSync(path.join(root,'stop'),''); return; }
    const scene = scenes[count++];
    if (meal) meal.prepare(scene);
    if (gameMode) gameMode.prepare(scene);
    if (scene.dimension) bot.game.dimension = scene.dimension;
    // 旧桥接的普通观察没有环境字段，此轮复用同一个原生协议工作以核对玩家实际收到的降级答复。
    if (variant === 'conditions' && scene.legacy) {
      world.conditions = () => undefined;
      world.gameMode = () => undefined;
    }
    for (const [packet,data] of scene.packets ?? []) bot._client.emit(packet,data);
    ticking = !scene.teleported;
    terrain = scene.terrain ?? (() => air);
    if (scene.feet) bot.entity.position.set(...scene.feet);
    if (scene.effect) bot.emit(scene.effect[0],bot.entity,scene.effect[1]);
    Object.assign(bot.entity,{ onGround:scene.ground, velocity:{y:scene.y} });
    bot.emit(ticking ? 'physicsTick' : 'forcedMove');
    bot._client.emit('playerChat',{ sender:owner, plainMessage:scene.question, verified:true });
  }
  try {
    const child = spawn(exe,[pkg,root,'--vitals-probe'],{ stdio:['ignore','pipe','inherit'], windowsHide:true });
    const lines = createInterface({input:child.stdout});
    lines.on('line',line => {
      if (!count && line === 'DFY_LISTENING') next();
      if (line.startsWith('DFY_EVENT_SETTLED ')) settled = Number(line.split(' ')[1]);
    });
    const timer = setTimeout(() => child.kill(),15000);
    try {
      assert.equal((await once(child,'close'))[0],0,'host failed: ' + root);
      assert.deepEqual(delivered,scenes.map(scene => ['Alex',scene.answer]));
      assert.deepEqual(exits,scenes.flatMap((scene,i) => [[i+2,scene.skill ?? (meal ? 'eat_bread' : 'observe'),scene.status ?? 'done'],[i+2,'reply','done']]));
      if (meal) meal.check(root);
      if (gameMode) gameMode.check(root);
    } finally { clearTimeout(timer); lines.close(); }
  } finally { clearInterval(physics); await bridge.close(); }
}

run(...process.argv.slice(2)).catch(error => { console.error(error); process.exitCode = 1; });
