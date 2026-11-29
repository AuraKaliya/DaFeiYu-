<script setup lang="ts">
import { computed, ref } from 'vue';
import { memoryRevocationLabel, messageDeliveryLabel, type StoredMessage } from './message-history';

const props = defineProps<{ record?: StoredMessage; liveLabel?: string;
  lookup: (source: string, submission: string, consume: (row: StoredMessage | null | undefined) => void) => void }>();
const state = computed(() => props.record ? String(props.record.receipt.state) : undefined);
const checking = ref(false), feedback = ref('');
const label = computed(() => props.liveLabel ?? (props.record ? messageDeliveryLabel(props.record) : ''));
const revocation = computed(() => props.record ? memoryRevocationLabel(props.record.receipt) : '');

// 按数据库原始来源与提交身份复查，只有读回同一持久号才更新核对提示。
function recheck(): void {
  if (checking.value || !props.record) return;
  checking.value = true; feedback.value = '';
  const original = props.record;
  props.lookup(original.source, original.submission, row => {
    checking.value = false;
    if (!row || row.message !== original.message) feedback.value = '暂未查回原回执';
    else if (row.receipt.state === original.receipt.state)
      feedback.value = memoryRevocationLabel(row.receipt) ? '已核对，原消息的投递结果仍未知' : '已核对，结果仍未知';
  });
}
</script>

<template>
  <div v-if="label || revocation" class="input-receipt" :data-receipt="state">
    <span v-if="revocation">{{ revocation }}</span>
    <span v-if="label">{{ label }}</span>
    <slot v-if="record && !revocation" />
    <template v-if="label === '投递结果待核对'">
      <button type="button" :disabled="checking" @click="recheck">{{ checking ? '正在核对…' : '复查原回执' }}</button>
      <span v-if="feedback" role="status">{{ feedback }}</span>
    </template>
  </div>
</template>
