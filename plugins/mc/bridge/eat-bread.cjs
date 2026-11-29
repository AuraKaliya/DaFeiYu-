const { slotRange } = require('./inventory-capacity.cjs');

// 识别配对玩家明确交给伙伴的单份面包委托，保留整句匹配以隔离转交、询问和否定。
function oneBreadOrder(text) {
  if (typeof text !== 'string') return false;
  const line = text.trim().replace(/\s+/g,'').replace(/[。！!]$/u,'').replace(/^(?:你饿了|补点饥饿)[，,]/u,'')
    .replace(/^(?:请|麻烦)?(?:你)?(?:自己)?(?:现在|先)?/u,'').replace(/吧$/u,'');
  return /^(?:吃(?:掉|下)?(?:手里(?:的)?|手上(?:的)?|主手(?:的)?)?(?:这|那)?(?:一|1)?(?:块|个|份)?(?:普通)?面包|把(?:手里(?:的)?|手上(?:的)?|主手(?:的)?)?(?:这|那)?(?:一|1)?(?:块|个|份)?(?:普通)?面包吃(?:了|掉|下)?)$/u.test(line);
}

// 将实际前置不足、已提交但实效不足分别留在原工作回执。
function breadError(code,message) { return Object.assign(new Error(message),{code}); }

