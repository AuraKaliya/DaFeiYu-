const net = require('node:net');
const { once } = require('node:events');
const { timingSafeEqual } = require('node:crypto');

// 从本机通道短名构造固定命名空间，禁止传入路径。
function pipeName(channel) {
  if (typeof channel !== 'string' || !/^[a-zA-Z0-9-]{1,48}$/.test(channel)) throw new Error('invalid MC channel');
  return '\\\\.\\pipe\\DaFeiYu.MC.' + channel;
}

// 处理一份有界状态查询，编号只用于关联，不承担授权含义。
function readReply(request, world, inbox, key, actions) {
  if (!request || request.version !== 1 || typeof request.id !== 'string' ||
    !/^[0-9a-zA-Z.-]{1,96}$/.test(request.id)) throw new Error('invalid MC request');
  if (request.method === 'state.read' && Object.keys(request).length === 3)
    return { version: 1, id: request.id, state: world.read() };
  if (!key || typeof request.key !== 'string' || !/^[a-f0-9]{64}$/.test(request.key) ||
    !timingSafeEqual(Buffer.from(request.key), Buffer.from(key))) throw new Error('invalid MC pairing');
  const controller = typeof request.controller === 'string' && /^[a-f0-9]{32}$/.test(request.controller);
  const withAir = Object.hasOwn(request,'airAfter');
  const listening = request.method === 'partner.listen' && Object.keys(request).length === 7+Number(withAir) && controller &&
    (!withAir || (Number.isSafeInteger(request.airAfter) && request.airAfter >= 0));
  if ((listening || (request.method === 'chat.read' && Object.keys(request).length === 6)) && inbox &&
    typeof request.generation === 'string' && Number.isSafeInteger(request.after) && request.after >= 0) {
    const batch = inbox.read(request.generation, request.after);
    const control = actions?.controlReceipt?.(request.generation);
    const sceneRevision = batch && actions?.partner?.scene?.(request.generation);
    let execution = actions?.execution?.() ?? { mode: actions?.partner ? 'partner' : 'none',
      state: actions ? 'ready' : 'unavailable' };
    if (listening && batch && execution.mode === 'partner' && execution.state === 'ready' &&
        !actions?.partner?.claim(request.controller)) execution = { mode: 'partner', state: 'busy' };
    const airNotice = listening && batch && withAir && execution.mode === 'partner' && execution.state === 'ready' &&
      world.airNotice?.(request.generation,request.airAfter);
    return { version: 1, id: request.id, inbox: batch && { ...batch, execution, ...(control && { control }),
      ...(sceneRevision != null && { sceneRevision }), ...(airNotice && { airNotice }) } };
  }
  // 伙伴的全局接管必须表明范围，旧宿主的无范围停止不能释放角色。
  const takeover = Object.keys(request).length === 6 && request.scope === 'role';
  if (request.method === 'control.stop' && actions && takeover && typeof request.generation === 'string')
    return { version: 1, id: request.id, control: actions.releaseControl(request.generation) };
  if (request.method === 'control.detach' && actions?.partner && Object.keys(request).length === 6 && controller &&
      typeof request.generation === 'string')
    return { version: 1, id: request.id, control: { generation: request.generation, controller: request.controller,
      order: 0, phase: actions.partner.detach(request.controller) } };
  if (actions?.partner) {
    if (request.method === 'placement.policy' && Object.keys(request).length === 4)
      return {version:1,id:request.id,policy:'survival_material_v1'};
    if (request.method === 'meal.policy' && Object.keys(request).length === 4)
      return {version:1,id:request.id,policy:'survival_meal_v1'};
    const guarded = request.skill === 'guarded_collect' && Array.isArray(request.arguments?.collectionGuards) &&
      request.arguments.collectionGuards.length > 0 && request.arguments.collectionGuards.length <= 128;
    const linked = request.skill === 'give_withdrawn_item' && typeof request.arguments?.withdrawalWork === 'string' &&
      request.arguments.withdrawalWork.length > 0 && request.arguments.withdrawalWork.length <= 128;
    const resume = request.skill === 'resume_pickup_drop' && typeof request.arguments?.resumeWork === 'string' &&
      request.arguments.resumeWork.length > 0 && request.arguments.resumeWork.length <= 128;
    const skill = guarded ? 'collect' : linked ? 'give_item' : resume ? 'pickup_drop' :
      request.skill === 'survival_place' ? 'place' : request.skill === 'survival_fill_target' ? 'fill_target' :
      request.skill === 'survival_eat_bread' ? 'eat_bread' : request.skill;
    if (!['partner.begin', 'partner.read', 'partner.stop', 'partner.receipt'].includes(request.method) ||
      !['observe', 'move', 'route', 'follow', 'collect', 'pickup_drop', 'give_item', 'store_item', 'withdraw_item', 'eat_bread', 'place', 'fill_target', 'craft', 'reply'].includes(skill)) throw new Error('不是伙伴会话的能力');
    const receipt = actions.partner.call(request.method, request.id, request.context, skill, request.arguments);
    // 旧 DLL 的多格回执限六层。沿用整组模式来源，每格仅附扣量和当时修订，原工作仍保留完整证据。
    if (request.skill === 'fill_target' && Array.isArray(receipt.result.cells)) {
      const cells = receipt.result.cells.map(cell => !cell.material?.mode?.latest ? cell : {...cell,material:{
        before:cell.material.before,after:cell.material.after,revision:cell.material.mode.latest.revision ?? null}});
      return {version:1,id:request.id,action:{...receipt,result:{...receipt.result,cells}}};
    }
    return { version: 1, id: request.id, action: receipt };
  }
  return null;
}

