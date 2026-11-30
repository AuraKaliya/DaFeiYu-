<script setup lang="ts">
import whaleGirl from './assets/whale-girl.png';
defineProps<{ sender: string; image?: string }>();
</script>

<template>
  <span class="chat-avatar" :data-owner="sender" aria-hidden="true">
    <img v-if="sender !== 'host' && image" :src="image" alt="">
    <img v-else-if="sender === 'assistant'" class="fish-mark" :src="whaleGirl" alt="">
    <span v-else-if="sender === 'user'" class="avatar-glyph">&#xE77B;</span>
    <span v-else-if="sender === 'host'" class="avatar-glyph">&#xE713;</span>
  </span>
</template>

<style scoped>
.chat-avatar { width: var(--avatar-size, 32px); height: var(--avatar-size, 32px); flex: none; display: inline-grid; place-items: center; overflow: hidden; border-radius: 32%; background: #daece3; color: #29664f; font-weight: 650 }
.chat-avatar[data-owner=user] { background: #deebf4; color: #476781 }
.chat-avatar[data-owner=host] { background: #eceeea; color: #546259 }
.chat-avatar[data-owner=assistant] { background: #e9effa }
.chat-avatar img { display: block; width: 100%; height: 100%; object-fit: cover }
.chat-avatar .fish-mark { object-fit: contain }
.avatar-glyph { font: calc(var(--avatar-size, 32px) * .49)/1 "Segoe Fluent Icons", "Segoe MDL2 Assets", sans-serif }
</style>
