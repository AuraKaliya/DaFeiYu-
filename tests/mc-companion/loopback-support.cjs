const assert = require('node:assert/strict');
const { spawn } = require('node:child_process');
const { randomUUID, randomBytes } = require('node:crypto');
const { once } = require('node:events');
const fs = require('node:fs');
const path = require('node:path');
const { createInterface } = require('node:readline');
const { createMCServer } = require('flying-squid');
const { Vec3 } = require('vec3');
const { launch } = require('../../plugins/mc/bridge/start.cjs');
const { connect, until } = require('./players.cjs');
const { checkEffects } = require('./loopback-effects.cjs');
const { checkMeal } = require('./loopback-meal.cjs');
const { checkConditions } = require('./loopback-conditions.cjs');

// 回环服默认只广播系统聊天。本夹具用收到的真实玩家包和连接 UUID 转送原话，并向发言目标转交实际私聊。
function pairChat(guest, companion) {
  let index = 0;
  guest._client.on('chat_message',data => companion._client.write('player_chat',{
    senderUuid:guest.uuid, index:index++, plainMessage:data.message, timestamp:BigInt(Date.now()), salt:0n, previousMessages:[],
    filterType:0, type:{chatType:0}, networkName:{type:'string',value:guest.username},
  }));
  companion._client.on('chat_command',({command}) => {
    const prefix = 'tell ' + guest.username + ' ';
    if (command.startsWith(prefix)) guest.system(command.slice(prefix.length));
  });
}