// 在已取得身体控制权的原工作上提交一次主手使用，独立收集服务端完成、库存及饥饿证据。
// 步骤：复核原话、主手和饥饿 → 先认领原消息再提交 → 等待游戏包或撤销输入 → 保留已收到的部分实效。
async function eatBread(bot, world, inbox, job, args, waitMs = 3000) {
  const r = job.receipt, body = bot.entity, signal = job.abort.signal;
  const meal = r.result.meal = {sourceMessage:r.order,attempted:false,state:'not_attempted',useFinished:false,
    releaseRequested:false,before:null,handAfter:null,stockAfter:null,foodAfter:null};
  if (Object.keys(args).length !== 1 || args.sourceMessage !== r.order || !oneBreadOrder(inbox.get(r.generation,r.order)?.text))
    throw breadError('bread_order_required','需要本轮玩家让伙伴自己吃一个面包的明确原话');
  const existing = inbox.itemWork(r.generation,r.order);
  if (existing) { meal.original = existing; throw breadError('bread_already_attempted','这条原话已提交进食，请查看原工作'); }
  if (signal.aborted) throw breadError('bread_interrupted','此进食委托已撤销');
  const readMode = () => world.gameMode(r.generation);
  const startMode = meal.startMode = readMode();
  if (startMode.value === 'unknown') throw breadError('bread_mode_unknown','尚未确认本角色在当前地图的游戏模式');
  if (startMode.value !== 'survival') throw breadError('bread_requires_survival','普通面包进食需要生存模式');
  const sample = world.vitals(job.id,r.generation), food = sample.health;
  if (!body || bot.isAlive !== true || food.state !== 'sampled' ||
      food.food !== bot.food || bot.currentWindow || bot.usingHeldItem)
    throw breadError('bread_body_unavailable','当前身体、物品使用或饥饿读数不可用于进食');
  if (food.food >= 20) throw breadError('bread_not_hungry','当前饥饿值已满');
  const inv = bot.inventory, type = bot.registry?.itemsByName?.bread, slot = inv?.hotbarStart+bot.quickBarSlot;
  // 复用普通栈的元数据规则。自定义物品或不完整背包不能为此次消费作证。
  const count = (start,end) => {
    const reading = slotRange(inv?.slots,start,end,'bread',type?.stackSize);
    return reading.status === 'sampled' ? reading.stored : null;
  };
  const hand = count(slot,slot+1), stock = count(inv?.inventoryStart,inv?.inventoryEnd);
  if (!Number.isInteger(bot.quickBarSlot) || bot.quickBarSlot < 0 || bot.quickBarSlot > 8 || !hand || stock === null ||
      !type || bot.heldItem?.type !== type.id || bot.heldItem !== inv.slots[slot])
    throw breadError('bread_not_held','主手需持有普通面包，且主背包和快捷栏可读');
  meal.before = {actor:sample.actor,entityId:sample.entityId,dimension:sample.dimension,slot,hand,stock,food:food.food,
    foodSampledAtMs:food.sampledAtMs,readAtMs:sample.readAtMs};
  const sameBody = () => bot.entity === body && bot.isAlive === true && world.read()?.generation === r.generation;
  const sameHand = () => sameBody() && !bot.currentWindow && inv.hotbarStart+bot.quickBarSlot === slot;
  let wake, timer, releasing = false;
  const waiting = new Promise(resolve => { wake = resolve; });
  const expectedFood = Math.min(20,food.food+5);
  const verified = () => !meal.conflict && meal.useFinished && meal.handAfter === hand-1 && meal.stockAfter === stock-1 && meal.foodAfter === expectedFood;
  // 保留最早一次不相容的变化，后续恰好回到期望数字也不能消除归因冲突。
  function conflict(source) {
    meal.conflict ??= {source,sampledAtMs:Math.floor(performance.now())};
  }
  const heldChanged = () => {
    if (!sameHand() || (bot.heldItem && (bot.heldItem.type !== type.id || count(slot,slot+1) === null))) conflict('held_item_changed');
  };
  const bodyChanged = () => { conflict('body_changed'); wake(); };
  // 旁槽只检查是否干扰库存总量，原槽或全量同步才为主手扣量提供证据。
  function sampleInventory(changedSlot) {
    if (!sameHand() || (changedSlot !== undefined &&
        (!Number.isInteger(changedSlot) || changedSlot < inv.inventoryStart || changedSlot >= inv.inventoryEnd))) return;
    const nextHand = inv.slots[slot] && inv.slots[slot].type !== type.id ? null : count(slot,slot+1);
    const nextStock = count(inv.inventoryStart,inv.inventoryEnd);
    if (nextStock === null || nextHand === null || nextStock-nextHand !== stock-hand) conflict('inventory_changed');
    if (changedSlot !== undefined && changedSlot !== slot) return;
    if (![hand,hand-1].includes(nextHand) || ![stock,stock-1].includes(nextStock) ||
        (meal.handAfter === hand-1 && nextHand !== hand-1) || (meal.stockAfter === stock-1 && nextStock !== stock-1)) conflict('inventory_changed');
    meal.handAfter = nextHand;
    meal.stockAfter = nextStock;
    meal.inventoryAtMs = Math.floor(performance.now());
    if (verified()) wake();
  }
  const inventoryUpdate = packet => { if (packet.windowId === 0) sampleInventory(packet.slot); };
  // 1.21.4 的直接玩家背包包以 0～8 表示快捷栏、9～35 表示主背包。
  const playerInventory = ({slotId}) => {
    if (Number.isInteger(slotId) && slotId >= 0 && slotId < 36) sampleInventory(slotId < 9 ? inv.hotbarStart+slotId : slotId);
  };
  // 饥饿和完成使用有各自的游戏包，不能互相代替。
  function healthUpdate(packet) {
    if (!sameHand() || !Number.isInteger(packet.food) || packet.food < 0 || packet.food > 20) return;
    if (![food.food,expectedFood].includes(packet.food) || (meal.foodAfter === expectedFood && packet.food !== expectedFood)) conflict('update_health');
    meal.foodAfter = packet.food;
    meal.foodAtMs = Math.floor(performance.now());
    if (verified()) wake();
  }
  // 完成使用通知必须属于同一个身体，旁人的相同状态码不计入本工作。
  function useStatus(packet) {
    if (sameHand() && packet.entityId === body.id && packet.entityStatus === 9) {
      meal.useFinished = true;
      meal.useFinishedAtMs = Math.floor(performance.now());
    }
    if (verified()) wake();
  }
  // 只撤销本工作的本人输入；短暂接收撤销在途的包，保存已发生的实效。
  function release() {
    if (!meal.releaseRequested && !meal.useFinished && meal.attempted && sameHand() && (!bot.heldItem || bot.heldItem.type === type.id)) {
      meal.releaseRequested = true;
      try { bot.deactivateItem(); } catch { /* 传输不明时沿原工作保留未知。 */ }
    }
  }
  // 第一次停止才开启收尾窗口，连续模式包或稍后撤销不能延长原工作的退出期限。
  const abort = () => {
    if (releasing) return;
    releasing = true;
    release(); clearTimeout(timer); timer = setTimeout(wake,Math.min(waitMs,250));
  };
  // 即使随后又切回生存，原消费也只保留在途证据。旧回执可按同一“身体变化”解释归因冲突。
  function checkMode() {
    const current = meal.endMode = readMode();
    if (current.value !== 'survival' || current.revision !== startMode.revision) { conflict('body_changed'); return false; }
    return true;
  }
  const modePacket = ({reason}) => { if ((reason === 3 || reason === 'change_game_mode') && !checkMode()) abort(); };
  const packets = [['set_slot',inventoryUpdate],['window_items',inventoryUpdate],['set_player_inventory',playerInventory],
    ['update_health',healthUpdate],['entity_status',useStatus],['game_state_change',modePacket]];
  for (const [event,listener] of packets) bot._client.on(event,listener);
  const bindings = [['heldItemChanged',heldChanged],['death',bodyChanged],['respawn',bodyChanged],['end',bodyChanged],['windowOpen',bodyChanged]];
  for (const [event,listener] of bindings) bot.on(event,listener);
  signal.addEventListener('abort',abort,{once:true});
  try {
    const claim = inbox.itemWork(r.generation,r.order,{controller:r.controller,work:job.id});
    if (claim.controller !== r.controller || claim.work !== job.id) {
      meal.original = claim; throw breadError('bread_already_attempted','原消费已被另一工作认领');
    }
    meal.attempted = true;
    meal.state = 'waiting';
    meal.submittedAtMs = Math.floor(performance.now());
    timer = setTimeout(wake,waitMs);
    try { bot.activateItem(); } catch { wake(); }
    await waiting;
  } finally {
    clearTimeout(timer);
    signal.removeEventListener('abort',abort);
    for (const [event,listener] of packets) bot._client.removeListener(event,listener);
    for (const [event,listener] of bindings) bot.removeListener(event,listener);
    release();
    if (meal.attempted) {
      checkMode();
      meal.state = verified() ? 'verified' :
        meal.conflict || meal.useFinished || meal.inventoryAtMs !== undefined || meal.foodAfter !== null ? 'partial' : 'unconfirmed';
    }
  }
  if (signal.aborted) throw breadError('bread_interrupted','进食已中断，保留本工作实际读到的结果');
  if (meal.state !== 'verified') throw breadError('bread_unconfirmed','进食已提交，但完成、原槽库存和饥饿证据尚未同时确认');
}

module.exports = { eatBread, oneBreadOrder };
