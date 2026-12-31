<script setup lang="ts">
import DriveSecurity from './DriveSecurity.vue'
import DriveProducts from './DriveProducts.vue'
import { ref, onMounted } from 'vue'
import { request, date, ApiError } from './api'

type ThemeConfig = {
  darkLocked: boolean
  accentLight: string
  accentDark: string
  accentEndLight: string
  accentEndDark: string
  highlight: string
  lightBg: string
  darkBg: string
  deep: string
  motif: string
  iconPack: number
  pack?: {
    id?: string
    version?: number
    hash?: string
  }
}

type SuiteRow = {
  id: number
  name: string
  tagline: string
  badge: string
  bundlePrice: number
  piecePrices: number[]
  pieceNames: string[]
  wallpaperUrl: string
  status: number
  sortOrder: number
  updatedMs: number
  theme: Partial<ThemeConfig>
}

type ScannedPack = {
  packId: string
  version: number
  suggestedSuiteId: number
  matchedSuiteId: number
  name: string
  tagline: string
  badge: string
  bundlePrice: number
  sortOrder: number
  wallpaperUrl: string
  wallpaperRel: string
  packHash: string
  syncState: 'new' | 'updateAvailable' | 'synced'
  error: string
  totalBytes: number
  fileCount: number
  iconCount: number
  particleCount: number
  ornamentCount: number
  piecePrices: number[]
  pieceNames: string[]
  theme: Partial<ThemeConfig>
}

type EffectRow = {
  id: string
  title: string
  subtitle: string
  badge: string
  category: 'epic' | 'funny'
  price: number
  status: number
  sortOrder: number
  updatedMs: number
  config?: {
    emoji?: string
    pack?: {
      id?: string
      version?: number
      hash?: string
    }
  }
}

type ScannedEffectPack = {
  packId: string
  effectId: string
  version: number
  title: string
  tokenName: string
  subtitle: string
  badge: string
  category: 'epic' | 'funny'
  scene: string
  emoji: string
  price: number
  sortOrder: number
  thumbRel: string
  heroRel: string
  animRel: string
  packHash: string
  syncState: 'new' | 'updateAvailable' | 'synced'
  error: string
  totalBytes: number
  fileCount: number
  particleCount: number
}

const effectEmojis: Record<string, string> = {
  dragon: '🐉',
  coins: '💰',
  butterfly: '🦋',
  thunder: '⚡',
  aurora: '❄️',
  tomato: '🍅',
  poop: '💩',
  hammer: '🔨',
  kiss: '💋',
}

const emit = defineEmits<{ failed: [e: unknown] }>()

const activeTab = ref<'suites' | 'effects' | 'drive' | 'security'>('suites')
const suites = ref<SuiteRow[]>([])
const effects = ref<EffectRow[]>([])
const packs = ref<ScannedPack[]>([])
const packDir = ref('')
const previews = ref<Record<string, string>>({})
const effectPacks = ref<ScannedEffectPack[]>([])
const effectPackDir = ref('')
const effectPreviews = ref<Record<string, string>>({})
const loading = ref(false)
const scanning = ref(false)
const scanningEffects = ref(false)
const saving = ref(false)
const error = ref('')
const notice = ref('')
const editing = ref(false)
const editingEffect = ref(false)
const effectForm = ref<EffectRow>({
  id: '',
  title: '',
  subtitle: '',
  badge: '',
  category: 'epic',
  price: 98,
  status: 1,
  sortOrder: 100,
  updatedMs: 0,
})

const motifOptions = [
  { value: 'oceanBubbles', label: '浅海气泡（波光上升）' },
  { value: 'cosmicStars', label: '深空星尘（闪烁流星）' },
  { value: 'sakuraPetals', label: '浪漫落樱（花瓣飘旋）' },
  { value: 'quantumOrbit', label: '全息雷达（量子扫描）' },
  { value: 'silverAurora', label: '晨曦星尘（银蓝光束）' },
  { value: 'summerForest', label: '夏森绿林（丁达尔光束与萤火）' },
  { value: 'youthfulPrism', label: '初夏绮梦（幻彩蝴蝶与光斑）' },
  { value: 'none', label: '纯玉璃流光（无粒子）' },
]

const iconPackOptions = [
  { value: 1, label: '浅海鲸歌图标包（海洋/珍珠/船舵）' },
  { value: 2, label: '星环漫游图标包（土星/星座/四芒星）' },
  { value: 3, label: '樱糖云梦图标包（樱花/云朵/蝴蝶结）' },
  { value: 4, label: '苍穹跃迁图标包（空间站/宇航/雷达）' },
  { value: 5, label: '星海晨曦图标包（太阳帆/推进器/白银星舰）' },
  { value: 6, label: '夏森幽语图标包（森林绿叶/露珠/萤火）' },
  { value: 7, label: '初夏绮梦图标包（彩蝶/花冠/星纱）' },
]

