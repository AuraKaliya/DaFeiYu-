<script setup lang="ts">
import { computed, nextTick, onMounted, onUnmounted, ref, shallowRef, watch } from 'vue';
import { isStoredId, useMessageHistory } from './message-history';
import { messageTimeline, sameEntry } from './message-timeline';
import { frameList, frameUpdates } from './frame-updates';
import { readPosition, savePosition } from './history-viewport';
import MessageTime from './MessageTime.vue';
import ChatMessage from './ChatMessage.vue';
import ComposerTool from './ComposerTool.vue';
import ComposerFiles from './ComposerFiles.vue';
import { packInput, unpackInput, inputSummary, type PreInput } from './composer-input';
import { useFileIntake } from './composer-files';
import { useComposerPreference } from './composer-preference';
import AvatarSettings from './AvatarSettings.vue';
import SettingsLayout from './SettingsLayout.vue';
import { useAvatar } from './profile-avatar';
import MessageReceipt from './MessageReceipt.vue';
import MessageBody from './MessageBody.vue';
import ManagementShell from './ManagementShell.vue';
import LogSettings from './LogSettings.vue';
import RoomStateView, { type StateReading } from './RoomStateView.vue';
import ResidentRoomMailbox from './ResidentRoomMailbox.vue';
import PluginSettings from './PluginSettings.vue';
import HostSettings from './HostSettings.vue';
import { isTaskReference, originalReceipt, recoverDialogue, rememberDialogue, rememberDraft, type WireCommand } from './dialogue-recovery';

type Operation = 'pending' | 'succeeded' | 'failed' | 'cancelled';
type CommandState = 'unavailable' | 'queued' | 'accepted' | 'busy' | 'rejected' | 'conflict' | 'expired' | 'stale' | 'full';
type InputState = 'waiting' | 'submitted' | 'cancelled' | 'deadline' | 'limit' | 'failed' | 'closed';
interface TurnInput { readonly message: string; readonly text: string; readonly state: InputState; readonly modelStep: string }
interface Turn {
  readonly session: string; readonly turn: string; readonly prompt: string; readonly answer: string;
  readonly failureHint?: string; readonly result: Operation; readonly exit: Operation; readonly queuedMessage: string; readonly acceptsInput: boolean; readonly inputs: readonly TurnInput[];
}
interface QueuedMessage { readonly session: string; readonly message: string; readonly text: string }
type Poll = { type: 'dialogue.read'; revision: string; command: string } | { type: 'room.read' };
interface Receipt { readonly command: string; readonly state: CommandState; readonly storedMessage?: string }
interface TaskCard { readonly reference: string; readonly goal: string; readonly utcMs: number }
type Target = Pick<Turn, 'session' | 'turn'>;
type Pending = { readonly id: string; readonly action: 'send' | 'enqueue' | 'append'; readonly text: string } |
  { readonly id: string; readonly action: 'clear' | 'resume' | 'remove' | 'task' };

const operations: ReadonlySet<unknown> = new Set<Operation>(['pending', 'succeeded', 'failed', 'cancelled']);
const commandStates: ReadonlySet<unknown> = new Set<CommandState>(['unavailable', 'queued', 'accepted', 'busy', 'rejected', 'conflict', 'expired', 'stale', 'full']);
const statusText: Record<Operation, string> = { pending: '正在回复', succeeded: '本轮已完成', failed: '本轮回复失败', cancelled: '已停止回复' };
const inputText: Record<InputState, string> = {
  waiting: '已接收，待带入本轮', submitted: '已带入本轮', cancelled: '本轮已停止，未带入', deadline: '等待超时，未带入',
  limit: '达到本轮限制，未带入', failed: '本轮失败，未带入', closed: '本轮已结束，未带入',
};
const rejection: Record<Exclude<CommandState, 'queued' | 'accepted'>, string> = {
  unavailable: '会话暂时无法使用。', busy: '会话正在处理其他操作。',
  rejected: '这次操作未被接纳。', conflict: '此命令编号已用于其他操作。', expired: '本次回执已过期。',
  stale: '这条消息的状态已改变，请查看最新对话。', full: '待发队列已满。可以先移除一条，或等它发出后再试。',
};
const byteLimit = 1024 * 1024;
const encoder = new TextEncoder();
const bridge = window.chrome.webview;
const scope = `${crypto.randomUUID()}-`;
const turns = shallowRef<readonly Turn[]>([]);
const queue = shallowRef<readonly QueuedMessage[]>([]);
const queuePaused = ref(false);
const room = shallowRef<StateReading>();
const conversation = shallowRef<StateReading>();
const roomCurrent = ref(false);
let nextRoomRead = 0, latestRoomSnapshot = 0;
let roomConfirmed = -Infinity, dialogueConfirmed = -Infinity;
const freshnessMs = 3500;
const pending = shallowRef<Pending>();
const pendingStop = ref('');
const stopTarget = shallowRef<Target>();
const transcript = ref<HTMLOListElement>();
const frames = frameUpdates();
const displayedQueue = frameList<QueuedMessage>(frames, row => row.session + '/' + row.message);
const messages = useMessageHistory(frames);
const tasks = shallowRef<readonly TaskCard[]>([]);
const tasksOpen = ref(false);
const tasksState = ref<'loading' | 'ready' | 'error'>('loading');
let taskRequest = '';
const viewport = messages.viewport;
const hasNewer = computed(() => messages.newerOnDisk.value || viewport.view.value.newer);
const readingTurns = shallowRef<readonly Turn[]>();
const projected = computed(() => {
  const visible = viewport.view.value;
  return messageTimeline(visible.rows, readingTurns.value ?? (hasNewer.value ? [] : turns.value.slice(-24)),
    messages.instance.value, messages.more.value || visible.start > 0);
});
const presented = frameList<(typeof projected.value)[number]>(frames, entry => entry.key, sameEntry);
const timeline = presented.rows;
watch(projected, rows => { if (selectedText()) presented.pause(); presented.replace(rows); }, {flush:'sync'});
const composer = ref<HTMLTextAreaElement>();
const clearDialog = ref<HTMLDialogElement>();
const clearTarget = shallowRef<Target>();
const input = ref<PreInput>({text:'',files:[]});
const draft = computed({get: () => packInput(input.value), set: value => { input.value=unpackInput(value); }});
const imagePicker = ref<HTMLInputElement>(), filePicker = ref<HTMLInputElement>();
const preference = useComposerPreference();
const { destination } = preference;
const hasInput = computed(() => !!input.value.text.trim() || input.value.files.length>0);
const notice = ref('');
const { readingFiles, picked, paste } = useFileIntake(input, composer, notice);
const connectionNotice = ref('');
const shutdownDialog = ref<HTMLDialogElement>();
const shutdown = ref<'idle' | 'requested' | 'stopping' | 'unknown' | 'exited'>('idle');
const lastWait = ref('');
const longWait = ref(false);
let firstStopObservation = 0, nextStopRead = 0;
let shutdownRequest = '';
const ready = ref(false);
const accepting = ref(false);
const tooLong = computed(() => encoder.encode(draft.value).length > byteLimit);
const lastTurn = computed(() => turns.value.at(-1));
const queueMode = computed(() => lastTurn.value?.exit === 'pending');
const workCommand = computed(() => draft.value.startsWith('/work '));
const canChoose = computed(() => queueMode.value && !workCommand.value && lastTurn.value?.result === 'pending' && lastTurn.value.acceptsInput);
const appendMode = computed(() => canChoose.value && destination.value === 'current');
const routeBlocked = computed(() => queueMode.value && hasInput.value && !workCommand.value && destination.value==='current' && !canChoose.value ?
  '本轮已停止接收补充。可等待本轮退出，或在聊天设置中改为下一轮。' : '');
