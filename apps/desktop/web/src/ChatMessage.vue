<script setup lang="ts">
import ChatAvatar from './ChatAvatar.vue';
import MessageTime from './MessageTime.vue';
import MessageBody from './MessageBody.vue';
import type { StoredMessage } from './message-history';
import type { frameUpdates } from './frame-updates';
defineProps<{ sender: string; text: string; record?: StoredMessage; image?: string; label?: string; frames: ReturnType<typeof frameUpdates> }>();
</script>

<template>
  <div class="message" :class="sender === 'user' ? 'outgoing' : 'incoming'" :data-stored-message="record?.message">
    <ChatAvatar :sender="sender" :image="image" />
    <div class="message-content">
      <div v-if="record || label || sender !== 'user'" class="message-meta">
        <b v-if="label || sender !== 'user'">{{ label || (sender === 'host' ? '本体回执' : '大肥鱼') }}</b>
        <MessageTime :record="record" />
      </div>
      <MessageBody :text="text" :frames="frames" bubble />
      <slot />
    </div>
  </div>
</template>