function emptyForm() {
  return {
    suiteId: 0,
    name: '',
    tagline: '',
    badge: '全新首发',
    bundlePrice: 688,
    piecePrices: [218, 168, 128, 138, 108],
    pieceNames: ['专属配色', '专属壁纸', '专属气泡', '专属头像框', '专属特效'],
    wallpaperUrl: '',
    status: 1,
    sortOrder: 60,
    theme: {
      darkLocked: false,
      accentLight: '#0284C7',
      accentDark: '#38E8FF',
      accentEndLight: '#06B6D4',
      accentEndDark: '#3B82F6',
      highlight: '#A5F3FC',
      lightBg: '#E6F4FA',
      darkBg: '#060D1A',
      deep: '#052138',
      motif: 'quantumOrbit',
      iconPack: 4,
    } as ThemeConfig,
  }
}

const form = ref(emptyForm())

function handleErr(e: unknown) {
  if (e instanceof ApiError && e.status === 401) emit('failed', e)
  error.value = e instanceof ApiError ? e.message : '请求失败，请检查管理服务连接'
}

function formatSize(bytes: number): string {
  if (!bytes) return '0 KB'
  if (bytes < 1024 * 1024) return `${Math.max(1, Math.round(bytes / 1024))} KB`
  return `${(bytes / (1024 * 1024)).toFixed(2)} MB`
}

async function loadPreview(packId: string) {
  if (previews.value[packId]) return
  try {
    const res = await request<{ dataUrl?: string }>('points', { op: 'packPreview', packId })
    if (res.dataUrl) previews.value = { ...previews.value, [packId]: res.dataUrl }
  } catch {
    // Preview is optional
  }
}

async function scanPacks(showMsg = false) {
  if (scanning.value) return
  scanning.value = true
  error.value = ''
  try {
    const res = await request<{ packDir?: string; packs?: ScannedPack[] }>('points', {
      op: 'packScan',
    })
    packDir.value = res.packDir || ''
    packs.value = res.packs || []
    for (const p of packs.value) {
      if (!p.error && p.wallpaperRel) void loadPreview(p.packId)
    }
    if (showMsg) {
      notice.value = packs.value.length
        ? `已扫描目录，共识别 ${packs.value.length} 个主题资源包`
        : '目录扫描完成，暂未发现新主题包（将主题包文件夹复制到上方目录即可识别）'
    }
  } catch (e) {
    handleErr(e)
  } finally {
    scanning.value = false
  }
}

async function publishPack(pack: ScannedPack) {
  if (saving.value || pack.error) return
  saving.value = true
  error.value = ''
  try {
    const res = await request<{ suites?: SuiteRow[]; packs?: ScannedPack[]; packDir?: string }>(
      'points',
      {
        op: 'packPublish',
        packId: pack.packId,
        suiteId: pack.matchedSuiteId || pack.suggestedSuiteId || 0,
        bundlePrice: pack.bundlePrice,
        status: 1,
        sortOrder: pack.sortOrder,
      },
    )
    if (res.suites) suites.value = res.suites
    if (res.packs) packs.value = res.packs
    if (res.packDir) packDir.value = res.packDir
    notice.value = `「${pack.name}」资源包（v${pack.version}）已上架！客户端打开或刷新商城后将静默自动安装，无需发版。`
  } catch (e) {
    handleErr(e)
  } finally {
    saving.value = false
  }
}

async function loadEffectPreview(packId: string) {
  if (effectPreviews.value[packId]) return
  try {
    const res = await request<{ dataUrl?: string }>('points', { op: 'effectPackPreview', packId })
    if (res.dataUrl) effectPreviews.value = { ...effectPreviews.value, [packId]: res.dataUrl }
  } catch {
    // Optional preview
  }
}

async function scanEffectPacks(showMsg = false) {
  if (scanningEffects.value) return
  scanningEffects.value = true
  error.value = ''
  try {
    const res = await request<{ packDir?: string; packs?: ScannedEffectPack[] }>('points', {
      op: 'effectPackScan',
    })
    effectPackDir.value = res.packDir || ''
    effectPacks.value = res.packs || []
    for (const p of effectPacks.value) {
      if (!p.error && p.thumbRel) void loadEffectPreview(p.packId)
    }
    if (showMsg) {
      notice.value = effectPacks.value.length
        ? `已扫描特效包目录，共识别 ${effectPacks.value.length} 个特效表情资源包`
        : '目录扫描完成，暂未发现新特效包（将特效包文件夹复制到上方目录即可识别）'
    }
  } catch (e) {
    handleErr(e)
  } finally {
    scanningEffects.value = false
  }
}

async function publishEffectPack(pack: ScannedEffectPack) {
  if (saving.value || pack.error) return
  saving.value = true
  error.value = ''
  try {
    const res = await request<{
      effects?: EffectRow[]
      packs?: ScannedEffectPack[]
      packDir?: string
    }>('points', {
      op: 'effectPackPublish',
      packId: pack.packId,
      price: pack.price,
      status: 1,
      sortOrder: pack.sortOrder,
    })
    if (res.effects) effects.value = res.effects
    if (res.packs) effectPacks.value = res.packs
    if (res.packDir) effectPackDir.value = res.packDir
    notice.value = `特效表情「${pack.title}」（v${pack.version}）已上架！客户端刷新商城或收到该表情时将静默热安装，无需更新 App 或执行 SQL。`
  } catch (e) {
    handleErr(e)
  } finally {
    saving.value = false
  }
}