const canSend = computed(() => ready.value && messages.subscribed.value && (accepting.value || queueMode.value) &&
  !pending.value && hasInput.value && !readingFiles.value && !tooLong.value && !routeBlocked.value &&
  (!queueMode.value || workCommand.value || (preference.ready.value && !preference.saving.value)));
const primaryIcon = computed(() => !queueMode.value ? 'send' : hasInput.value || readingFiles.value ? 'push' : 'stop');
const primaryLabel = computed(() => primaryIcon.value==='stop' ? '停止回复' : workCommand.value ? '发送工作命令' :
  primaryIcon.value==='push' ? (destination.value==='current' ? '附加推送到本轮' : '附加推送到下一轮') : '发送消息');
const taskConnection = computed(() => ready.value && messages.subscribed.value && shutdown.value === 'idle' ? messages.instance.value : '');
const avatar = useAvatar(messages.conversation, taskConnection, 'user');
const fishAvatar = useAvatar(messages.conversation, taskConnection, 'assistant');
const canResumeTask = computed(() => !!taskConnection.value && accepting.value && !queueMode.value && !pending.value);
const stoppedCurrent = computed(() => !!stopTarget.value && stopTarget.value.session === lastTurn.value?.session && stopTarget.value.turn === lastTurn.value?.turn);
const canStop = computed(() => ready.value && !pendingStop.value && !stoppedCurrent.value && lastTurn.value?.result === 'pending');
const canClear = computed(() => accepting.value && !pending.value && !!lastTurn.value &&
  (hasNewer.value || timeline.value.some(entry => 'turn' in entry && entry.turn === lastTurn.value)));
// 区分页面提交、后端收尾与可接纳下一轮，上一轮的结果留在原条目。
const panelStatus = computed(() => {
  if (shutdown.value === 'exited') return '本体意外退出';
  if (shutdown.value === 'stopping') return '本体正在收尾';
  if (shutdown.value === 'requested') return '正在请求退出';
  if (connectionNotice.value) return '本体连接中断';
  if (!ready.value) return conversation.value ? '连接中断' : '正在连接';
  if (!messages.subscribed.value) return '正在连接聊天记录';
  if (lastTurn.value?.result === 'cancelled' && lastTurn.value.exit === 'pending') return '正在收尾';
  if (stoppedCurrent.value && lastTurn.value?.result === 'pending') return '已请求停止';
  if (pending.value) return { send: '正在提交', enqueue: '正在排队', append: '正在提交补充',
    clear: '正在重置上下文', resume: '正在恢复', remove: '正在移除', task: '正在接续旧任务' }[pending.value.action];
  if (accepting.value) return '可以聊天';
  return '正在处理对话';
});
let command = 0n;
let request = 0, latestSnapshot = 0;
let revision = '';
let refresh = 0;
const outstanding = new Map<string, WireCommand>();
const activePolls = new Map<string, { request: string; retryAt: number }>();
const reconnecting = new Set<string>();
// 原生命令回执确认的持久号跨刷新保留，同一原件只读回查。
const storedMessages = new Map<string, string>();
let originalConversation = '', nextLookup = 0;

// 断连时把待定命令交给原号回查，保留已经收到的持久消息号。
function markForLookup(): void {
  for (const id of outstanding.keys()) reconnecting.add(id);
}

// 在提交、结算及离开页面时固定草稿和未决原件。
function remember(): void {
  try { rememberDialogue(draft.value, outstanding.values(), originalConversation, storedMessages); }
  catch { notice.value = '当前窗口无法保留刷新前的草稿，请先等待操作回执。'; }
}

// 从同一窗口历史项恢复未决身份，等原生快照核对后决定是否补投原命令。
// 步骤：还原草稿 → 固定命令水位及两个槽位 → 等待正式回执。
function recover(): void {
  const saved = recoverDialogue();
  draft.value = saved.draft;
  originalConversation = saved.conversation;
  for (const fields of saved.commands) {
    const id = fields.command;
    outstanding.set(id, fields);
    reconnecting.add(id);
    if (saved.stored[id]) storedMessages.set(id, saved.stored[id]);
    if (BigInt(id) > command) command = BigInt(id);
    if (fields.type === 'dialogue.cancel') {
      pendingStop.value = id;
      stopTarget.value = { session: fields.session, turn: fields.turn };
    } else if (fields.type === 'dialogue.submit' && fields.resumeTask) pending.value = { id, action: 'task' };
    else if ('text' in fields) {
      const action = fields.type === 'dialogue.submit' ? 'send' : fields.type === 'dialogue.append' ? 'append' : 'enqueue';
      pending.value = { id, action, text: fields.text };
    } else pending.value = { id, action: fields.type === 'dialogue.clear' ? 'clear' : fields.type === 'dialogue.resume' ? 'resume' : 'remove' };
  }
}

// 先确认浏览器回包是可读取字段的对象。
function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === 'object' && value !== null && !Array.isArray(value);
}

// 验证由原生端签发的十进制身份，没有转换为有精度限制的 JS 整数。
function isDecimal(value: unknown): value is string {
  return typeof value === 'string' && /^\d{1,20}$/.test(value);
}

