<script setup lang="ts">
import AvatarCard from './AvatarCard.vue';
import type { useAvatar } from './profile-avatar';
defineProps<{ user: ReturnType<typeof useAvatar>; assistant: ReturnType<typeof useAvatar>; profile: string }>();
</script>

<template>
  <section aria-labelledby="avatar-title" class="avatar-page">
    <h3 id="avatar-title">头像</h3>
    <p class="source-note">分别设置你和大肥鱼在聊天中使用的头像。</p>
    <div class="avatar-grid">
      <AvatarCard owner="user" title="用户头像" :avatar="user" :profile="profile" />
      <AvatarCard owner="assistant" title="大肥鱼头像" :avatar="assistant" :profile="profile" />
    </div>
    <p class="image-formats">支持 PNG、JPEG、WebP，最大 8 MiB。图片将居中裁为正方形。</p>
  </section>
</template>

<style scoped>
.avatar-page h3 { margin: 0; font-size: 25px; font-weight: 650 }
.avatar-page > .source-note { margin: 7px 0 22px }
.avatar-grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(min(100%, 232px), 1fr)); gap: 16px; align-items: start }
.image-formats { margin: 13px 1px; color: var(--muted); font-size: 12px; line-height: 1.55 }
</style>
