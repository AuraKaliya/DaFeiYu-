<script setup lang="ts">
import { fileSize, type InputFile } from './composer-input';
defineProps<{ files: InputFile[]; editable?: boolean }>();
defineEmits<{ remove: [index: number] }>();
</script>
<template>
  <ul class="composer-files" aria-label="附件">
    <li v-for="(file,index) in files" :key="index">
      <img v-if="file.kind==='image'" :src="'data:'+file.mime+';base64,'+file.data" :alt="file.name">
      <svg v-else viewBox="0 0 24 24" aria-hidden="true" fill="none" stroke="currentColor" stroke-width="1.6"><path d="M6 3h8l4 4v14H6z M14 3v5h4 M9 12h6 M9 15h6"/></svg>
      <span><strong>{{ file.name }}</strong><small>{{ fileSize(file.size) }}</small></span>
      <button v-if="editable" type="button" :aria-label="'移除 '+file.name" @click="$emit('remove',index)">×</button>
    </li>
  </ul>
</template>
<style scoped>
.composer-files { display:flex; flex-wrap:wrap; gap:6px; list-style:none; margin:0; padding:0; min-width:0 }
.composer-files li { display:flex; align-items:center; gap:7px; max-width:100%; min-width:0; border:1px solid #cdd8d0; border-radius:10px; padding:4px 7px; background:#f5f8f6 }
.composer-files img { width:42px; height:42px; border-radius:6px; object-fit:cover }
.composer-files svg { width:24px; height:28px; color:#48645b; flex:none }
.composer-files span { min-width:0 }
.composer-files strong,.composer-files small { display:block; font-size:12px; overflow:hidden; text-overflow:ellipsis; white-space:nowrap; max-width:20ch }
.composer-files small { color:var(--muted); font-size:11px }
.composer-files button { width:26px; height:26px; border:0; border-radius:50%; background:transparent; color:#385548; font-size:18px }
.composer-files button:hover { background:#dfe7e2 }
</style>