// 在本机管道上接受一次一份的只读请求，关闭时使全部连接及原世界失效。
// 步骤：限制请求长度与等待 → 校验协议并返回快照 → 关闭入口并等待连接释放。
async function openPipe(channel, replyFor, dispose) {
  const sockets = new Set();
  const server = net.createServer(socket => {
    sockets.add(socket);
    socket.on('error', () => {});
    socket.once('close', () => sockets.delete(socket));
    socket.setTimeout(3000, () => socket.destroy());
    let message = Buffer.alloc(0);
    let replied = false;
    // 按字节累积一行并拒绝同连接上的额外请求。
    socket.on('data', chunk => {
      if (replied || message.length + chunk.length > 128 * 1024) return socket.destroy();
      message = Buffer.concat([message, chunk]);
      const newline = message.indexOf(10);
      if (newline === -1) return;
      if (newline !== message.length - 1) return socket.destroy();
      replied = true;
      try {
        const reply = replyFor(JSON.parse(new TextDecoder('utf-8', { fatal: true }).decode(message.subarray(0, newline))));
        if (!reply) throw new Error('invalid MC method');
        socket.end(JSON.stringify(reply) + '\n');
      } catch {
        socket.destroy();
      }
    });
  });
  server.maxConnections = 8;
  try {
    server.listen(pipeName(channel));
    await once(server, 'listening');
  } catch (error) {
    await dispose();
    throw error;
  }
  return {
    // 立即撤销观察绑定并等待管道停止监听，允许同一调用者重复关闭。
    async close() {
      const stopping = dispose();
      if (!server.listening) { await stopping; return; }
      const closed = once(server, 'close');
      server.close();
      for (const socket of sockets) socket.destroy();
      await Promise.all([closed, stopping]);
    },
  };
}

// 将经过配对核验的正式读写协议绑定到本机连接，退出时归还角色和现场。
function openBridge(channel, world, inbox = null, key = null, actions = null) {
  return openPipe(channel, request => readReply(request,world,inbox,key,actions), () => {
    const stopped = actions?.close();
    inbox?.close();
    world.close();
    return stopped;
  });
}

module.exports = {openBridge,openPipe,readReply,pipeName};