// 核对补充身份和实际送模步骤，未带入的原话同样保留。
function isTurnInput(value: unknown): value is TurnInput {
  return isRecord(value) && isDecimal(value.message) && typeof value.text === 'string' && typeof value.state === 'string' &&
    Object.hasOwn(inputText, value.state) && isDecimal(value.modelStep);
}

// 只接受带原会话身份、正文、补充回执及两项运行状态的显示条目。
function isTurn(value: unknown): value is Turn {
  return isRecord(value) && isDecimal(value.session) && isDecimal(value.turn) &&
    isDecimal(value.queuedMessage) && typeof value.prompt === 'string' && typeof value.answer === 'string' &&
    (value.failureHint === undefined || typeof value.failureHint === 'string') && typeof value.acceptsInput === 'boolean' && Array.isArray(value.inputs) && value.inputs.every(isTurnInput) &&
    operations.has(value.result) && operations.has(value.exit);
}

// 只有带原生身份和完整原话的待发项可以进入列表。
function isQueuedMessage(value: unknown): value is QueuedMessage {
  return isRecord(value) && isDecimal(value.session) && isDecimal(value.message) && typeof value.text === 'string';
}

// 验证窗口命令回执，以原命令号关联本地草稿。
function isReceipt(value: unknown): value is Receipt {
  return isRecord(value) && isDecimal(value.command) && commandStates.has(value.state) &&
    (value.storedMessage === undefined || isStoredId(value.storedMessage));
}

// 卡片只接收本档案的完整原件号与可展示的目标、时间。
function isTaskCard(value: unknown): value is TaskCard {
  return isRecord(value) && isTaskReference(value.reference) && value.reference.startsWith(`${messages.conversation.value}/`) &&
    typeof value.goal === 'string' && typeof value.utcMs === 'number' && Number.isSafeInteger(value.utcMs) && Math.abs(value.utcMs) <= 8.64e15;
}

// 打开列表时从当前后台重读卡片，连接变更时丢弃旧档案的投影。
// 步骤：清掉旧列表与请求身份 → 复核当前订阅 → 查询最近任务。
function readTasks(): void {
  tasks.value = [];
  taskRequest = '';
  tasksState.value = 'loading';
  if (!tasksOpen.value || !taskConnection.value) return;
  taskRequest = `${scope}${++request}`;
  bridge.postMessage({ type: 'messages.tasks', version: '1', request: taskRequest, conversation: messages.conversation.value });
}

// 给当前页面的所有命令使用独立请求身份，便于拒绝其他文档的回包。
function post(fields: WireCommand | Poll): string {
  if ('command' in fields && fields.type !== 'dialogue.read') {
    outstanding.set(fields.command, fields);
    remember();
  }
  const id = `${scope}${++request}`;
  bridge.postMessage({ ...fields, version: '1', request: id });
  return id;
}

// 同一读口、同一命令至多一份在途观察；迟到回包沿请求号匹配，超时再发。
function poll(fields: Poll): void {
  const now = performance.now();
  for (const [key, read] of activePolls) if (now >= read.retryAt) activePolls.delete(key);
  const roomRead = fields.type === 'room.read';
  const key = roomRead ? 'room' : 'dialogue/' + fields.command;
  if (!activePolls.has(key)) activePolls.set(key, { request: post(fields), retryAt: now + (roomRead ? 1000 : 2000) });
}

// 查询当前实例的快照与原命令回执，收尾时只观察已绑定的后台。
// 步骤：按退出状态分流 → 检查快照时效 → 查询对话及房间。
function read(): void {
  const now = performance.now();
  if (shutdown.value === 'exited') return;
  if (shutdown.value === 'stopping') {
    longWait.value = now - firstStopObservation >= 10000;
    if (now >= nextStopRead) {
      nextStopRead = now + 1000;
      poll({ type: 'dialogue.read', revision, command: '' });
    }
    return;
  }
  if (now - dialogueConfirmed > freshnessMs) {
    if (ready.value) markForLookup();
    ready.value = false; accepting.value = false; messages.disconnect();
  }
  if (now - roomConfirmed > freshnessMs) roomCurrent.value = false;
  poll({ type: 'dialogue.read', revision, command: pending.value?.id ?? pendingStop.value });
  if (pending.value && pendingStop.value) poll({ type: 'dialogue.read', revision, command: pendingStop.value });
  if (now >= nextRoomRead) {
    nextRoomRead = now + 1000;
    poll({ type: 'room.read' });
  }
}

// 验证房间位置与原生身份，将有序快照投影为只读状态字段。
// 步骤：核对请求顺序与载荷 → 区分断开及旧修订 → 保存已核实的当前位置和行为。
function receiveRoom(data: unknown, sequence: number): void {
  if (sequence <= latestRoomSnapshot) return;
  if (data === null) {
    latestRoomSnapshot = sequence;
    roomConfirmed = -Infinity;
    roomCurrent.value = false;
    return;
  }
  if (!isRecord(data) || !isDecimal(data.instance) || !isDecimal(data.generation) || !isDecimal(data.body) ||
      !isDecimal(data.revision) || !isDecimal(data.layoutVersion) || typeof data.roomName !== 'string' ||
      typeof data.placeName !== 'string' || !Number.isSafeInteger(data.x) || !Number.isSafeInteger(data.y) ||
      typeof data.activity !== 'string') return;

  const identity = `${data.instance}/${data.generation}/${data.body}`;
  if (room.value?.identity === identity && BigInt(data.revision) < BigInt(room.value.revision)) return;
  latestRoomSnapshot = sequence;
  roomConfirmed = performance.now();
  roomCurrent.value = true;
  room.value = { source: '本体书房', identity, revision: data.revision, time: Date.now(),
    binding: { instance: data.instance, body: data.body }, fields: {
      '当前位置': `${data.roomName} · ${data.placeName}`, '身体坐标': `(${data.x}, ${data.y})`,
      '身体行为': data.activity === 'resting' ? '停留' : data.activity === 'walking' ? '行走中' : '未知', '房间实例 / 代次': `${data.instance} / ${data.generation}`,
      '身体编号': data.body, '布局版本': data.layoutVersion,
    } };
}