// 在内存回环世界测试实体落地，游戏客户端、角色桥接、DLL 与固定模型均走正式入口。
// 步骤：启动独立双角色并配对 → 服务端布置碰撞面 → 玩家逐轮询问 → 核对实收与业务回执后关闭。
async function run(exe, pkg, temp, scenario = '', alternateBridge) {
  assert.ok(exe && pkg && temp && fs.existsSync(exe) && fs.existsSync(pkg),'需要已构建的固定模型宿主、MC 插件目录和独立证据目录');
  fs.mkdirSync(temp,{recursive:true});
  const root = fs.mkdtempSync(path.join(temp,'run-'));
  console.log('证据目录',root);
  const server = createMCServer({...require('flying-squid/config/default-settings.json'), host:'127.0.0.1', port:0,
    'online-mode':false, gameMode:0, logging:false, 'view-distance':2, worldFolder:path.join(root,'world'),
    generation:{name:'superflat',options:{seed:4417}} });
  // Flying Squid 默认给其他连接发送名单；把已登记的真实名单也送给刚进入的连接。
  server.on('newPlayer',player => player.once('spawned',() => player._client.write('player_info',{
    action:{add_player:true},data:server.players.map(p => ({uuid:p.uuid,player:{name:p.username,properties:p.profileProperties}})),
  })));
  let guest, session, host, hostExit, lines;
  try {
    await server.waitForReady(15000);
    assert.equal(server._server.socketServer.address().address,'127.0.0.1');
    const Block = require('prismarine-block')('1.21.4');
    const cells = ['stone','cobblestone','oak_slab'].map((name,x) => ({x,y:89,z:0,name,stateId:name === 'oak_slab'
      ? Block.fromProperties(name,{type:'bottom',waterlogged:false},0).stateId : server.registry.blocksByName[name].defaultState}));
    for (const cell of cells) await server.setBlock(server.overworld,new Vec3(cell.x,cell.y,cell.z),cell.stateId);
    // 把出生点放在场地内；两位玩家首次见面的实际位置也由此确定。
    server.getSpawnPoint = async () => new Vec3(0.5,90,0.5);
    guest = await connect('DfyGuestCheck',server.listeningPort);
    const config = {channel:randomUUID(),bridgeKey:randomBytes(32).toString('hex'),mode:'partner',auth:'offline',
      host:'127.0.0.1',port:server.listeningPort,username:'DfyCompanion',owner:guest.player.uuid};
    const settings = path.join(root,'user','plugins','mc.companion');
    fs.mkdirSync(settings,{recursive:true});
    fs.writeFileSync(path.join(settings,'settings.json'),JSON.stringify({channel:config.channel,bridgeKey:config.bridgeKey}));
    const bridgeFile = path.join(root,'bridge.json');
    fs.writeFileSync(bridgeFile,JSON.stringify(config));
    const dllPlacement = scenario.startsWith('placement-dll-');
    const dllMode = scenario.startsWith('game-mode-dll-');
    const dllRest = scenario === 'rest' || scenario === 'rest-old-bridge';
    const crossLife = scenario.startsWith('cross-life');
    const start = (dllPlacement || dllMode || dllRest || crossLife) && alternateBridge ? require(path.resolve(alternateBridge,'start.cjs')).launch : launch;
    session = await start(bridgeFile);
    const bot = session.bot, replies = [], receipts = [], effectReceipts = [], mealReceipts = [], conditionsReceipts = [];
    guest.on('messagestr',text => replies.push(text));
    bot.on('partnerSkillExit',e => {
      if (e.arguments?.mode === 'support') receipts.push(e.result.vitals?.support);
      if (e.arguments?.mode === 'effects') effectReceipts.push(e.result.vitals?.effects);
      if (e.skill === 'eat_bread') mealReceipts.push(e);
      if (e.arguments?.mode === 'world_conditions') conditionsReceipts.push(e);
    });
    const companion = await until(() => bot.entity && bot.players.DfyGuestCheck &&
      server.players.find(p => p.username === 'DfyCompanion'),'双角色进入同一地图',30000);
    pairChat(server.players.find(p => p.uuid === guest.player.uuid),companion);
    if (scenario === 'rest-baseline') {
      await require('./loopback-rest.cjs').checkRestBaseline(server,bot,guest,config,root);
      return;
    }
    if (scenario === 'game-mode') {
      await require('./loopback-game-mode.cjs').checkGameMode(server,companion,bot,guest,config,root);
      return;
    }
    if (scenario === 'placement') {
      await require('./loopback-placement.cjs').checkPlacement(server,companion,bot,guest,config,root);
      return;
    }
    host = spawn(exe,[pkg,root,dllPlacement ? '--placement-policy-probe' : crossLife ? '--cross-life-probe':'--vitals-probe'],{stdio:['ignore','pipe','inherit'],windowsHide:true});
    hostExit = once(host,'close');
    lines = createInterface({input:host.stdout});
    let listening = false, settled = 0;
    lines.on('line',line => {
      if (line === 'DFY_LISTENING') listening = true;
      if (line.startsWith('DFY_EVENT_SETTLED ')) settled = Number(line.split(' ')[1]);
    });
    await until(() => listening && settled === 1,'固定模型宿主完成玩家入场');
    // 每条原话从同一真实来宾发出，只以该轮结算且来宾实收指定答复为准。
    async function ask(question,answer) {
      const order = settled+1, firstReply = replies.length;
      guest.chat(question);
      await until(() => settled === order && replies.slice(firstReply).includes(answer),'玩家实收游戏答复：'+answer);
      return {order,question,answer};
    }
    // 等待正式宿主自行结算并关闭，混合版本与普通验收采用相同的退出条件。
    async function stopHost() {
      fs.writeFileSync(path.join(root,'stop'),'');
      await until(() => host.exitCode !== null,'固定模型宿主关闭');
      assert.equal(host.exitCode,0);
    }
    if (dllPlacement) {
      await require('./loopback-placement.cjs').checkPlacementDll(server,companion,bot,guest,ask,root,pkg,scenario,alternateBridge);
      await stopHost();
      return;
    }
    if (dllMode) {
      await require('./loopback-game-mode.cjs').checkGameModeDll(server,companion,bot,ask,root,pkg,scenario,alternateBridge);
      await stopHost();
      return;
    }
    if (dllRest) {
      await require('./loopback-rest.cjs').checkRestDll(server,companion,bot,guest,ask,root,Boolean(alternateBridge));
      await stopHost();
      return;
    }
    if (crossLife) {
      await require('./loopback-life-cross.cjs').checkLifeCross(server,companion,bot,guest,ask,root,scenario,config);
      await stopHost();
      return;
    }
    const cases = [
      {x:0.5,y:90,question:'你现在踩着什么方块？',answer:'我脚底接触的是石头。',blocks:['stone']},
      {x:2.5,y:89.5,question:'你脚下是半砖吗？',answer:'脚底贴着橡木台阶的半高碰撞面。',blocks:['oak_slab']},
      {x:1,y:90,question:'你现在踩着什么方块？',answer:'我的脚跨在两块方块的接触面上。',blocks:['cobblestone','stone']},
    ];
    for (const [i,scene] of cases.entries()) {
      const correction = once(bot,'forcedMove',{signal:AbortSignal.timeout(5000)});
      companion.sendSelfPosition(new Vec3(scene.x,93,0.5));
      await correction;
      await until(() => bot.entity.onGround && Math.abs(bot.entity.position.y-scene.y) < 1e-6 &&
        Math.abs(bot.entity.position.x-scene.x) < 1e-6,'真实客户端在目标表面落地');
      assert.equal((await ask(scene.question,scene.answer)).order,i+2);
      assert.deepEqual(receipts[i].contacts.map(c => c.block).sort(),scene.blocks);
      assert.equal(receipts[i].state,i === 2 ? 'candidates' : 'contact');
      assert.equal(receipts[i].unknownCells,0);
    }
    fs.writeFileSync(path.join(root,'support.json'),JSON.stringify({server:require('flying-squid/package.json').version,
      client:require('mineflayer/package.json').version,version:bot.version,node:process.version,cells,cases,receipts,replies},null,2));
    const questions = [];
    const effects = await checkEffects(server,companion,server.players.find(p => p.uuid === guest.player.uuid),bot,async (question,answer) => {
      questions.push(await ask(question,answer));
      return effectReceipts.at(-1);
    });
    fs.writeFileSync(path.join(root,'effects.json'),JSON.stringify({version:bot.version,questions,effects,replies},null,2));
    const meal = await checkMeal(server,companion,bot,config,async (question,answer) => {
      const turn = await ask(question,answer);
      const receipt = mealReceipts.find(e => e.order === turn.order);
      assert.ok(receipt);
      return {...turn,work:receipt.work,generation:receipt.generation,controller:receipt.controller,status:receipt.result.status,meal:receipt.result.meal};
    });
    fs.writeFileSync(path.join(root,'meal.json'),JSON.stringify({version:bot.version,meal},null,2));
    const conditions = await checkConditions(server,companion,bot,async (question,answer) => {
      const turn = await ask(question,answer);
      const e = conditionsReceipts.find(e => e.order === turn.order);
      assert.ok(e?.result.environment);
      return {...turn,work:e.work,environment:e.result.environment};
    });
    fs.writeFileSync(path.join(root,'conditions.json'),JSON.stringify({version:bot.version,conditions},null,2));
    await stopHost();
  } finally {
    if (host && host.exitCode === null) host.kill();
    if (hostExit) await hostExit;
    lines?.close();
    if (session) { session.stop(); await session.done; }
    if (guest) { const ended = once(guest,'end'); guest.quit(); await ended; }
    await until(() => server.players.length === 0,'回环服释放玩家连接',5000);
    await server.destroy();
  }
}

// 回环服内部保留名单定时器；连接和服务均关闭后，以本次验收结果结束独立夹具。
run(...process.argv.slice(2)).then(() => process.exit(0),error => { console.error(error); process.exit(1); });
