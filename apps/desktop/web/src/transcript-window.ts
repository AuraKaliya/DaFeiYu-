import { computed, ref, type ShallowRef } from 'vue';
import type { StoredMessage } from './message-history';

const visibleCount = 72, stride = 24;

// 在已读的有序档案中二分定位原件，每次只切出三个页面供时间线与 DOM 使用。
// 步骤：确定当前上界 → 截取相邻记录 → 按需向前、向后或按原件号定位。
export function transcriptWindow(rows: ShallowRef<StoredMessage[]>) {
  const through = ref<string>();
  // 返回不大于指定持久号的记录数，消息号中的空洞无需补齐。
  function endAt(id: string): number {
    const target = BigInt(id), data = rows.value;
    let low = 0, high = data.length;
    while (low < high) {
      const middle = Math.floor((low + high) / 2);
      if (BigInt(data[middle].message) <= target) low = middle + 1;
      else high = middle;
    }
    return low;
  }
  const view = computed(() => {
    const data = rows.value, end = through.value ? endAt(through.value) : data.length;
    const start = Math.max(0, end - visibleCount);
    return { start, end, rows: data.slice(start, end), newer: end < data.length };
  });
  return {
    view,
    // 用户阅读旧消息时固定末端的原件号，新到消息留到返回最新位置时显示。
    pin() { through.value ??= view.value.rows.at(-1)?.message; },
    // 即使已读数不足一屏，也须尊重用户主动固定的阅读位置。
    get pinned() { return through.value !== undefined; },
    // 优先使用已读缓存；在最旧边界预留一页窗口并请求下一份持久分页。
    earlier(fetch: () => void) {
      const {start, end} = view.value;
      if (start) through.value = rows.value[end - Math.min(stride, start) - 1].message;
      else {
        if (end > visibleCount - stride) through.value = rows.value[visibleCount - stride - 1].message;
        fetch();
      }
    },
    // 以一页的步长回看较新记录，追上档案末尾时恢复自动跟随。
    newer() {
      const next = Math.min(rows.value.length, view.value.end + stride);
      through.value = next < rows.value.length ? rows.value[next - 1].message : undefined;
    },
    // 返回最新提交，或在逻辑会话变更后清除原会话的显示边界。
    latest() { through.value = undefined; },
    // 重新加载后将已取得的原件移入窗口，中间行用于恢复原来的像素偏移。
    reveal(id: string): boolean {
      const at = endAt(id) - 1;
      if (at < 0 || rows.value[at].message !== id) return false;
      if (at < view.value.start || at >= view.value.end) {
        const end = Math.min(rows.value.length, at + stride + 1);
        through.value = end < rows.value.length ? rows.value[end - 1].message : undefined;
      }
      return true;
    },
  };
}
