import { shallowRef } from 'vue';
import type { StoredMessage } from './message-history';

const maxRecords = 144, maxTextBytes = 4 * 1024 * 1024;
const encoder = new TextEncoder();

// 同一原件只缓存一份正文；有序行供显示窗口切片，尚未翻到的回执单独等候归并。
export function historyCache() {
  const rows = shallowRef<StoredMessage[]>([]);
  const records = new Map<string, { row: StoredMessage; bytes: number }>();
  const detached = new Set<string>();
  let bytes = 0;

  // 依据消息号二分定位当前缓存，保留同文异号消息。
  function position(id: string): number {
    const target = BigInt(id), list = rows.value;
    let lo = 0, hi = list.length;
    while (lo < hi) {
      const mid = Math.floor((lo + hi) / 2);
      if (BigInt(list[mid].message) < target) lo = mid + 1; else hi = mid;
    }
    return lo;
  }
  // 收取较新回执；相同正文沿用已有的字节计量。
  function retain(row: StoredMessage): StoredMessage {
    const previous = records.get(row.message);
    if (previous && BigInt(row.revision) <= BigInt(previous.row.revision)) return previous.row;
    const size = previous?.row.text === row.text ? previous.bytes : encoder.encode(row.text).byteLength;
    if (!previous) detached.add(row.message);
    bytes += size - (previous?.bytes ?? 0);
    records.set(row.message, { row, bytes: size });
    return row;
  }
  // 将原件并入连续的阅读区，已存在的行只更新修订。
  function show(row: StoredMessage): void {
    const index = position(row.message);
    if (rows.value[index]?.message === row.message) rows.value[index] = row;
    else rows.value.splice(index, 0, row);
    detached.delete(row.message);
  }
  // 优先释放离开阅读区的回执，再从翻页方向的反端释放正文；单条超大原件可独占。
  function trim(keepOlder: boolean, protectFrom?: string) {
    let older = false, newer = false, watermark = 0n;
    while (records.size > maxRecords || bytes > maxTextBytes) {
      let id = detached.values().next().value;
      if (id === undefined) {
        if (rows.value.length <= 1) break;
        const removeTail = keepOlder || rows.value[0].message === protectFrom;
        id = (removeTail ? rows.value.pop() : rows.value.shift())!.message;
        if (removeTail) newer = true; else older = true;
      }
      const entry = records.get(id)!;
      const revision = BigInt(entry.row.revision);
      if (revision > watermark) watermark = revision;
      bytes -= entry.bytes; records.delete(id); detached.delete(id);
    }
    return { older, newer, watermark };
  }
  // 更换逻辑会话或重新定位时释放旧范围。
  function clear(): void {
    records.clear(); detached.clear(); bytes = 0; rows.value = [];
  }
  return { rows, retain, show, trim, clear,
    // 查找仍驻留的最新原件，已淘汰的编号由分页重新取得。
    get(id: string) { return records.get(id)?.row; },
  };
}
