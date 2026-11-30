<script setup lang="ts">
import { computed, ref } from 'vue';
const groups = [
  { title: '用户设置', items: [{ id: 'avatar', name: '头像', icon: '\uE77B' }, { id: 'chat', name: '聊天', icon: '\uE8BD' }] },
  { title: '应用设置', items: [{ id: 'model', name: '模型连接', icon: '\uE968' }, { id: 'runtime', name: '后台与日志', icon: '\uE9D9' }] },
  { title: '扩展', items: [{ id: 'plugins', name: '插件管理', icon: '\uE74C' }] },
] as const;
type Page = typeof groups[number]['items'][number]['id'];
const page = ref<Page>('model'), search = ref('');
const visible = computed(() => groups.map(group => ({ ...group, items: group.items.filter(item =>
  (group.title + item.name).includes(search.value.trim())) })).filter(group => group.items.length));
</script>

<template>
  <div class="settings-layout">
    <nav class="settings-nav" aria-label="设置分类">
      <h2 id="settings-title">设置</h2>
      <input v-model="search" class="settings-search" type="search" placeholder="搜索设置" aria-label="搜索设置">
      <div class="settings-links">
        <section v-for="group in visible" :key="group.title">
          <h3>{{ group.title }}</h3>
          <button v-for="item in group.items" :id="'settings-' + item.id" :key="item.id" type="button"
            :aria-current="page === item.id ? 'page' : undefined" @click="page = item.id">
            <span aria-hidden="true">{{ item.icon }}</span>{{ item.name }}
          </button>
        </section>
        <p v-if="!visible.length" class="source-note">没有匹配的设置</p>
      </div>
      <select v-model="page" class="settings-select" aria-label="选择设置页面">
        <optgroup v-for="group in groups" :key="group.title" :label="group.title">
          <option v-for="item in group.items" :key="item.id" :value="item.id">{{ item.name }}</option>
        </optgroup>
      </select>
    </nav>
    <div class="settings-detail" tabindex="-1">
      <div class="settings-content"><slot :page="page" /></div>
    </div>
  </div>
</template>

<style scoped>
.settings-layout { height: 100%; display: grid; grid-template-columns: clamp(158px, 21vw, 242px) minmax(0, 1fr); background: var(--paper) }
.settings-nav { min-width: 0; overflow: auto; padding: 22px 12px; background: #f2f5f3; border-right: 1px solid var(--line) }
.settings-nav h2 { font-size: 18px; margin: 0 8px 16px }
.settings-search, .settings-select { width: 100%; padding: 8px 12px; border: 1px solid #cbd5cf; border-radius: 9px; color: var(--ink); font: inherit; background: var(--paper) }
.settings-links section { margin-top: 22px }
.settings-links h3 { margin: 4px 10px 6px; color: var(--muted); font-size: 12px; font-weight: 600 }
.settings-links button { display: flex; width: 100%; gap: 10px; align-items: center; border: 0; border-radius: 7px; background: transparent; color: var(--ink); padding: 8px 10px; text-align: left; font-size: 14px }
.settings-links button span { font: 15px "Segoe Fluent Icons","Segoe MDL2 Assets",sans-serif }
.settings-links button:hover { background: #e7eee9 }
.settings-links button[aria-current] { background: #dae8df; color: #20533f; font-weight: 600 }
.settings-detail { overflow: auto; min-width: 0; scrollbar-gutter: stable; padding: clamp(20px, 4vw, 54px) }
.settings-content { width: min(100%, 760px); margin-inline: auto }
.settings-select { display: none }
@media (max-width: 680px) {
  .settings-layout { grid-template: auto minmax(0,1fr) / minmax(0,1fr) }
  .settings-nav { display: flex; align-items: center; gap: 12px; padding: 10px; border-right: 0; border-bottom: 1px solid var(--line) }
  .settings-nav h2 { margin: 0; flex: none; font-size: 16px }
  .settings-search, .settings-links { display: none }
  .settings-select { display: block }
  .settings-detail { padding: 16px 12px }
}
</style>
