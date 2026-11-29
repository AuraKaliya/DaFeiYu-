const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const { randomUUID, randomBytes } = require('node:crypto');
const { spawn } = require('node:child_process');
const { once } = require('node:events');
const { createInterface } = require('node:readline');
const { openBridge } = require('./pipe.cjs');

// 让正式测试 DLL 与宿主经命名管道收到原玩家消息、固定观察及对原问题的拒绝。
// 步骤：发布独立通道 → 等待原生宿主完成基线 → 按原问题发言 → 核对工具次数及退出。
async function run(exe, pkg, temp, mode) {
  fs.mkdirSync(temp, { recursive: true });
  const root = fs.mkdtempSync(path.join(temp, mode + '-'));
  const settings = path.join(root, 'user', 'plugins', 'mc.companion');
  fs.mkdirSync(settings, { recursive: true });
  const channel = randomUUID(), key = randomBytes(32).toString('hex');
  fs.writeFileSync(path.join(settings, 'settings.json'), JSON.stringify({ channel, bridgeKey: key }));
  const generation = randomUUID(), owner = randomUUID();
  const position = { x: 12, y: -60, z: 0 };
  const state = { generation, actor: randomUUID(), dimension: 'overworld', position, cobblestone: 0, signalAgeMs: 0 };
  const history = [{ sequence: 1, text: '已在场' }];
  let visits = 0, asked = 0, question;
  const inbox = {
    // 仅交付原世界中晚于本次游标的消息。
    read(world, after) {
      assert.equal(world, generation);
      return { generation, owner, oldest: 1, latest: history.length, gap: false, more: false,
        messages: history.filter(message => message.sequence > after) };
    },
    // 本测试收件器没有待释放的外部连接。
    close() {},
  };
  const actions = {
    // 在受信查看工具被调用后才返回约定地点可见的方块。
    begin(world, order, place) {
      assert.deepEqual([world, order, place], [generation, 2, 'hillside']);
      ++visits;
      return { generation, order, place, phase: 'arrived', exited: true, moved: true, position, stone: { x: 15, y: -60, z: 0 } };
    },
    // 将提问送达回执绑定到实际查看和当前玩家。
    ask(world, order, id) {
      assert.deepEqual([world, order, visits], [generation, 2, 1]);
      ++asked;
      question = id;
      return { generation, order, id, owner, after: history.length, sent: true, text: '要我采一些带回来吗？' };
    },
    // 为原代次返回明确释放实效。
    releaseControl(world) { return { generation: world, order: 0, phase: 'released' }; },
    // 固定动作均已同步退出。
    close() {},
  };
  const bridge = await openBridge(channel, { read: () => state, close() {} }, inbox, key, actions);
  try {
    const child = spawn(exe, [pkg, root, mode], { windowsHide: true, stdio: ['ignore', 'pipe', 'inherit'] });
    const signals = createInterface({ input: child.stdout });
    // 由原宿主的收件与提问水位驱动后续事件，避免夹具预先授权。
    signals.on('line', signal => {
      if (signal === 'DFY_LISTENING') history.push({ sequence: 2, text: '去山脚看看', offer: { purpose: 'visit.inspect', place: 'hillside' } });
      if (signal === 'DFY_QUESTION') history.push({ sequence: 3, text: '不用了', offer: { purpose: 'question.decline', question } });
    });
    const timeout = setTimeout(() => child.kill(), 15000);
    try {
      const [code] = await once(child, 'close');
      assert.equal(code, 0);
      assert.deepEqual([visits, asked], mode === 'decline' ? [1, 1] : [0, 0]);
    } finally { clearTimeout(timeout); signals.close(); }
  } finally { await bridge.close(); }
}
run(...process.argv.slice(2)).catch(error => { console.error(error); process.exitCode = 1; });