// 从同一份原生对话快照提取状态，分别记录业务结果、实际退出与待发项。
function publishConversation(canAccept: boolean, currentRevision: string): void {
  const turn = turns.value.at(-1);
  const result = { pending: '处理中', succeeded: '成功', failed: '失败', cancelled: '已取消' };
  const exit = { pending: '尚未退出', succeeded: '已退出', failed: '退出失败', cancelled: '已取消' };
  conversation.value = { source: '主会话', identity: 'main', revision: currentRevision, time: Date.now(), fields: {
    '接纳新对话': canAccept ? '可以接纳' : '暂不可接纳', '最近回合': turn ? `${turn.session} / ${turn.turn}` : '尚无回合',
    '回合结果': turn ? result[turn.result] : '无', '实际退出': turn ? exit[turn.exit] : '无',
    '待发消息': `${queue.value.length} 条`, '队列状态': queuePaused.value ? '已暂停' : queue.value.length ? '等待发送' : '空',
  } };
}

// 接纳或已核实的权限实效都可结算原稿，后续编辑继续保留。
// 步骤：核对待交付身份 → 结算原草稿与焦点 → 显示实效或拒绝原因。
function settle(receipt: Receipt, effect = ''): void {
  if (receipt.state === 'queued') return;
  if (!outstanding.delete(receipt.command)) return;
  reconnecting.delete(receipt.command);
  storedMessages.delete(receipt.command);
  if (receipt.command === pendingStop.value) {
    pendingStop.value = '';
    if (receipt.state !== 'accepted') {
      stopTarget.value = undefined;
      notice.value = rejection[receipt.state];
    }
    remember();
    return;
  }
  const current = pending.value;
  if (!current || current.id !== receipt.command) return;
  pending.value = undefined;
  if (receipt.state === 'accepted' || effect) {
    if ('text' in current && draft.value === current.text) draft.value = '';
    if (effect) notice.value = effect;
    if (current.action === 'clear') composer.value?.focus();
    if (current.action === 'task') tasksOpen.value = false;
  } else if (current.action === 'task' && receipt.state === 'stale') {
    notice.value = '所选旧任务已不可用，列表已请求更新。';
    readTasks();
  } else if (current.action === 'append' && receipt.state === 'full') notice.value = '本轮可接收的补充已满，草稿已保留。';
  else if (current.action === 'append' && receipt.state === 'stale') notice.value = '原回合已结束，草稿已保留，可以另发。';
  else notice.value = rejection[receipt.state];
  remember();
}

// 核对当前窗口的原生命令回执，已入库且去向未确认的消息交给原号回查。
// 步骤：保留首次持久号 → 处理等待或转入原件核对 → 以明确的命令接纳结算草稿。
function settleNative(receipt: Receipt): void {
  if (reconnecting.has(receipt.command)) return;
  const original = outstanding.get(receipt.command);
  if (original && 'submission' in original && original.submission) {
    const previous = storedMessages.get(receipt.command), stored = previous ?? receipt.storedMessage;
    if (previous && receipt.state === 'accepted' && previous !== receipt.storedMessage) {
      reconnecting.add(receipt.command);
      return;
    }
    if (stored && receipt.state !== 'accepted') {
      if (!previous) {
        storedMessages.set(receipt.command, stored);
        remember();
      }
      if (receipt.state !== 'queued') reconnecting.add(receipt.command);
      return;
    }
  }
  settle(receipt);
}

// 恢复时先查同一逻辑会话的持久回执，未获持久号且确认无记录时才补投原件。
// 步骤：核对连接与提交身份 → 查询原记录 → 结算草稿或沿原号重投。
function recoverOutstanding(latestCommand: bigint): void {
  for (const [id, fields] of outstanding) {
    if (!reconnecting.has(id)) continue;
    if (!('submission' in fields) || !fields.submission || !('text' in fields)) {
      reconnecting.delete(id);
      if (BigInt(id) > latestCommand) post(fields);
      continue;
    }
    if (!messages.subscribed.value || performance.now() < nextLookup) continue;
    if (originalConversation !== messages.conversation.value) { settle({ command: id, state: 'stale' }); continue; }
    nextLookup = performance.now() + 600;
    messages.receipt('desktop', fields.submission, row => {
      if (row === undefined || outstanding.get(id) !== fields || !reconnecting.has(id)) return;
      const expected = storedMessages.get(id);
      if (expected && row?.message !== expected) {
        settle({ command: id, state: row ? 'conflict' : 'unavailable' });
        if (!row) notice.value = '原消息 ' + expected + ' 的投递回执暂未查到，草稿已保留。';
        return;
      }
      if (!row) {
        reconnecting.delete(id);
        post(fields);
        return;
      }
      const { state, effect } = originalReceipt(fields, row);
      if (state === 'pending') return;
      settle({ command: id, state }, effect);
      if (!effect && state === 'unavailable' && row.receipt.state === 'unknown') notice.value = '投递结果待核对，草稿已保留。';
    });
  }
}

// 开始观察后台收尾，同时冻结已失去时效的房间与会话状态。
function observeStop(): void {
  if (shutdown.value !== 'stopping') firstStopObservation = performance.now();
  shutdown.value = 'stopping';
  ready.value = false;
  accepting.value = false;
  roomCurrent.value = false;
  connectionNotice.value = '';
}

// 依据原生进程事实展示退出码或最近一次核实的等待对象。
// 步骤：验证内核状态 → 展示实际退出或进入收尾 → 核对阶段与原回合标识。
function receiveLifecycle(value: Record<string, unknown>): void {
  if (typeof value.requested !== 'boolean' || typeof value.pid !== 'number' || !Number.isSafeInteger(value.pid) || value.pid <= 0) return;
  const code = value.exitCode;
  if (typeof code === 'number' && Number.isSafeInteger(code) && code >= 0 && code <= 0xffffffff) {
    if (value.requested && code === 0) return;
    shutdown.value = 'exited';
    ready.value = accepting.value = roomCurrent.value = false;
    connectionNotice.value = `原后台进程 ${value.pid} 已结束，退出码 ${code}。可在设置中查看日志或关闭此窗口。`;
    return;
  }
  if (code !== null || !value.requested) return;
  observeStop();
  const progress = value.progress;
  if (!isRecord(progress)) return;
  if (progress.stage === 'conversation' && isDecimal(progress.session) && isDecimal(progress.turn) && progress.turn !== '0')
    lastWait.value = `最近确认正在等待会话 ${progress.session} 的回合 ${progress.turn} 退出。`;
  else if (progress.stage === 'conversation') lastWait.value = '最近确认正在等待会话退出。';
  else if (progress.stage === 'plugins') lastWait.value = '最近确认正在等待插件卸载。';
  else if (progress.stage === 'complete') lastWait.value = '后台工作已收尾，正在等待进程退出。';
  else if (progress.stage === 'failed') lastWait.value = '后台报告收尾失败，正在等待进程退出。';
}

