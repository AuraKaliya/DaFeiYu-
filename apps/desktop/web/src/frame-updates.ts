import { shallowRef, triggerRef } from 'vue';

// 每份工作一次处理一行，余量留给下一轮；同一帧只发布一次视图。
interface FrameWork { edit(): boolean; publish(): void }

// 历史、活动回合和待发队列共用真实绘制预算，按轮次交替取得一行的编辑机会。
// 步骤：登记待编辑的视图 → 按行数和经过时间推进 → 批量发布 → 余量续到下一帧。
export function frameUpdates() {
  const jobs = new Set<FrameWork>(), idle = new Set<() => void>();
  let frame: number | undefined, drawing = false;
  // 即使只有一条大消息也可前进，其余任务等到浏览器下一次重新绘制。
  function draw(): void {
    frame = undefined; drawing = true;
    const start = performance.now(), changed = new Set<FrameWork>();
    for (let count = 0; count < 6 && (!count || performance.now() - start < 4); ++count) {
      const next = jobs.values().next();
      if (next.done) break;
      const job = next.value;
      jobs.delete(job);
      if (job.edit()) jobs.add(job);
      changed.add(job);
    }
    for (const job of changed) job.publish();
    drawing = false;
    if (!jobs.size) {
      const ready = Array.from(idle); idle.clear();
      for (const callback of ready) callback();
    }
    schedule();
  }
  // 多个投递共用一个浏览器回调，隐藏窗口恢复后接续原编辑进度。
  function schedule(): void {
    if (!drawing && jobs.size && frame === undefined) frame = window.requestAnimationFrame(draw);
  }
  return {
    // 登记仍有数据需要呈现的视图。
    add(job: FrameWork) { jobs.add(job); schedule(); },
    // 丢弃该视图尚未应用的编辑，保留其他请求的帧。
    cancel(job: FrameWork) {
      jobs.delete(job);
      if (!jobs.size && frame !== undefined) { window.cancelAnimationFrame(frame); frame = undefined; }
    },
    // 积压消退时主动唤醒分页；即使每次宿主轮询都会触发重绘，也能取得新页。
    onIdle(callback: () => void) { idle.add(callback); },
    // 断连和关闭后取消等待，迟到的旧任务不得替原窗口继续请求。
    cancelIdle(callback: () => void) { idle.delete(callback); },
    // 后续分页在所有已有视图编辑释放预算后继续。
    get busy() { return jobs.size > 0; },
  };
}

// 对可替换的宿主快照按原身份编辑，保留已开始的一批和最新的一批，命令及回执另行结算。
// 步骤：收取最新版本 → 逐行插入、更新或移除 → 发布本帧变化 → 接续期间更新的快照。
export function frameList<T>(frames: ReturnType<typeof frameUpdates>, key: (row: T) => string, same: (a: T, b: T) => boolean = Object.is) {
  const rows = shallowRef<T[]>([]);
  let target: readonly T[] | undefined, latest: readonly T[] | undefined, index = 0;
  let targetKeys = new Set<string>(), changed = false, pruning = false, paused = false;
  // 换目标时仅为当前有界显示窗口建立身份表。
  function begin(next?: readonly T[]): void {
    target = next; targetKeys = new Set(next?.map(key)); index = 0; pruning = Boolean(next);
  }
  const work = {
    // 跳过未变化的前缀，只编辑一个稳定身份；先移除可替换的旧行，避免翻窗时 DOM 成倍增长。
    edit(): boolean {
      if (!target) return false;
      const list = rows.value;
      if (pruning) {
        const obsolete = list.findIndex(item => !targetKeys.has(key(item)));
        if (obsolete >= 0 && (list.length > 1 || !target.length)) {
          list.splice(obsolete, 1); changed = true;
          return true;
        }
        pruning = false;
      }
      while (index < target.length && index < list.length && same(list[index], target[index])) ++index;
      if (index < target.length) {
        const row = target[index], id = key(row);
        if (index < list.length && key(list[index]) === id) list[index] = row;
        else {
          let old = list.findIndex((item, at) => at >= index && key(item) === id);
          if (old < 0) old = list.findIndex((item, at) => at >= index && !targetKeys.has(key(item)));
          if (old >= 0) list.splice(old, 1);
          list.splice(index, 0, row);
        }
        ++index; changed = true;
      } else if (list.length > target.length) { list.pop(); changed = true; }
      if (index === target.length && list.length === target.length) {
        begin(latest); latest = undefined;
      }
      return target !== undefined;
    },
    // 每帧只向 Vue 发布一次控制视图的增量。
    publish() { if (changed) triggerRef(rows); changed = false; },
  };
  return {
    rows,
    // 接纳新快照，在当前批次结束时采用最近一次完整版本。
    replace(next: readonly T[]) {
      if (paused) { latest = undefined; begin(next); return; }
      if (target) latest = next; else begin(next);
      frames.add(work);
    },
    // 选区占用当前文本节点时保留 DOM，后台仍可交付最新快照。
    pause() { paused = true; frames.cancel(work); },
    // 解除选区后继续按原有帧预算编辑。
    resume() { if (paused && target) frames.add(work); paused = false; },
    // 页面卸载后释放待绘制的宿主快照。
    close() { frames.cancel(work); begin(); latest = undefined; },
  };
}