async function load() {
  if (loading.value) return
  loading.value = true
  error.value = ''
  try {
    const res = await request<{ suites: SuiteRow[]; effects?: EffectRow[] }>('points', {
      op: 'catalogList',
    })
    suites.value = res.suites || []
    if (res.effects) effects.value = res.effects
    void scanPacks(false)
    void scanEffectPacks(false)
  } catch (e) {
    handleErr(e)
  } finally {
    loading.value = false
  }
}

function openEditEffect(row: EffectRow) {
  error.value = ''
  notice.value = ''
  effectForm.value = { ...row }
  editingEffect.value = true
}

async function saveEffect() {
  if (saving.value) return
  const f = effectForm.value
  if (!f.title.trim()) {
    error.value = '请填写特效表情名称'
    return
  }
  if (!Number.isInteger(f.price) || f.price < 1 || f.price > 1000000) {
    error.value = '星贝价格需为 1 至 1,000,000 的整数'
    return
  }
  saving.value = true
  error.value = ''
  try {
    const res = await request<{ effects: EffectRow[] }>('points', {
      op: 'effectCatalogSave',
      effectId: f.id,
      title: f.title.trim(),
      subtitle: f.subtitle.trim(),
      badge: f.badge.trim(),
      category: f.category,
      price: f.price,
      status: f.status,
      sortOrder: Math.max(0, Math.round(Number(f.sortOrder) || 100)),
    })
    effects.value = res.effects || []
    editingEffect.value = false
    notice.value = `特效表情「${f.title.trim()}」配置已保存，客户端刷新商城立即生效`
  } catch (e) {
    handleErr(e)
  } finally {
    saving.value = false
  }
}

async function toggleEffectStatus(row: EffectRow) {
  if (saving.value) return
  saving.value = true
  error.value = ''
  const next = row.status === 1 ? 0 : 1
  try {
    const res = await request<{ effects: EffectRow[] }>('points', {
      op: 'effectCatalogToggle',
      effectId: row.id,
      status: next,
    })
    effects.value = res.effects || []
    notice.value = `特效表情「${row.title}」已${next === 1 ? '上架销售' : '下架（已购用户仍可发送）'}`
  } catch (e) {
    handleErr(e)
  } finally {
    saving.value = false
  }
}

function openCreate() {
  error.value = ''
  notice.value = ''
  const nextOrder = suites.value.length
    ? Math.max(...suites.value.map((s) => s.sortOrder)) + 10
    : 10
  form.value = emptyForm()
  form.value.sortOrder = nextOrder
  editing.value = true
}

function openEdit(row: SuiteRow) {
  error.value = ''
  notice.value = ''
  const defaults = emptyForm().theme
  form.value = {
    suiteId: row.id,
    name: row.name,
    tagline: row.tagline || '',
    badge: row.badge || '',
    bundlePrice: row.bundlePrice,
    piecePrices: row.piecePrices?.length === 5 ? [...row.piecePrices] : [218, 168, 128, 138, 108],
    pieceNames:
      row.pieceNames?.length === 5
        ? [...row.pieceNames]
        : ['专属配色', '专属壁纸', '专属气泡', '专属头像框', '专属特效'],
    wallpaperUrl: row.wallpaperUrl || '',
    status: row.status,
    sortOrder: row.sortOrder,
    theme: { ...defaults, ...(row.theme || {}) },
  }
  editing.value = true
}

async function save() {
  if (saving.value) return
  const f = form.value
  if (!f.name.trim()) {
    error.value = '请填写套装名称'
    return
  }
  if (!Number.isInteger(f.bundlePrice) || f.bundlePrice < 1 || f.bundlePrice > 1000000) {
    error.value = '全套星贝价需为 1 至 1,000,000 的整数'
    return
  }
  const wall = f.wallpaperUrl.trim()
  if (
    wall &&
    !wall.startsWith('https://') &&
    !wall.startsWith('asset:bg') &&
    !wall.startsWith('pack://')
  ) {
    error.value = '壁纸地址须为 https:// 图片链接、pack:// 资源包路径或内置 asset:bg 编号'
    return
  }
  saving.value = true
  error.value = ''
  try {
    const res = await request<{ suites: SuiteRow[] }>('points', {
      op: 'catalogSave',
      suiteId: f.suiteId,
      name: f.name.trim(),
      tagline: f.tagline.trim(),
      badge: f.badge.trim(),
      bundlePrice: f.bundlePrice,
      piecePrices: f.piecePrices.map((n) => Math.max(1, Math.round(Number(n) || 100))),
      pieceNames: f.pieceNames.map((s) => s.trim() || f.name.trim()),
      wallpaperUrl: wall,
      status: f.status,
      sortOrder: Math.max(0, Math.round(Number(f.sortOrder) || 100)),
      theme: f.theme,
    })
    suites.value = res.suites || []
    editing.value = false
    notice.value = f.suiteId === 0 ? '新套装已保存并同步至商城，客户端下拉刷新即可看到' : '套装配置已更新并即时生效'
  } catch (e) {
    handleErr(e)
  } finally {
    saving.value = false
  }
}