// 将原生快照投影为当前页面的对话，过滤协议不符及迟到的旧快照。
// 步骤：核对页面请求 → 验证快照字段并更新正文 → 结算匹配的窗口命令。
function receive(event: MessageEvent<unknown>): void {
  const value = event.data;
  if (messages.receive(value)) return;
  if (!isRecord(value) || value.version !== '1' || typeof value.request !== 'string' || !value.request.startsWith(scope)) return;
  const sequence = Number(value.request.slice(scope.length));
  if (!Number.isSafeInteger(sequence) || sequence <= 0) return;
  for (const [key, read] of activePolls) if (read.request === value.request) {
    activePolls.delete(key);
    if (key === 'room' && value.event === 'management.error') { receiveRoom(null, sequence); return; }
    break;
  }
  if (shutdown.value === 'exited') return;
  if (value.event === 'host.lifecycle') { receiveLifecycle(value); return; }
  if (value.request === shutdownRequest && value.event === 'host.stopping' && value.state === 'stopping') {
    observeStop();
    return;
  }
  if (shutdown.value === 'stopping') return;
  if (value.request === taskRequest) {
    taskRequest = '';
    if (value.event === 'messages.tasks' && value.instance === taskConnection.value &&
        value.conversation === messages.conversation.value && Array.isArray(value.tasks) && value.tasks.every(isTaskCard)) {
      tasks.value = value.tasks;
      tasksState.value = 'ready';
    } else tasksState.value = 'error';
    return;
  }
  if (value.event === 'management.error') {
    if (value.request === shutdownRequest) shutdown.value = 'unknown';
    if (sequence < latestSnapshot) return;
    ready.value = false;
    messages.disconnect();
    accepting.value = false;
    roomCurrent.value = false;
    connectionNotice.value = typeof value.reason === 'string' && value.reason.includes('configuration differs')
      ? '本体已使用另一份启动配置，请用相同配置重新打开管理中心。'
      : '无法连接后台本体。请检查本体状态，再重新打开管理中心。';
    markForLookup();
    return;
  }
  if (value.event === 'room.snapshot') {
    receiveRoom(value.room, sequence);
    return;
  }
  if (value.event === 'dialogue.snapshot') {
    if (sequence <= latestSnapshot || typeof value.ready !== 'boolean' ||
        typeof value.accepting !== 'boolean' || !isDecimal(value.latestCommand) || typeof value.revision !== 'string' ||
        typeof value.queuePaused !== 'boolean' || (value.turns === null) !== (value.queue === null) ||
        (value.turns !== null && (!Array.isArray(value.turns) || !value.turns.every(isTurn))) ||
        (value.queue !== null && (!Array.isArray(value.queue) || !value.queue.every(isQueuedMessage)))) return;
    if (value.ready && !isDecimal(value.revision)) return;
    latestSnapshot = sequence;
    connectionNotice.value = '';
    dialogueConfirmed = performance.now();
    ready.value = value.ready;
    accepting.value = value.accepting;
    queuePaused.value = value.queuePaused;
    const latestCommand = BigInt(value.latestCommand);
    if (latestCommand > command) command = latestCommand;
    if (value.turns !== null && value.queue !== null) {
      revision = value.revision;
      turns.value = value.turns;
      queue.value = value.queue;
      displayedQueue.replace(value.queue);
    }
    if (value.ready) publishConversation(value.accepting, value.revision);
    if (value.ready) messages.pulse(value.messageWatermark);
    if (value.confirmStop === true) askStop();
    if (value.ready && reconnecting.size) recoverOutstanding(latestCommand);
  } else if (value.event !== 'dialogue.receipt') return;
  if (isReceipt(value.receipt)) settleNative(value.receipt);
}

// 设置按钮与托盘只打开同一确认框，重复请求保持当前焦点。
function askStop(): void {
  if (ready.value && shutdown.value === 'idle' && !shutdownDialog.value?.open) shutdownDialog.value?.showModal();
}

// 用户确认后向当前已绑定的本体提交退出，并用原请求号核对收尾回执。
function stopHost(): void {
  shutdownDialog.value?.close();
  if (!ready.value || shutdown.value !== 'idle') return;
  shutdown.value = 'requested';
  shutdownRequest = `${scope}${++request}`;
  bridge.postMessage({ type: 'host.stop', version: '1', request: shutdownRequest });
}

// 按输入区当前标明的去向发送原稿，只有原生接纳后才清除。
// 步骤：核对草稿 → 固定命令和所见回合 → 工作命令直达本体，其余按所选去向提交。
function send(): void {
  if (!canSend.value) return;
  const id = String(++command), target = lastTurn.value;
  const text = draft.value;
  const original = { command: id, submission: crypto.randomUUID(), sourceUtcMs: Date.now(), text };
  originalConversation = messages.conversation.value;
  notice.value = '';
  if (target && queueMode.value && !workCommand.value) {
    const action = appendMode.value ? 'append' : 'enqueue';
    pending.value = { id, action, text };
    post({ type: `dialogue.${action}`, ...original, instance: messages.instance.value, session: target.session, turn: target.turn });
  } else {
    pending.value = { id, action: 'send', text };
    accepting.value = false;
    post({ type: 'dialogue.submit', ...original });
  }
}

// 把点击保存为新的私聊提交，草稿继续留在输入区。
// 步骤：检查空闲状态 → 固定原提交号 → 发送完整任务号并等待接纳。
function resumeOldTask(task: TaskCard): void {
  if (!canResumeTask.value) return;
  const id = String(++command);
  originalConversation = messages.conversation.value;
  pending.value = { id, action: 'task' };
  accepting.value = false;
  notice.value = '';
  post({ type: 'dialogue.submit', command: id, submission: crypto.randomUUID(), sourceUtcMs: Date.now(),
    text: '接着聊这项任务，先说说上次做到哪了。', resumeTask: task.reference });
}

// 由用户把未带入的原话放回编辑区，保留已有草稿并等待显式发送。
function reuseInput(input: TurnInput): void {
  const restored = unpackInput(input.text), existing = unpackInput(draft.value);
  const merged = {text:[existing.text,restored.text].filter(Boolean).join('\n'), files:[...existing.files,...restored.files]};
  const combined = packInput(merged);
  if (merged.files.length>8 || encoder.encode(combined).length > byteLimit) {
    notice.value = '加入后草稿会超过 1 MiB，请先缩短当前草稿。';
    return;
  }
  draft.value = combined;
  composer.value?.focus();
}

