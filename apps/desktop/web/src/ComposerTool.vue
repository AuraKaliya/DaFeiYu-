<script setup lang="ts">
export type ToolIcon = 'image' | 'file' | 'clear' | 'send' | 'stop' | 'push';
const props=defineProps<{ id: string; icon: ToolIcon; label: string; disabled?: boolean; primary?: boolean; intent?: string }>();
const emit=defineEmits<{ activate: [] }>();
let pressed: string | undefined;
// 只执行按下时看到的动作，发送后紧接的双击不会误停新回合。
function activate(event: MouseEvent): void {
  const matches=event.detail===0 || (event.detail===1 && pressed===(props.intent ?? props.icon));
  pressed=undefined;
  if (matches && !props.disabled) emit('activate');
}
</script>

<template>
  <span class="composer-tool" :class="{ primary }">
    <button :id="id" type="button" :data-action="icon" :aria-label="label" :disabled="disabled"
      @pointerdown="pressed=intent ?? icon" @pointercancel="pressed=undefined" @click="activate">
      <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true">
        <template v-if="icon === 'image'"><rect x="3" y="4" width="18" height="16" rx="3"/><circle cx="8.5" cy="9" r="1"/><path d="m4 17 5-5 4 4 3-3 4 4"/></template>
        <path v-else-if="icon === 'file'" d="m9 13 6.5-6.5a2 2 0 0 1 3 3l-8 8a4 4 0 1 1-5.7-5.6l9-9"/>
        <path v-else-if="icon === 'clear'" d="M4 9a8 8 0 1 1-.1 6M4 4v5h5"/>
        <rect v-else-if="icon === 'stop'" x="6.5" y="6.5" width="11" height="11" rx="2" fill="currentColor" stroke="none"/>
        <path v-else-if="icon === 'push'" d="M5 18h4a6 6 0 0 0 6-6V5m-5 5 5-5 5 5"/>
        <path v-else d="M12 19V5m-6 6 6-6 6 6"/>
      </svg>
    </button>
    <span class="tool-tip" aria-hidden="true">{{ label }}</span>
  </span>
</template>

<style scoped>
.composer-tool { position: relative; display: inline-flex; flex: none }
.composer-tool button { position: relative; display: grid; place-items: center; width: 36px; height: 36px; padding: 0; border: 0; border-radius: 9px; background: #4b655c; color: white; cursor: pointer }
.composer-tool svg { width: 19px; height: 19px; pointer-events: none }
.composer-tool.primary { margin-inline-start: auto }
.primary button { background: #285a49; border-radius: 50% }
.composer-tool button:disabled { background: #788780; cursor: default }
.composer-tool button::after { content: ''; position: absolute; inset: 3px; opacity: 0; pointer-events: none;
  --h: linear-gradient(currentColor,currentColor) 0 0 / 6px 1px; --v: linear-gradient(currentColor,currentColor) 0 0 / 1px 6px;
  background: var(--h),var(--v),linear-gradient(currentColor,currentColor) right top/6px 1px,linear-gradient(currentColor,currentColor) right top/1px 6px,linear-gradient(currentColor,currentColor) left bottom/6px 1px,linear-gradient(currentColor,currentColor) left bottom/1px 6px,linear-gradient(currentColor,currentColor) right bottom/6px 1px,linear-gradient(currentColor,currentColor) right bottom/1px 6px; background-repeat:no-repeat }
.composer-tool button:is(:hover,:focus-visible):enabled::after { opacity: .9 }
.primary button::after { inset: 6px }
.composer-tool button:active:enabled { background: #203f34 }
.tool-tip { position: absolute; z-index: 5; bottom: calc(100% + 7px); inset-inline-start: 0; width: max-content; max-width: min(230px,70vw); border-radius: 6px; background: #263c32; color: white; padding: 4px 8px; font-size: 12px; line-height: 1.5; pointer-events: none; visibility: hidden }
.primary .tool-tip { inset-inline-start: auto; inset-inline-end: 0 }
.composer-tool:is(:hover,:focus-within) .tool-tip { visibility: visible }
</style>