async function toggleStatus(row: SuiteRow) {
  if (saving.value) return
  saving.value = true
  error.value = ''
  const next = row.status === 1 ? 0 : 1
  try {
    const res = await request<{ suites: SuiteRow[] }>('points', {
      op: 'catalogToggle',
      suiteId: row.id,
      status: next,
    })
    suites.value = res.suites || []
    notice.value = `「${row.name}」已${next === 1 ? '上架销售' : '下架（已购用户仍可继续穿戴）'}`
  } catch (e) {
    handleErr(e)
  } finally {
    saving.value = false
  }
}

defineExpose({ load })
onMounted(load)
</script>

<template>
  <div class="shop-admin">
    <div class="tab-bar">
      <button :class="['tab-btn', { active: activeTab === 'suites' }]" @click="activeTab = 'suites'">
        主题套装（{{ suites.length }}）
      </button>
      <button :class="['tab-btn', { active: activeTab === 'effects' }]" @click="activeTab = 'effects'">
        特效表情（{{ effects.length }}）
      </button>
      <button :class="['tab-btn', { active: activeTab === 'drive' }]" @click="activeTab = 'drive'">云盘扩容</button>
      <button :class="['tab-btn',{active:activeTab==='security'}]" @click="activeTab='security'">存储安全</button>
    </div>
    <DriveSecurity v-if="activeTab === 'security'" @failed="handleErr" />
    <DriveProducts v-else-if="activeTab === 'drive'" @failed="handleErr" />
    <template v-else>
    <div class="toolbar">
      <div class="shop-tip" v-if="activeTab === 'suites'">
        在此新增或编辑的套装将直接写入数据库，<strong>无需重编后端或执行 SQL</strong>，用户刷新星贝商城即可免发版热加载并购买。
      </div>
      <div class="shop-tip" v-else>
        管理星贝商城「特效表情」频道的全部全屏特效表情（支持内置 9 款与 <strong>effect_packs/ 免发版热更新包</strong>），复制新特效包到服务器目录即可一键上架，无需更新客户端或执行 SQL。
      </div>
      <div class="actions">
        <button v-if="activeTab === 'suites'" @click="scanPacks(true)" :disabled="scanning">
          {{ scanning ? '扫描中…' : '扫描主题包目录' }}
        </button>
        <button v-else @click="scanEffectPacks(true)" :disabled="scanningEffects">
          {{ scanningEffects ? '扫描中…' : '扫描特效包目录' }}
        </button>
        <button @click="load" :disabled="loading">刷新商品</button>
        <button v-if="activeTab === 'suites'" class="primary" @click="openCreate" :disabled="saving">+ 手动新建套装</button>
      </div>
    </div>

    <p v-if="error" role="alert" class="alert">{{ error }}</p>
    <p v-if="notice" role="status" class="ok-msg">{{ notice }}</p>

    <template v-if="activeTab === 'effects'">
      <!-- 服务器特效表情资源包扫描区 -->
      <section class="pack-zone">
        <div class="pack-head">
          <div>
            <strong>服务器特效表情资源包目录（客户端静默热安装）</strong>
            <div class="pack-dir">
              扫描路径：<code>{{ effectPackDir || 'effect_packs/' }}</code>
              <span> · 将新特效包文件夹复制到该目录后点击「扫描特效包目录」，即可一键上架，用户端无需更新 App、无需执行 SQL。</span>
            </div>
          </div>
        </div>

        <div v-if="!effectPacks.length && !scanningEffects" class="pack-empty">
          目录中暂未检测到新特效包文件夹（每个特效包需包含 <code>manifest.json</code> 与图标/动画素材，支持动态 WebP、精绘贴图与参数化特效）。
        </div>

        <div v-else class="pack-grid">
          <article v-for="p in effectPacks" :key="p.packId" class="pack-card" :class="{ invalid: !!p.error }">
            <div class="pack-thumb" style="background: linear-gradient(135deg, #f59e0b, #10b981)">
              <img v-if="effectPreviews[p.packId]" :src="effectPreviews[p.packId]" :alt="p.title" />
              <span v-else style="font-size: 28px">{{ p.emoji || '✨' }}</span>
            </div>
            <div class="pack-body">
              <div class="pack-title">
                <strong>{{ p.title || p.packId }}</strong>
                <span class="ver">v{{ p.version }}</span>
                <span
                  class="pill"
                  :class="
                    p.error
                      ? 'err'
                      : p.syncState === 'new'
                        ? 'on'
                        : p.syncState === 'updateAvailable'
                          ? 'warn'
                          : 'off'
                  "
                >
                  {{
                    p.error
                      ? '格式异常'
                      : p.syncState === 'new'
                        ? '新特效包'
                        : p.syncState === 'updateAvailable'
                          ? '有资源更新'
                          : '已同步上架'
                  }}
                </span>
              </div>
              <div v-if="p.error" class="pack-err">{{ p.error }}</div>
              <template v-else>
                <div class="pack-sub">{{ p.subtitle || '暂无标语' }}</div>
                <div class="pack-stats">
                  <span>目录：<code>{{ p.packId }}</code></span>
                  <span>定价 <b>{{ p.price }}</b> 星贝</span>
                  <span>{{ p.category === 'funny' ? '恶搞整蛊' : '史诗浪漫' }}</span>
                  <span>共 {{ p.fileCount }} 个文件 · {{ formatSize(p.totalBytes) }}</span>
                </div>
                <div class="pack-actions">
                  <button
                    :class="p.syncState === 'synced' ? '' : 'primary'"
                    :disabled="saving"
                    @click="publishEffectPack(p)"
                  >
                    {{
                      p.syncState === 'new'
                        ? '一键导入并上架'
                        : p.syncState === 'updateAvailable'
                          ? '一键热更新推送'
                          : '重新同步特效包'
                    }}
                  </button>
                </div>
              </template>
            </div>
          </article>
        </div>
      </section>

      <div v-if="!effects.length && !loading" class="empty">
        暂无特效表情记录，请先更新并重启后端服务（启动后会自动建表并初始化 9 款特效表情）
      </div>
      <div v-else class="grid">
        <section v-for="ef in effects" :key="ef.id" class="card" :class="{ offline: ef.status === 0 }">
          <div class="card-head">
            <span class="fx-ico">{{ ef.config?.emoji || effectEmojis[ef.id] || '✨' }}</span>
            <div class="title-col">
              <strong>{{ ef.title }}</strong>
              <small>{{ ef.subtitle || '暂无标语' }}</small>
            </div>
            <span class="pill" :class="ef.status === 1 ? 'on' : 'off'">
              {{ ef.status === 1 ? '在售' : '已下架' }}
            </span>
          </div>

          <div class="meta">
            <span>单价 <b>{{ ef.price }}</b> 枚星贝</span>
            <span>分区：{{ ef.category === 'funny' ? '恶搞整蛊' : '史诗浪漫' }}</span>
            <span>排序 {{ ef.sortOrder }}</span>
            <span v-if="ef.badge">角标：{{ ef.badge }}</span>
          </div>

          <div class="wall">
            标识：<code>{{ ef.id }}</code>
            <span v-if="ef.config?.pack?.id" class="pack-tag">
              热更包 {{ ef.config.pack.id }} v{{ ef.config.pack.version || 1 }}
            </span>
            <small v-if="ef.updatedMs"> · 更新于 {{ date(ef.updatedMs) }}</small>
          </div>

          <div class="card-foot">
            <button @click="openEditEffect(ef)" :disabled="saving">编辑定价/文案</button>
            <button
              :class="ef.status === 1 ? 'danger' : 'primary'"
              @click="toggleEffectStatus(ef)"
              :disabled="saving"
            >
              {{ ef.status === 1 ? '下架' : '一键上架' }}
            </button>
          </div>
        </section>
      </div>
    </template>

    <template v-else>
    <!-- 服务器主题包扫描区 -->
    <section class="pack-zone">
      <div class="pack-head">
        <div>
          <strong>服务器主题资源包目录（客户端静默热安装）</strong>
          <div class="pack-dir">
            扫描路径：<code>{{ packDir || 'theme_packs/' }}</code>
            <span> · 将新主题包文件夹复制到该目录后点击「扫描主题包目录」，即可一键上架，用户端无需更新 App。</span>
          </div>
        </div>
      </div>

      <div v-if="!packs.length && !scanning" class="pack-empty">
        目录中暂未检测到主题包文件夹（每个主题包需包含 <code>manifest.json</code> 与壁纸/图标/粒子贴图）。
      </div>

      <div v-else class="pack-grid">
        <article v-for="p in packs" :key="p.packId" class="pack-card" :class="{ invalid: !!p.error }">
          <div class="pack-thumb" :style="{ background: p.theme?.accentLight || '#0f766e' }">
            <img v-if="previews[p.packId]" :src="previews[p.packId]" :alt="p.name" />
            <span v-else>{{ p.packId }}</span>
          </div>
          <div class="pack-body">
            <div class="pack-title">
              <strong>{{ p.name || p.packId }}</strong>
              <span class="ver">v{{ p.version }}</span>
              <span
                class="pill"
                :class="
                  p.error
                    ? 'err'
                    : p.syncState === 'new'
                      ? 'on'
                      : p.syncState === 'updateAvailable'
                        ? 'warn'
                        : 'off'
                "
              >
                {{
                  p.error
                    ? '格式异常'
                    : p.syncState === 'new'
                      ? '新主题包'
                      : p.syncState === 'updateAvailable'
                        ? '有资源更新'
                        : '已同步上架'
                }}
              </span>
            </div>
            <div v-if="p.error" class="pack-err">{{ p.error }}</div>
            <template v-else>
              <div class="pack-sub">{{ p.tagline || '暂无标语' }}</div>
              <div class="pack-stats">
                <span>目录：<code>{{ p.packId }}</code></span>
                <span>定价 <b>{{ p.bundlePrice }}</b> 星贝</span>
                <span>共 {{ p.fileCount }} 个文件 · {{ formatSize(p.totalBytes) }}</span>
                <span v-if="p.iconCount">专属图标 {{ p.iconCount }} 枚</span>
                <span v-if="p.particleCount">粒子贴图 {{ p.particleCount }} 张</span>
                <span v-if="p.matchedSuiteId">关联套装 #{{ p.matchedSuiteId }}</span>
              </div>
              <div class="pack-actions">
                <button
                  :class="p.syncState === 'synced' ? '' : 'primary'"
                  :disabled="saving"
                  @click="publishPack(p)"
                >
                  {{
                    p.syncState === 'new'
                      ? '一键导入并上架'
                      : p.syncState === 'updateAvailable'
                        ? '一键热更新推送'
                        : '重新同步资源包'
                  }}
                </button>
              </div>
            </template>
          </div>
        </article>
      </div>
    </section>

    <div v-if="!suites.length && !loading" class="empty">暂无套装商品</div>

    <div class="grid">
      <section v-for="s in suites" :key="s.id" class="card" :class="{ offline: s.status === 0 }">
        <div class="card-head">
          <span class="swatch" :style="{ background: s.theme?.accentLight || '#059669' }" />
          <div class="title-col">
            <strong>#{{ s.id }} {{ s.name }}</strong>
            <small>{{ s.tagline || '暂无标语' }}</small>
          </div>
          <span class="pill" :class="s.status === 1 ? 'on' : 'off'">
            {{ s.status === 1 ? '在售' : '已下架' }}
          </span>
        </div>

        <div class="meta">
          <span>全套 <b>{{ s.bundlePrice }}</b> 枚星贝</span>
          <span>排序 {{ s.sortOrder }}</span>
          <span v-if="s.badge">角标：{{ s.badge }}</span>
        </div>

        <div class="pieces">
          <span v-for="(nm, idx) in s.pieceNames" :key="idx" class="chip">
            {{ nm }} · {{ s.piecePrices?.[idx] ?? '—' }}
          </span>
        </div>

        <div class="wall">
          壁纸：<code>{{ s.wallpaperUrl || '默认流光' }}</code>
          <span v-if="s.theme?.pack?.id" class="pack-tag">
            热安装包 {{ s.theme.pack.id }} v{{ s.theme.pack.version || 1 }}
          </span>
          <small v-if="s.updatedMs"> · 更新于 {{ date(s.updatedMs) }}</small>
        </div>

        <div class="card-foot">
          <button @click="openEdit(s)" :disabled="saving">编辑配置</button>
          <button
            :class="s.status === 1 ? 'danger' : 'primary'"
            @click="toggleStatus(s)"
            :disabled="saving"
          >
            {{ s.status === 1 ? '下架' : '重新上架' }}
          </button>
        </div>
      </section>
    </div>

    <!-- 新增/编辑弹窗 -->
    <div v-if="editing" class="mask center" @click.self="editing = false">
      <form class="editor" @submit.prevent="save" role="dialog" aria-modal="true">
        <h3>{{ form.suiteId === 0 ? '上架新主题套装' : `编辑套装 #${form.suiteId}` }}</h3>
        <div class="row2">
          <label>套装名称<input v-model="form.name" maxlength="20" required placeholder="如：竹林水墨" /></label>
          <label>角标文案<input v-model="form.badge" maxlength="12" placeholder="如：国风限定" /></label>
        </div>
        <label>一句话标语<input v-model="form.tagline" maxlength="48" placeholder="如：水墨青竹 · 细雨微光 · 禅意极简" /></label>

        <div class="row3">
          <label>全套价格（星贝）<input v-model.number="form.bundlePrice" type="number" min="1" max="1000000" required /></label>
          <label>排序权重（越小越靠前）<input v-model.number="form.sortOrder" type="number" min="0" max="100000" /></label>
          <label>
            上架状态
            <select v-model.number="form.status">
              <option :value="1">在售（商城可见）</option>
              <option :value="0">暂存下架</option>
            </select>
          </label>
        </div>

        <label>
          高清壁纸 URL（填写公网 https:// 图片链接可实现客户端免发版热加载，或填 asset:bg0..bg6）
          <input v-model="form.wallpaperUrl" maxlength="500" placeholder="https://example.com/wallpapers/bamboo.webp" />
        </label>
        <div v-if="form.wallpaperUrl.startsWith('https://')" class="preview-wrap">
          <img :src="form.wallpaperUrl" alt="壁纸预览" class="preview-img" />
        </div>

        <div class="subhead">五件单品名称与单价</div>
        <div class="pieces-edit">
          <div v-for="(slot, idx) in ['应用配色', '聊天背景', '聊天气泡', '头像框', '按键特效']" :key="slot" class="piece-row">
            <span>{{ slot }}</span>
            <input v-model="form.pieceNames[idx]" maxlength="16" required />
            <input v-model.number="form.piecePrices[idx]" type="number" min="1" max="1000000" required />
          </div>
        </div>

        <div class="subhead">视觉配色与动效模板（客户端热解析生效）</div>
        <div class="colors-grid">
          <label>浅色主色<input v-model="form.theme.accentLight" type="color" /></label>
          <label>深色主色<input v-model="form.theme.accentDark" type="color" /></label>
          <label>渐变尾色<input v-model="form.theme.accentEndLight" type="color" /></label>
          <label>高亮高光<input v-model="form.theme.highlight" type="color" /></label>
          <label>浅色底色<input v-model="form.theme.lightBg" type="color" /></label>
          <label>深色底色<input v-model="form.theme.darkBg" type="color" /></label>
        </div>

        <div class="row2">
          <label>
            背景与点击动效模板
            <select v-model="form.theme.motif">
              <option v-for="m in motifOptions" :key="m.value" :value="m.value">{{ m.label }}</option>
            </select>
          </label>
          <label>
            全站专属图标风格包
            <select v-model.number="form.theme.iconPack">
              <option v-for="ic in iconPackOptions" :key="ic.value" :value="ic.value">{{ ic.label }}</option>
            </select>
          </label>
        </div>

        <label class="chk">
          <input v-model="form.theme.darkLocked" type="checkbox" />
          暗夜限定套装（穿戴后自动切换为深色沉浸模式，适合深空/夜景类壁纸）
        </label>

        <p v-if="error" role="alert" class="alert">{{ error }}</p>

        <footer>
          <button type="button" @click="editing = false" :disabled="saving">取消</button>
          <button type="submit" class="primary" :disabled="saving">{{ saving ? '保存中…' : '保存并立即生效' }}</button>
        </footer>
      </form>
    </div>
    </template>

    <!-- 特效表情编辑弹窗 -->
    <div v-if="editingEffect" class="mask center" @click.self="editingEffect = false">
      <form class="editor" @submit.prevent="saveEffect" role="dialog" aria-modal="true">
        <h3>编辑特效表情 · {{ effectEmojis[effectForm.id] || '✨' }} {{ effectForm.id }}</h3>
        <div class="row2">
          <label>名称<input v-model="effectForm.title" maxlength="20" required /></label>
          <label>角标文案<input v-model="effectForm.badge" maxlength="12" /></label>
        </div>
        <label>一句话标语<input v-model="effectForm.subtitle" maxlength="48" /></label>
        <div class="row3">
          <label>单价（星贝）<input v-model.number="effectForm.price" type="number" min="1" max="1000000" required /></label>
          <label>
            分区
            <select v-model="effectForm.category">
              <option value="epic">史诗浪漫</option>
              <option value="funny">恶搞整蛊</option>
            </select>
          </label>
          <label>
            上架状态
            <select v-model.number="effectForm.status">
              <option :value="1">在售（商城可见）</option>
              <option :value="0">暂存下架</option>
            </select>
          </label>
        </div>
        <label>排序权重（越小越靠前）<input v-model.number="effectForm.sortOrder" type="number" min="0" max="100000" /></label>
        <p v-if="error" role="alert" class="alert">{{ error }}</p>
        <footer>
          <button type="button" @click="editingEffect = false" :disabled="saving">取消</button>
          <button type="submit" class="primary" :disabled="saving">{{ saving ? '保存中…' : '保存并立即生效' }}</button>
        </footer>
      </form>
    </div>
    </template>
  </div>