// 只操作列表中的原消息，恢复命令由宿主再次核对队首。
function editQueue(action: 'resume' | 'remove', item: QueuedMessage): void {
  if (pending.value || !queue.value.some(row => row.session === item.session && row.message === item.message) ||
      (action === 'resume' && (!queuePaused.value || queue.value[0]?.message !== item.message))) return;
  const id = String(++command);
  pending.value = { id, action };
  notice.value = '';
  post({ type: `dialogue.${action}`, command: id, session: item.session, message: item.message });
}

// 使用独立控制槽位停止当前回合，正在接纳的待发项继续沿原编号核对。
function stop(): void {
  const target = lastTurn.value;
  if (!canStop.value || !target) return;
  pendingStop.value = String(++command);
  stopTarget.value = { session: target.session, turn: target.turn };
  notice.value = '';
  post({ type: 'dialogue.cancel', command: pendingStop.value, ...stopTarget.value });
}

// 打开清空确认时固定所见回合，避免确认期间的新对话被清掉。
function askClear(): void {
  if (!canClear.value || !lastTurn.value) return;
  clearTarget.value = { session: lastTurn.value.session, turn: lastTurn.value.turn };
  clearDialog.value?.showModal();
}

// 确认后按原回合请求清空，界面只根据宿主读回收起历史。
function confirmClear(): void {
  const target = clearTarget.value;
  clearDialog.value?.close();
  if (!target || !canClear.value || lastTurn.value?.session !== target.session || lastTurn.value.turn !== target.turn) {
    notice.value = '对话已更新，请重新选择要重置的上下文。';
    return;
  }
  const id = String(++command);
  pending.value = { id, action: 'clear' };
  notice.value = '';
  post({ type: 'dialogue.clear', command: id, ...target });
}

// 区分正常发送、输入法确认和 Shift+Enter 换行。
function enter(event: KeyboardEvent): void {
  if (event.isComposing || event.keyCode === 229 || event.shiftKey) return;
  event.preventDefault();
  send();
}

// 新消息只在读者位于末尾时自动跟随，补入旧页后固定屏幕中的原条目。
// 步骤：更新前定位可见条目 → 等 Vue 完成排版 → 按原位置或列表末尾滚动。
watch([timeline, messages.restoring], async () => {
  const list = transcript.value;
  if (!list || !list.clientHeight) return;
  if (selectedText()) return;
  if (!restorePosition && list.scrollTop < lastScroll-1 && list.scrollHeight-list.clientHeight-list.scrollTop >= 24) pinReading();
  const follow = !viewport.pinned && !hasNewer.value && !readingEarlier;
  const top = list.getBoundingClientRect().top;
  const anchor = follow ? undefined : Array.from(list.querySelectorAll<HTMLElement>('[data-entry]')).find(el => el.getBoundingClientRect().bottom > top);
  const offset = anchor?.getBoundingClientRect().top;
  const before = list.scrollTop;
  await nextTick();
  if (selectedText() || list.scrollTop !== before && !restorePosition) return;
  if (restorePosition && messages.conversation.value) {
    if (restorePosition.conversation !== messages.conversation.value) restorePosition = undefined;
    else {
      const original = list.querySelector<HTMLElement>(`[data-stored-message="${restorePosition.message}"]`);
      if (original) {
        const top = list.getBoundingClientRect().top, offset = restorePosition.offset;
        list.scrollTop += original.getBoundingClientRect().top - top - offset;
        lastScroll = list.scrollTop;
        if (!messages.restoring.value && !frames.busy && Math.abs(original.getBoundingClientRect().top - top - offset) < 2) {
          if (hasNewer.value || list.scrollHeight-list.clientHeight-list.scrollTop >= 24) pinReading();
          restorePosition = undefined;
        }
        return;
      }
      if (!messages.restoring.value && messages.subscribed.value && !frames.busy &&
          !messages.rows.value.some(row => row.message === restorePosition?.message)) restorePosition = undefined;
    }
  }
  if (follow && !viewport.pinned) list.scrollTop = list.scrollHeight;
  else if (anchor?.isConnected && offset !== undefined) list.scrollTop += anchor.getBoundingClientRect().top - offset;
  lastScroll = list.scrollTop;
  readingEarlier = false;
});
let readingEarlier = false;
let lastScroll = 0;
let restorePosition: ReturnType<typeof readPosition>;
// 离开主文档时固定独立窗口中的草稿、未决命令和阅读位置。
function leaving(): void {
  remember();
  savePosition(transcript.value, messages.conversation.value, hasNewer.value);
}
// 只在选区跨入聊天正文时保护实际文本节点，其他面板的选择各自处理。
function selectedText(): boolean {
  const list = transcript.value, selection = document.getSelection();
  return !!list && !!selection && !selection.isCollapsed && !!selection.rangeCount && selection.getRangeAt(0).intersectsNode(list);
}
// 固定眼前已经显示的活动回合，后续回合和原件在后台照常接收。
function pinReading(): void {
  if (!viewport.pinned) readingTurns.value = hasNewer.value ? [] : turns.value.slice(-24);
  viewport.pin();
}
// 用户选中文字时停止该列表的帧编辑；结束选择后沿原阅读位置继续。
function selectionChanged(): void {
  if (selectedText()) { presented.pause(); pinReading(); }
  else presented.resume();
}
// 用户申请旧页时保持当前阅读位置。
function earlier(): void {
  readingEarlier = true; readingTurns.value = undefined; viewport.pin(); viewport.earlier(messages.earlier);
}
// 将相邻的较新记录移入显示窗口，必要时沿当前上界读库。
function newer(): void { readingTurns.value = undefined; messages.newer(); }
// 用户明确回到最新时解除固定上界，现有和随后发布的最新行继续跟随底部。
function showLatest(): void {
  if (selectedText()) document.getSelection()?.removeAllRanges();
  presented.resume(); readingEarlier = false; readingTurns.value = undefined; restorePosition = undefined; messages.latestPage();
  const list = transcript.value;
  if (list) { list.scrollTop = list.scrollHeight; lastScroll = list.scrollTop; }
}
// 用户离开末尾时固定眼前的阅读范围，后台送达的新消息不挤掉当前锚点。
function scrolled(): void {
  const list = transcript.value;
  if (!restorePosition && list && Math.abs(list.scrollTop-lastScroll) >= 1) {
    lastScroll = list.scrollTop;
    if (list.scrollHeight - list.clientHeight - list.scrollTop > 24 || selectedText()) pinReading();
    else if (!hasNewer.value && !readingEarlier) { viewport.latest(); readingTurns.value = undefined; }
  }
}
// 已重读的持久原件进入阅读窗口后，由正式 DOM 的下一次排版恢复像素位置。
watch(messages.rows, () => {
  if (restorePosition && restorePosition.conversation === messages.conversation.value) viewport.reveal(restorePosition.message);
}, {flush:'sync'});
watch(messages.conversation, (current, previous) => { if (previous && current !== previous) { viewport.latest(); readingTurns.value = undefined; } });
watch([tasksOpen, taskConnection], readTasks);
watch(draft, value => {
  try { rememberDraft(value); } catch { notice.value = '当前窗口无法保留刷新前的草稿。'; }
}, { flush: 'sync' });
onMounted(() => {
  recover();
  restorePosition = readPosition();
  document.addEventListener('selectionchange', selectionChanged);
  window.addEventListener('pagehide', leaving);
  bridge.addEventListener('message', receive);
  read();
  refresh = window.setInterval(read, 250);
});
onUnmounted(() => {
  messages.disconnect(); presented.close(); displayedQueue.close();
  document.removeEventListener('selectionchange', selectionChanged);
  window.removeEventListener('pagehide', leaving);
  window.clearInterval(refresh);
  bridge.removeEventListener('message', receive);
});
</script>

