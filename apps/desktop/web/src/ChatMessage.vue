<script setup lang="ts">
import { computed } from 'vue';
import ChatAvatar from './ChatAvatar.vue';
import ComposerFiles from './ComposerFiles.vue';
import { unpackInput } from './composer-input';
import MessageTime from './MessageTime.vue';
import MessageBody from './MessageBody.vue';
import type { StoredMessage } from './message-history';
import type { frameUpdates } from './frame-updates';
const props = defineProps<{ sender: string; text: string; record?: StoredMessage; image?: string; label?: string; frames: ReturnType<typeof frameUpdates> }>();
const content = computed(() => props.sender === 'user' ? unpackInput(props.text) : {text:props.text, files:[]});
</script>

<template>
  <div class="message" :class="sender === 'user' ? 'outgoing' : 'incoming'" :data-stored-message="record?.message">
    <ChatAvatar :sender="sender" :image="image" />
    <div class="message-content">
      <div v-if="record || label || sender !== 'user'" class="message-meta">
        <b v-if="label || sender !== 'user'">{{ label || (sender === 'host' ? '本体回执' : '大肥鱼') }}</b>
        <MessageTime :record="record" />
      </div>
      <ComposerFiles v-if="content.files.length" :files="content.files" />
      <MessageBody v-if="content.text || !content.files.length" :text="content.text" :frames="frames" bubble />
      <slot />
    </div>
  </div>
</template>