</template>

<style scoped>
.shop-admin { display: flex; flex-direction: column; gap: 14px; }
.tab-bar { display: flex; flex-wrap: wrap; gap: 8px; }
.tab-btn {
  padding: 8px 16px; border-radius: 10px; border: 1px solid var(--border);
  background: var(--surface, #fff); color: var(--muted); font-size: 13.5px; font-weight: 600; cursor: pointer;
}
.tab-btn.active {
  background: #059669; color: #fff; border-color: #059669;
}
.fx-ico {
  width: 38px; height: 38px; border-radius: 10px; background: #f3f7f5;
  display: flex; align-items: center; justify-content: center; font-size: 21px; flex-shrink: 0;
}
.toolbar {
  display: flex; flex-wrap: wrap; gap: 12px; align-items: center; justify-content: space-between;
  padding: 14px 16px; background: var(--surface, #fff); border: 1px solid var(--border); border-radius: 14px;
}
.shop-tip { font-size: 13px; color: var(--muted); max-width: 680px; line-height: 1.5; }
.actions { display: flex; gap: 8px; }
.ok-msg {
  padding: 10px 14px; border-radius: 10px; background: #e8f8f0; color: #057a55; font-size: 13px; font-weight: 600;
}
.grid { display: grid; grid-template-columns: repeat(auto-fill, minmax(310px, 1fr)); gap: 14px; }
.card {
  background: var(--surface, #fff); border: 1px solid var(--border); border-radius: 14px;
  padding: 14px; display: flex; flex-direction: column; gap: 10px;
}
.card.offline { opacity: 0.72; }
.card-head { display: flex; align-items: center; gap: 10px; }
.swatch { width: 14px; height: 34px; border-radius: 7px; flex-shrink: 0; }
.title-col { flex: 1; min-width: 0; }
.title-col strong { display: block; font-size: 15px; }
.title-col small { display: block; font-size: 12px; color: var(--muted); margin-top: 2px; }
.pill { padding: 3px 9px; border-radius: 999px; font-size: 11px; font-weight: 600; }
.pill.on { background: #e6f9f0; color: #059669; }
.pill.off { background: #f1f5f9; color: #64748b; }
.pill.warn { background: #fef3c7; color: #b45309; }
.pill.err { background: #fee2e2; color: #b91c1c; }
.pack-zone {
  background: var(--surface, #fff); border: 1px solid var(--border); border-radius: 14px;
  padding: 14px 16px; display: flex; flex-direction: column; gap: 12px;
}
.pack-dir { font-size: 12.5px; color: var(--muted); margin-top: 4px; line-height: 1.5; }
.pack-empty { font-size: 13px; color: var(--muted); padding: 10px 12px; background: #f8fafc; border-radius: 10px; }
.pack-grid { display: grid; grid-template-columns: repeat(auto-fill, minmax(340px, 1fr)); gap: 12px; }
.pack-card {
  display: flex; gap: 12px; padding: 12px; border: 1px solid var(--border); border-radius: 12px;
  background: #fbfdfc;
}
.pack-card.invalid { border-color: #fecaca; background: #fff5f5; }
.pack-thumb {
  width: 66px; height: 104px; border-radius: 10px; overflow: hidden; flex-shrink: 0;
  display: flex; align-items: center; justify-content: center; color: #fff; font-size: 11px; text-align: center;
}
.pack-thumb img { width: 100%; height: 100%; object-fit: cover; }
.pack-body { flex: 1; min-width: 0; display: flex; flex-direction: column; gap: 6px; }
.pack-title { display: flex; align-items: center; gap: 6px; flex-wrap: wrap; }
.ver { font-size: 11px; padding: 1px 6px; border-radius: 6px; background: #e2e8f0; color: #334155; font-weight: 600; }
.pack-sub { font-size: 12px; color: var(--muted); }
.pack-stats { display: flex; flex-wrap: wrap; gap: 6px 10px; font-size: 11.5px; color: #475569; }
.pack-err { font-size: 12.5px; color: #b91c1c; }
.pack-actions { margin-top: auto; padding-top: 4px; display: flex; justify-content: flex-end; }
.pack-tag {
  display: inline-block; margin-left: 6px; padding: 1px 7px; border-radius: 999px;
  background: #e0f2fe; color: #0369a1; font-size: 11px; font-weight: 600;
}
.meta { display: flex; flex-wrap: wrap; gap: 10px; font-size: 13px; }
.pieces { display: flex; flex-wrap: wrap; gap: 6px; }
.chip { font-size: 11.5px; padding: 3px 8px; border-radius: 8px; background: #f3f7f5; color: #355248; }
.wall { font-size: 12px; color: var(--muted); overflow-wrap: anywhere; }
.card-foot { display: flex; gap: 8px; justify-content: flex-end; padding-top: 6px; border-top: 1px solid var(--border); }
.editor {
  background: var(--surface, #fff); border-radius: 16px; padding: 20px; width: min(640px, 94vw);
  max-height: 88vh; overflow-y: auto; display: flex; flex-direction: column; gap: 12px;
}
.editor h3 { margin: 0 0 4px; font-size: 17px; }
.editor label { display: flex; flex-direction: column; gap: 5px; font-size: 12.5px; font-weight: 600; }
.editor input, .editor select { padding: 8px 10px; border: 1px solid var(--border); border-radius: 9px; font-size: 13px; }
.row2 { display: grid; grid-template-columns: 1fr 1fr; gap: 10px; }
.row3 { display: grid; grid-template-columns: 1fr 1fr 1fr; gap: 10px; }
.subhead { font-size: 13px; font-weight: 700; margin-top: 4px; padding-top: 8px; border-top: 1px solid var(--border); }
.pieces-edit { display: flex; flex-direction: column; gap: 6px; }
.piece-row { display: grid; grid-template-columns: 74px 1fr 90px; gap: 8px; align-items: center; font-size: 12.5px; }
.colors-grid { display: grid; grid-template-columns: repeat(3, 1fr); gap: 8px; }
.colors-grid input[type='color'] { height: 34px; padding: 2px; cursor: pointer; }
.chk { flex-direction: row !important; align-items: center; gap: 8px !important; font-weight: 500 !important; }
.preview-wrap { display: flex; justify-content: center; }
.preview-img { max-height: 140px; border-radius: 10px; border: 1px solid var(--border); }
.editor footer { display: flex; justify-content: flex-end; gap: 10px; padding-top: 8px; border-top: 1px solid var(--border); }
</style>