<template>
  <ManagementShell>
    <template #status>
      <span id="dialogue-state" role="status" :data-ready="ready" :data-accepting="accepting && messages.subscribed.value && !pending">{{ panelStatus }}</span>
    </template>
    <template #room="{ active }">
      <RoomStateView :room="room" :conversation="conversation" :room-current="roomCurrent" :conversation-current="ready">
        <template #mailbox><ResidentRoomMailbox :active="active" :connected="ready && shutdown === 'idle'" /></template>
      </RoomStateView>
    </template>
    <template #settings="{ active }">
      <SettingsLayout v-slot="{ page }">
      <section v-if="page==='chat'" class="chat-preferences"><h3 class="group-title">聊天</h3>
        <fieldset><legend>回复期间的附加推送</legend>
          <label v-for="mode in (['current','next'] as const)" :key="mode"><input type="radio" name="destination" :value="mode"
            :checked="destination===mode" :disabled="!preference.ready.value || preference.saving.value" @change="preference.save(mode)">
            <span><strong>{{ mode==='current' ? '本轮补充' : '下一轮' }}</strong><small>{{ mode==='current' ? '把新消息带入正在进行的回合。' : '加入待发队列，等当前回合结束后发送。' }}</small></span></label>
        </fieldset><p v-if="preference.error.value" role="status">{{ preference.error.value }}</p>
      </section>
      <AvatarSettings v-show="page === 'avatar'" :user="avatar" :assistant="fishAvatar" :profile="messages.conversation.value" />
      <HostSettings v-show="page === 'model'" :active="active && page === 'model'" :instance="ready && messages.subscribed.value && shutdown === 'idle' ? messages.instance.value : ''" />
      <PluginSettings v-show="page === 'plugins'" :active="active && page === 'plugins'" :connected="ready && shutdown === 'idle'" />
      <section v-show="page === 'runtime'" aria-label="后台与日志"><h3 class="group-title">后台运行</h3>
      <p class="source-note">关闭管理中心后，大肥鱼会继续工作。</p>
      <button id="host-stop" type="button" class="quiet-action" :disabled="!ready || shutdown !== 'idle'" @click="askStop">退出大肥鱼</button>
      <p v-if="shutdown !== 'idle'" id="host-shutdown-status" role="status" class="source-note">
        <template v-if="shutdown === 'stopping'">后台已接收退出请求，正在收尾。{{ lastWait }}<template v-if="longWait">已等待 10 秒以上，可查看下方日志或关闭此窗口。</template></template>
        <template v-else-if="shutdown === 'exited'">{{ connectionNotice }}</template>
        <template v-else-if="shutdown === 'unknown'">退出回执未确认，可用终端查询本体状态。</template>
        <template v-else>正在提交退出请求…</template>
      </p>
      <LogSettings v-if="active && page === 'runtime'" />
      </section>
      </SettingsLayout>
    </template>
    <h2 class="chat-title">和大肥鱼聊天</h2>
    <section class="conversation-space" aria-label="主会话">
      <ol ref="transcript" @scroll="scrolled" class="transcript" aria-label="对话" aria-live="polite">
        <li v-if="messages.error.value || messages.more.value || viewport.view.value.start" class="history-control">
          <template v-if="messages.error.value"><span role="status">{{ messages.error.value }}</span> <button type="button" @click="messages.retry">重试</button></template>
          <button v-else id="history-earlier" type="button" :disabled="messages.loadingOlder.value" @click="earlier">{{ messages.loadingOlder.value ? '正在读取…' : '查看更早消息' }}</button>
        </li>
        <template v-for="entry in timeline" :key="entry.key">
        <li v-if="'row' in entry" class="history-message" :data-entry="entry.key">
          <ChatMessage :sender="entry.row.sender" :text="entry.row.text" :record="entry.row" :image="entry.row.sender === 'user' ? avatar.image.value : fishAvatar.image.value" :frames="frames">
            <MessageReceipt v-if="entry.row.sender === 'user'" :record="entry.row" :lookup="messages.receipt" />
          </ChatMessage>
          <div v-if="typeof entry.row.receipt.failureHint === 'string'" class="turn-status failure-notice" role="note">{{ entry.row.receipt.failureHint }}</div>
        </li>
        <li v-else class="turn" :data-entry="entry.key" :data-turn="entry.turn.turn" :data-result="entry.turn.result" :data-exit="entry.turn.exit" :data-queued-message="entry.turn.queuedMessage">
          <ChatMessage sender="user" :record="entry.prompt" :text="entry.prompt?.text ?? entry.turn.prompt" :image="avatar.image.value"
            :label="entry.turn.queuedMessage !== '0' ? '从待发队列发出' : undefined" :frames="frames">
            <MessageReceipt :record="entry.prompt" live-label="" :lookup="messages.receipt" />
          </ChatMessage>
          <ChatMessage v-for="input in entry.turn.inputs" :key="input.message" class="turn-input" sender="user" label="本轮补充"
            :record="entry.inputs.get(input.message)" :text="entry.inputs.get(input.message)?.text ?? input.text" :image="avatar.image.value"
            :frames="frames" :data-message="input.message" :data-state="input.state" :data-step="input.modelStep">
            <MessageReceipt :record="entry.inputs.get(input.message)" :live-label="inputText[input.state]" :lookup="messages.receipt">
              <button v-if="input.state !== 'submitted' && input.state !== 'waiting'" type="button" @click="reuseInput(input)">加入草稿</button>
            </MessageReceipt>
          </ChatMessage>
          <ChatMessage v-for="answer in entry.answers" :key="answer.message" sender="assistant" :record="answer" :text="answer.text" :frames="frames" :image="fishAvatar.image.value" />
          <div v-if="!entry.answers.length || entry.turn.result !== 'succeeded'" class="turn-status" :class="{ 'failure-notice': entry.turn.result === 'failed' }">{{ entry.turn.failureHint || (entry.turn.result === 'succeeded' && entry.turn.answer.trim() ? '本轮已完成，答复投递待核对' : statusText[entry.turn.result]) }}</div>
          <small v-if="entry.turn.result !== 'pending' && entry.turn.exit === 'pending'" class="turn-status">本轮仍在收尾</small>
        </li>
        </template>
        <li v-if="hasNewer" class="history-control"><button id="history-newer" type="button" @click="newer">查看较新消息</button> <button id="history-latest" type="button" @click="showLatest">回到最新</button></li>
      </ol>
    </section>
    <details id="old-tasks" class="task-panel" :open="tasksOpen" @toggle="tasksOpen = ($event.currentTarget as HTMLDetailsElement).open">
      <summary><strong>旧任务</strong></summary>
      <p v-if="tasksState === 'loading'" role="status">{{ taskConnection ? '正在读取旧任务…' : '正在等待本体连接…' }}</p>
      <p v-else-if="tasksState === 'error'" role="status">暂时无法读取旧任务。 <button type="button" class="task-action" @click="readTasks">重试</button></p>
      <p v-else-if="!tasks.length">暂无可接续的旧任务</p>
      <ol v-else class="task-list" aria-label="可接续的旧任务">
        <li v-for="task in tasks" :key="task.reference" :data-task-reference="task.reference">
          <div><strong>{{ inputSummary(task.goal) }}</strong><small>#{{ task.reference.split('/').at(-1) }} · <MessageTime :record="task" /></small></div>
          <button type="button" class="task-action" :disabled="!canResumeTask" :aria-label="`接着聊 · 任务 ${task.reference.split('/').at(-1)}`"
            aria-describedby="dialogue-state" @click="resumeOldTask(task)">接着聊</button>
        </li>
      </ol>
    </details>
    <details v-if="queue.length" class="queue-panel" :data-paused="queuePaused" open>
      <summary><strong>待发消息</strong><span>{{ queuePaused ? '已暂停' : '按顺序发送' }} · {{ queue.length }} 条</span></summary>
      <ol class="queue-list" aria-label="等待下一轮的消息">
        <li v-for="(item, index) in displayedQueue.rows.value" :key="item.message" :data-message="item.message">
          <MessageBody :text="inputSummary(item.text)" :frames="frames" compact />
          <button type="button" class="queue-remove" :disabled="!!pending" :aria-label="`移除第 ${index + 1} 条待发消息`" @click="editQueue('remove', item)">移除</button>
        </li>
      </ol>
      <button v-if="queuePaused && queue[0]" id="dialogue-resume" type="button" class="queue-resume" :disabled="!!pending" @click="editQueue('resume', queue[0])">继续发送</button>
    </details>
    <form class="panel-compose" @submit.prevent="send" @paste="paste">
      <ComposerFiles v-if="input.files.length" :files="input.files" editable @remove="input.files.splice($event,1)" />
      <textarea id="dialogue-draft" ref="composer" v-model="input.text" rows="2" :maxlength="byteLimit" aria-label="给大肥鱼的消息" placeholder="给大肥鱼发消息" @keydown.enter="enter"></textarea>
      <div class="compose-tools" role="group" aria-label="聊天工具">
        <input ref="imagePicker" type="file" hidden multiple accept="image/png,image/jpeg,image/webp,image/gif" @change="picked($event,true)">
        <input ref="filePicker" type="file" hidden multiple @change="picked($event,false)">
        <ComposerTool id="compose-image" icon="image" label="添加图片" @activate="imagePicker?.click()" />
        <ComposerTool id="compose-file" icon="file" label="添加附件" @activate="filePicker?.click()" />
        <ComposerTool id="dialogue-clear" icon="clear" label="重置上下文" :disabled="!canClear" @activate="askClear" />
        <ComposerTool id="dialogue-send" primary :icon="primaryIcon" :label="primaryLabel" :intent="[primaryIcon,destination,lastTurn?.session,lastTurn?.turn].join('/')"
          :disabled="primaryIcon==='stop' ? !canStop || readingFiles>0 : !canSend" @activate="primaryIcon==='stop' ? stop() : send()" />
      </div>
      <output v-if="readingFiles || tooLong || connectionNotice || notice || routeBlocked" aria-live="polite">{{ readingFiles ? '正在读取附件…' : tooLong ? '消息与附件合计超过 1 MiB，请移除附件或缩短正文。' : connectionNotice || notice || routeBlocked }}</output>
    </form>
    <dialog ref="clearDialog" class="clear-dialog" aria-labelledby="clear-title" @close="clearTarget = undefined">
      <h2 id="clear-title">重置当前对话上下文？</h2>
      <p>下一次发送将使用新的对话上下文。已保存的聊天记录仍可查阅。<template v-if="draft">输入框里的草稿会保留。</template><template v-if="queue.length">{{ queue.length }} 条待发消息也会保留。</template></p>
      <div class="dialog-actions">
        <button class="quiet-action" type="button" autofocus @click="clearDialog?.close()">继续当前对话</button>
        <button id="dialogue-confirm-clear" class="primary-action" type="button" @click="confirmClear">确认重置</button>
      </div>
    </dialog>
  </ManagementShell>
  <dialog ref="shutdownDialog" class="clear-dialog" aria-labelledby="host-stop-title">
    <h2 id="host-stop-title">退出大肥鱼？</h2>
    <p>所有管理窗口都会断开，正在进行的任务将开始收尾。</p>
    <div class="dialog-actions"><button id="host-stay" type="button" class="quiet-action" autofocus @click="shutdownDialog?.close()">继续运行</button>
      <button id="host-confirm-stop" type="button" class="primary-action" @click="stopHost">确认退出</button></div>
  </dialog>
</template>

<style src="./main-panel.css"></style>
