<script setup lang="ts">
import { computed, onUnmounted, ref, shallowRef, triggerRef, watch } from 'vue';
import type { frameUpdates } from './frame-updates';
import { nextMessageBlock } from './message-block';

const props = defineProps<{ text: string; frames: ReturnType<typeof frameUpdates>; compact?: boolean; bubble?: boolean }>();
const first = computed(() => nextMessageBlock(props.text, 0));
const extra = shallowRef<string[]>([]), expanded = ref(false), feedback = ref('');
let offset = 0;
const work = {
  // 每次接纳一块，在发布前退出本帧的轮转队列。
  edit() {
    const block = nextMessageBlock(props.text, offset);
    extra.value.push(block);
    offset += block.length;
    return false;
  },
  // 让已排队的其他视图先推进，本消息的下一块最早在下一帧出现。
  publish() {
    triggerRef(extra);
    if (offset < props.text.length) props.frames.add(work);
  },
};
// 收起或更换正文时取消旧任务，并释放已展开的文本块。
function collapse(): void {
  props.frames.cancel(work);
  expanded.value = false; extra.value = []; feedback.value = '';
}
// 用户主动展开后沿共享帧预算逐块追加，首块节点和选区保留原位。
function toggle(): void {
  if (expanded.value) { collapse(); return; }
  expanded.value = true; offset = first.value.length; props.frames.add(work);
}
// 只在用户点击时复制完整原文，向当前消息反馈实际写入结果。
async function copyAll(): Promise<void> {
  const source = props.text;
  try {
    await navigator.clipboard.writeText(source);
    if (source === props.text) feedback.value = '已复制全文';
  } catch { if (source === props.text) feedback.value = '复制失败，可展开后选择正文'; }
}
watch(() => props.text, collapse, { flush: 'sync' });
onUnmounted(() => props.frames.cancel(work));
</script>

<template>
  <div v-if="bubble && first.length === text.length" class="message-bubble"><p>{{ text }}</p></div>
  <component :is="compact ? 'span' : 'p'" v-else-if="first.length === text.length">{{ text }}</component>
  <div v-else class="long-message">
    <div :class="{ 'message-bubble': bubble }"><p class="message-blocks"><span>{{ first }}</span><span v-for="(block, i) in extra" :key="i">{{ block }}</span></p></div>
    <div class="body-actions">
      <button type="button" :aria-expanded="expanded" @click="toggle">{{ expanded ? '收起正文' : '展开全文' }}</button>
      <button type="button" @click="copyAll">复制全文</button>
      <small role="status">{{ feedback }}</small>
    </div>
  </div>
</template>

<style scoped>
.long-message { min-width: 0; white-space: pre-wrap; overflow-wrap: anywhere }
.message-blocks { margin: 0 }
.message-blocks > span { display: block; padding: 0 }
.body-actions { display: flex; align-items: baseline; flex-wrap: wrap; gap: 8px; margin-top: 4px }
.body-actions button { color: var(--accent); background: transparent; border: 0; padding: 2px; cursor: pointer }
</style>
