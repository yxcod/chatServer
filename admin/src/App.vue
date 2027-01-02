<script setup lang="ts">
import Square from './Square.vue'
import Points from './Points.vue'
import GameAdmin from './GameAdmin.vue'
import StarShopAdmin from './StarShopAdmin.vue'
import { ref, computed, onMounted, onUnmounted } from 'vue'
import {
  Bell,
  Flag,
  ShieldAlert,
  MessagesSquare,
  LayoutDashboard,
  UsersRound,
  ShoppingBag,
  Gamepad2,
  ShieldBan,
  ScrollText,
  KeyRound,
  MonitorDot,
  LogOut,
  Menu,
  X,
  RefreshCw,
  Search,
  ChevronLeft,
  ChevronRight,
  ArrowUpRight,
  Radio,
  UserPlus,
  Activity,
  ShieldCheck,
  LockKeyhole,
  ChevronDown,
} from 'lucide-vue-next'
import {
  request,
  ApiError,
  date,
  result,
  stateName,
  labels,
  type Stats,
  type SafetyState,
  type Pending,
  type Report,
  type Recovery,
  type Account,
  loginRegion,
  type EventRow,
  type Page,
  type Detail,
} from './api'
import Safety from './Safety.vue'
import Chart from './Chart.vue'
const subtitles: Record<string, string> = {
  safety: '全站登录控制与聊天记录清理',
  recovery: '仅显示有效申请 · 请先核实账号归属，再向用户提供安全码',
  reports: '核对举报内容和账号状态，处理结果将写入操作审计',
  users: '查询账号资料，管理登录会话与封禁状态',
  games: '管理各游戏的资源版本、平衡参数与星贝商品',
  square: '审核公开内容，管理举报、作者和推荐策略',
  shop: '管理主题套装、特效表情和云盘扩容商品，保存后客户端刷新即生效',
  overview: '用户增长与在线情况 · 北京时间',
  penalty: '查看封禁、解封和强制下线记录',
  audit: '查看管理员登录、资料访问及操作记录',
  login: '近 90 天的客户端登录记录，登录地按成功登录时的公网 IP 估算',
  monitor: '每 5 秒更新 · 仅在本页可见时采样',
}
const nav = [
  { key: 'overview', title: '数据概览', icon: LayoutDashboard },
  { key: 'users', title: '用户管理', icon: UsersRound },
  { key: 'games', title: '在线游戏', icon: Gamepad2 },
  { key: 'square', title: '星广场', icon: MessagesSquare },
  { key: 'shop', title: '商城管理', icon: ShoppingBag },
  { key: 'recovery', title: '安全码申请', icon: Bell },
  { key: 'reports', title: '举报管理', icon: Flag },
  { key: 'penalty', title: '处罚记录', icon: ShieldBan },
  { key: 'login', title: '登录日志', icon: KeyRound },
  { key: 'audit', title: '操作审计', icon: ScrollText },
  { key: 'safety', title: '安全模式', icon: ShieldAlert },
  { key: 'monitor', title: '服务监控', icon: MonitorDot },
]
const current = ref('users'),
  title = computed(() => nav.find((n) => n.key === current.value)!.title)
const name = ref(''),
  password = ref(''),
  otp = ref(''),
  owner = ref(''),
  ready = ref(false)
const menu = ref(false),
  loading = ref(false),
  saving = ref(false),
  error = ref(''),
  toast = ref('')
const stat = ref<Stats>(),
  people = ref<Account[]>([]),
  events = ref<EventRow[]>([]),
  detail = ref<Detail>()
const selected = computed(() => detail.value?.rows[0])
const state = ref(-1),
  query = ref(''),
  filter = ref(''),
  page = ref(1),
  total = ref(0),
  tab = ref('profile')
const confirm = ref(''),
  reason = ref(''),
  duration = ref(1440),
  until = ref(''),
  permanent = ref(false)
const pages = computed(() => Math.max(1, Math.ceil(total.value / 20)))
const cards = computed(() => [
  { title: '累计注册', icon: UsersRound, n: stat.value?.total, filter: -1, sub: '含封禁及注销账号' },
  { title: '当前在线', icon: Radio, n: stat.value?.online, filter: 3, sub: '有效聊天连接' },
  { title: '今日新增', icon: UserPlus, n: stat.value?.trend?.[6], filter: -1, sub: '北京时间 00:00 起' },
  {
    title: '今日活跃',
    icon: Activity,
    n: stat.value?.active,
    filter: -1,
    sub: '近 5 分钟活跃 ' + (stat.value?.recent ?? '—') + ' 人',
  },
])
const bars = computed(
  () => stat.value?.trend?.map((count, i) => ({ count, at: stat.value!.now - (6 - i) * 86400000 })) || [],
)
const monitor = computed(() => {
  const s = stat.value
  if (!s) return []
  return [
    { title: 'CPU 使用率', n: s.cpu },
    { title: '物理内存使用率', n: s.memory },
    {
      title: '工作目录磁盘占用',
      n: s.diskTotal ? Math.round(100 - (100 * s.diskFree!) / s.diskTotal) : undefined,
    },
  ]
})
let seq = 0,
  timer: number,
  toastTimer: number,
  lastAction = Date.now()
const security = ref<SafetyState>()
const gamesRef = ref<InstanceType<typeof GameAdmin>>()
const squareRef = ref<InstanceType<typeof Square>>()
const shopRef = ref<InstanceType<typeof StarShopAdmin>>()
function safetyChanged(data: SafetyState) {
  security.value = { phase: data.phase, generation: data.generation, cleanupError: data.cleanupError }
  if (data.phase && pending.value.pendingCount) pending.value = { pendingCount: 0 }
}
function safetyBusy(value: boolean) {
  if (value) {
    ++seq
    loading.value = false
    error.value = ''
    lastAction = Date.now()
  }
  saving.value = value
}
const pending = ref<Pick<Pending, 'pendingCount' | 'latestAccount'>>({ pendingCount: 0 })
const reports = ref<Report[]>([])
const storage = ref<Pick<Pending, 'mediaBlocked' | 'mediaOffline' | 'mediaSpoolLow'>>({})
const reportCount = ref(0)
const review = ref<Report>()
const recoveries = ref<Recovery[]>([])
const revealed = ref<{ id: string; code: string }>()
let hideTimer: number
function updateNotice(data: Pending) {
  if (data.mediaBlocked != null) storage.value = { mediaBlocked: data.mediaBlocked, mediaOffline: data.mediaOffline, mediaSpoolLow: data.mediaSpoolLow }
  if (data.reportCount != null) reportCount.value = data.reportCount
  if (data.phase != null) safetyChanged(data)
  pending.value = { pendingCount: data.pendingCount || 0, latestAccount: data.latestAccount }
}
async function checkNotice() {
  if (!owner.value || document.hidden || loading.value || saving.value) return
  const token = seq
  try {
    const data = await request<Pending>('me')
    if (token !== seq) return
    updateNotice(data)
    if (current.value === 'reports' && state.value !== 1 && total.value !== reportCount.value && !detail.value)
      refresh(true)
  } catch (e) {
    if (token === seq && e instanceof ApiError && e.status === 401) fail(e)
  }
}
function conceal() {
  revealed.value = undefined
  window.clearTimeout(hideTimer)
}
async function reveal(row: Recovery) {
  const token = ++seq
  conceal()
  error.value = ''
  lastAction = Date.now()
  loading.value = true
  try {
    const data = await request<{ securityCode: string; now: number }>('revealRecovery', {
      id: row.id, query: row.account, interactive: true,
    })
    if (token !== seq || document.hidden) return
    revealed.value = { id: row.id, code: data.securityCode }
    hideTimer = window.setTimeout(conceal, Math.min(15000, row.expires - data.now))
  } catch (e) {
    if (token === seq) fail(e)
  } finally {
    if (token === seq) loading.value = false
  }
}
function visibilityChanged() {
  if (document.hidden) conceal()
  else if (current.value === 'recovery') refresh(true)
  else checkNotice()
}
function clear() {
  storage.value = {}
  reportCount.value = 0
  security.value = undefined
  conceal()
  pending.value = { pendingCount: 0 }
  recoveries.value = []
  reports.value = []
  review.value = undefined
  ++seq
  owner.value = ''
  password.value = ''
  otp.value = ''
  people.value = []
  events.value = []
  stat.value = undefined
  detail.value = undefined
  confirm.value = ''
  loading.value = false
  query.value = filter.value = ''
  toast.value = ''
  menu.value = false
}
function fail(e: unknown) {
  if (e instanceof ApiError && e.status === 401) clear()
  error.value = e instanceof ApiError ? e.message : '管理服务连接失败，请刷新核实操作结果'
}
async function signIn() {
  if (loading.value) return
  loading.value = true
  error.value = ''
  try {
    owner.value = (
      await request<{ name: string }>('login', { name: name.value, password: password.value, otp: otp.value })
    ).name
    password.value = ''
    lastAction = Date.now()
    go('users')
  } catch (e) {
    fail(e)
  } finally {
    otp.value = ''
    if (!owner.value) loading.value = false
  }
}
async function logout() {
  try {
    await request('logout')
    clear()
    error.value = ''
  } catch (e) {
    clear()
    fail(e)
  }
}
async function refresh(auto = false): Promise<void> {
  if (!owner.value || saving.value || (!auto && detail.value)) return
  if (auto && (loading.value || document.hidden || detail.value)) return
  const key = current.value,
    token = ++seq
  if (!auto || key === 'reports') {
    loading.value = true
    error.value = ''
  }
  try {
    const interactive = !auto
    if (interactive) lastAction = Date.now()
    if (key === 'safety') {
      const data = await request<SafetyState>('safetyStatus', { interactive })
      if (seq === token) safetyChanged(data)
    } else if (key === 'users') {
      const [data, s] = await Promise.all([
        request<Page<Account>>('users', {
          query: filter.value,
          state: state.value === 3 ? -1 : state.value,
          online: state.value === 3,
          page: page.value,
          interactive,
        }),
        request<Stats>('overview'),
      ])
      if (seq !== token) return
      people.value = data.rows
      total.value = data.total
      stat.value = s
      updateNotice(s)
    } else if (key === 'reports') {
      const data = await request<Page<Report> & { reportCount: number }>('reports', {
        reviewed: state.value === 1, page: page.value, interactive,
      })
      if (seq !== token) return
      reports.value = data.rows
      total.value = data.total
      reportCount.value = data.reportCount
      if (page.value > pages.value) {
        page.value = pages.value
        loading.value = false
        return refresh(auto)
      }
    } else if (key === 'recovery') {
      const data = await request<Pending & { rows: Recovery[] }>('recovery', { page: page.value, interactive })
      if (seq !== token) return
      updateNotice(data)
      total.value = data.pendingCount
      recoveries.value = data.rows
      if (!data.rows.some((r) => r.id === revealed.value?.id)) conceal()
      if (page.value > pages.value) {
        page.value = pages.value
        loading.value = false
        return refresh(auto)
      }
    } else if (key === 'games') {
      gamesRef.value?.load()
    } else if (key === 'square') {
      if (!auto) squareRef.value?.load()
    } else if (key === 'shop') {
      shopRef.value?.load()
    } else if (key === 'overview' || key === 'monitor') {
      const data = await request<Stats>(key === 'monitor' ? 'pulse' : 'overview', { interactive })
      if (seq === token) {
        stat.value = { ...stat.value, ...data }
        updateNotice(data)
      }
    } else {
      const data = await request<Page<EventRow>>('events', {
        scope: key,
        query: filter.value,
        page: page.value,
        interactive,
      })
      if (seq !== token) return
      events.value = data.rows
      total.value = data.total
    }
    if (seq === token) error.value = ''
  } catch (e) {
    if (seq === token) fail(e)
  } finally {
    if (seq === token) loading.value = false
  }
}
function go(key: string, s = -1, account = '') {
  toast.value = ''
  if (saving.value) return
  menu.value = false
  detail.value = undefined
  confirm.value = ''
  conceal()
  recoveries.value = []
  reports.value = []
  review.value = undefined
  current.value = key
  state.value = s
  query.value = filter.value = account
  people.value = []
  events.value = []
  total.value = 0
  page.value = 1
  refresh()
}
function movePage(step: number) {
  page.value += step
  refresh()
}
function search() {
  filter.value = query.value.trim()
  page.value = 1
  refresh()
}
async function openUser(a: Pick<Account, 'id'>, report?: Report) {
  const token = ++seq
  lastAction = Date.now()
  loading.value = true
  error.value = ''
  tab.value = 'profile'
  try {
    const data = await request<Detail>('detail', { id: a.id, interactive: true })
    if (seq === token) {
      review.value = report
      detail.value = data
    }
  } catch (e) {
    if (seq === token) fail(e)
  } finally {
    if (seq === token) loading.value = false
  }
}
function close() {
  if (saving.value) return
  if (confirm.value) {
    confirm.value = ''
    return
  }
  detail.value = undefined
  review.value = undefined
  menu.value = false
  if (current.value === 'reports' && state.value !== 1 && total.value !== reportCount.value) refresh(true)
}
function start(kind: string) {
  confirm.value = kind
  reason.value = ''
  duration.value = 1440
  permanent.value = false
  until.value = ''
  error.value = ''
}
async function apply() {
  const a = selected.value,
    kind = confirm.value
  if (!a || !kind || saving.value) return
  const minutes =
    duration.value === -1
      ? Math.ceil((Date.parse(until.value + '+08:00') - Date.now()) / 60000)
      : duration.value
  if ((kind === 'ban' || kind === 'banReport') && duration.value === -1 && !(minutes > 0 && minutes <= 5256000)) {
    error.value = '请选择未来十年内的截止时间'
    return
  }
  if (!reason.value.trim()) {
    error.value = '请填写处理原因'
    return
  }
  lastAction = Date.now()
  saving.value = true
  error.value = ''
  try {
    await request(kind, {
      id: a.id,
      reportId: review.value?.id,
      version: a.version,
      reason: reason.value.trim(),
      minutes,
      permanent: permanent.value,
      interactive: true,
    })
    confirm.value = ''
    detail.value = undefined
    review.value = undefined
    toast.value = labels[kind] + '成功 · ' + a.account
    window.clearTimeout(toastTimer)
    toastTimer = window.setTimeout(() => (toast.value = ''), 3600)
    if (people.value.length === 1 && page.value > 1) page.value--
    saving.value = false
    await refresh()
  } catch (e) {
    if (e instanceof ApiError && (e.status === 409 || e.status === 423)) {
      confirm.value = ''
      detail.value = undefined
      review.value = undefined
      saving.value = false
      await refresh()
    }
    fail(e)
  } finally {
    saving.value = false
  }
}
function escape(e: KeyboardEvent) {
  if (e.key === 'Escape') close()
}
onMounted(async () => {
  document.addEventListener('visibilitychange', visibilityChanged)
  document.addEventListener('keydown', escape)
  try {
    owner.value = (await request<{ name: string }>('me')).name
    go('users')
  } catch (e) {
    if (!(e instanceof ApiError && e.status === 401)) fail(e)
  } finally {
    ready.value = true
  }
  let elapsed = 0
  timer = window.setInterval(() => {
    if (owner.value && !saving.value && Date.now() - lastAction >= 1800000) {
      clear()
      error.value = '长时间未操作，请重新登录'
      return
    }
    elapsed += 5
    if ((current.value === 'safety' && security.value?.phase === 2) || current.value === 'monitor' || (current.value === 'overview' && elapsed % 30 === 0) ||
        (current.value === 'recovery' && elapsed % 15 === 0)) refresh(true)
    else if (elapsed % 15 === 0) checkNotice()
  }, 5000)
})
onUnmounted(() => {
  conceal()
  document.removeEventListener('visibilitychange', visibilityChanged)
  clearInterval(timer)
  clearTimeout(toastTimer)
  document.removeEventListener('keydown', escape)
})
</script>

<template>
  <div v-if="!ready" class="empty">正在连接全信管理中心…</div>
  <div v-else-if="!owner" class="signin">
    <section class="splash">
      <div class="brand"><MessagesSquare />全信管理中心</div>
      <div class="art"><i /><i /><i /><MessagesSquare /></div>
      <p>BIGCHAT &nbsp; / &nbsp; ADMIN</p>
      <h1>全信管理中心</h1>
    </section>
    <form @submit.prevent="signIn" class="credentials">
      <div class="brand mobile"><MessagesSquare />全信管理中心</div>
      <ShieldCheck class="green" :size="36" />
      <h2>管理员登录</h2>
      <p>使用管理账号和验证器动态码登录</p>
      <label
        >管理员账号<input
          v-model.trim="name"
          autocomplete="username"
          required
          maxlength="40"
          placeholder="请输入账号"
      /></label>
      <label
        >登录密码<input
          v-model="password"
          type="password"
          required
          autocomplete="current-password"
          placeholder="请输入密码"
      /></label>
      <label
        >动态验证码<input
          v-model="otp"
          inputmode="numeric"
          autocomplete="one-time-code"
          required
          pattern="[0-9]{6}"
          maxlength="6"
          placeholder="6 位动态码"
      /></label>
      <p class="red" role="alert">{{ error }}</p>
      <button class="primary" :disabled="loading">
        <LockKeyhole />{{ loading ? '验证中…' : '登录管理中心' }}
      </button>
    </form>
  </div>
  <div v-else class="shell">
    <div v-if="menu" class="mask navmask" @click="menu = false" />
    <aside :inert="!!selected" :class="{ show: menu }">
      <div class="brand"><MessagesSquare />全信管理中心</div>
      <template v-for="(n, i) in nav" :key="n.key">
        <small v-if="['overview', 'users', 'login'].includes(n.key)">{{
          i === 0 ? '工作台' : i === 1 ? '运营与账号' : '系统运维'
        }}</small>
        <button :class="{ chosen: current === n.key }" @click="go(n.key)">
          <component :is="n.icon" />{{ n.title }}
          <b v-if="n.key === 'reports' && reportCount" class="report-badge">{{ reportCount }}</b>
        </button>
      </template>
      <footer>
        <b>{{ owner.slice(0, 1).toUpperCase() }}</b
        ><span>{{ owner }}<small>超级管理员</small></span
        ><button aria-label="退出登录" title="退出登录" @click="logout"><LogOut /></button>
      </footer>
    </aside>
    <main :inert="!!selected || menu">
      <header>
        <button class="mobile" aria-label="菜单" @click="menu = true"><Menu /></button><span>管理中心</span
        ><ChevronRight />{{ title }}
        <div class="space" />
        <span class="sync" v-if="stat">{{ date(stat.now).slice(-8) }} 更新</span>
        <button @click="refresh()" :disabled="loading"><RefreshCw :class="{ spin: loading }" />刷新</button>
      </header>
      <article>
        <button v-if="security?.phase && current !== 'safety'" class="notice safety-warning" @click="go('safety')">
          <ShieldAlert :size="18" />安全模式已开启 · 全站禁止登录
        </button>
        <button v-if="pending.pendingCount && current !== 'recovery'" class="notice" @click="go('recovery')">
          <Bell :size="18" /><span>{{ pending.latestAccount }} 申请了找回密码安全码 · 待处理 {{ pending.pendingCount }} 条</span>
          <ChevronRight :size="17" />
        </button>
        <button v-if="reportCount && current !== 'reports'" class="notice" @click="go('reports')">
          <Flag :size="18" /><span>有 {{ reportCount }} 条举报待处理</span><ChevronRight :size="17" />
        </button>
        <button v-if="storage.mediaBlocked || storage.mediaOffline" role="alert" class="notice safety-warning"
          @click="go(current === 'monitor' ? 'audit' : 'monitor')">
          <ShieldAlert :size="18" />
          <span>{{ storage.mediaBlocked ? '媒体暂停写入 · 请检查磁盘空间和权限' :
            '有 ' + storage.mediaOffline + ' 个媒体盘离线，部分历史文件暂时不可用' }}</span>
          <ChevronRight :size="17" />
        </button>
        <div v-if="storage.mediaSpoolLow" class="alert" role="alert">
          上传临时目录空间不足或已离线，大文件可能无法发送。请恢复暂存盘或释放空间。
        </div>
        <h1>{{ title }}</h1>
        <p class="subtitle">{{ subtitles[current] }}</p>
        <div v-if="error && !selected" class="alert" role="alert">{{ error }}</div>
        <div class="cards" v-if="['overview', 'users'].includes(current)">
          <section v-for="c in cards" :key="c.title">
            <div>
              <span>{{ c.title }}</span
              ><strong>{{ c.n?.toLocaleString() ?? '—' }}</strong>
            </div>
            <i><component :is="c.icon" /></i><small>{{ c.sub }}</small>
          </section>
        </div>
        <template v-if="current === 'safety'">
          <Safety v-if="security" :state="security" @changed="safetyChanged" @failed="fail" @busy="safetyBusy" />
        </template>
        <Square v-else-if="current === 'square'" ref="squareRef" @failed="fail" />
        <GameAdmin v-else-if="current === 'games'" ref="gamesRef" @failed="fail" />
        <template v-else-if="current === 'shop'">
          <StarShopAdmin ref="shopRef" @failed="fail" />
        </template>
        <template v-else-if="current === 'overview'">
          <div class="charts">
            <section>
              <h3>新增注册 <small>近 7 天</small></h3>
              <Chart :data="bars" bars />
            </section>
            <section>
              <h3>实时在线 <small>近 60 分钟 · 每分钟采样</small></h3>
              <Chart :data="stat?.history || []" />
            </section>
          </div>
          <section v-if="stat">
            <h3>账号状态</h3>
            <div class="states">
              <button
                v-for="(n, i) in [stat.total - stat.banned - stat.deleted, stat.banned, stat.deleted]"
                :key="i"
                @click="go('users', i)"
              >
                {{ stateName(i) }} · {{ n }}<ArrowUpRight />
              </button>
            </div>
          </section>
          <p>
            活跃按当天登录、通过身份验证的请求或聊天与游戏操作去重，可能包含后台重连。历史数据从启用采集后开始累计。
          </p>
        </template>
        <template v-else-if="current === 'monitor'">
          <div class="cards meters">
            <section v-for="m in monitor" :key="m.title">
              <div>
                {{ m.title }}<strong>{{ m.n == null ? '—' : m.n + '%' }}</strong>
              </div>
              <progress max="100" :value="m.n ?? 0" />
            </section>
          </div>
          <section v-if="stat">
            <template v-if="stat.mediaDisk">
              <h3>媒体存储</h3>
              <dl>
                <dt>写入状态</dt><dd :class="{red:stat.mediaBlocked}">{{ stat.mediaBlocked ? '暂停上传' : '正常写入' }}</dd>
                <dt>{{ stat.mediaBlocked ? '上次写入盘' : '当前写入盘' }}</dt><dd>{{ stat.mediaDisk }}</dd>
                <dt>可用空间</dt><dd>{{ stat.mediaBlocked ? '—' : ((stat.mediaAvailable || 0) / 1073741824).toFixed(2) + ' GiB' }}</dd>
                <dt>离线媒体盘</dt><dd>{{ stat.mediaOffline || 0 }}</dd>
              </dl>
              <p>每盘预留 10 GiB，空间不足时自动切换。历史文件保留在原盘。</p>
              <button @click="go('audit')">查看切盘及预警日志</button>
            </template>
            <h3>ChatServer 运行信息</h3>
            <dl>
              <dt>运行版本</dt>
              <dd>{{ stat.revision === 'unknown' ? '构建时未获取 Git 版本' : stat.revision }}</dd>
              <dt>编译时间</dt>
              <dd>{{ stat.built }}</dd>
              <dt>启动时间</dt>
              <dd>{{ date(stat.started) }}</dd>
              <dt>在线账号</dt>
              <dd>{{ stat.online }}</dd>
              <dt>工作盘剩余</dt>
              <dd>{{ stat.diskFree != null ? (stat.diskFree / 1073741824).toFixed(2) + ' GB' : '—' }}</dd>
            </dl>
            <p>CPU 需要两次采样。未获取到的指标显示为 —。</p>
          </section>
        </template>
        <section v-else-if="current === 'recovery'">
          <div v-if="!recoveries.length" class="empty">{{ loading ? '正在加载…' : '暂无有效的安全码申请' }}</div>
          <div v-for="row in recoveries" :key="row.id" class="recovery-row">
            <div><strong>{{ row.account }}</strong>
              <div>申请于 {{ date(row.expires - 900000) }} · {{ date(row.expires) }} 到期</div>
            </div>
            <template v-if="revealed?.id === row.id">
              <b>{{ revealed.code }}</b><button @click="conceal">隐藏</button>
            </template>
            <button v-else :disabled="loading" @click="reveal(row)"><KeyRound :size="16" />查看安全码</button>
          </div>
          <div class="pager" v-if="pages > 1">
            <button :disabled="loading || page === 1" @click="movePage(-1)">上一页</button>
            {{ page }} / {{ pages }}
            <button :disabled="loading || page === pages" @click="movePage(1)">下一页</button>
          </div>
        </section>
        <section v-else-if="current === 'reports'" class="list">
          <div class="tools">
            <button :class="{ primary: state !== 1 }" @click="go('reports')">待处理（{{ reportCount }}）</button>
            <button :class="{ primary: state === 1 }" @click="go('reports', 1)">已处理</button>
            <div class="space" /><small>共 {{ total }} 条</small>
          </div>
          <div class="empty" v-if="!reports.length">{{ loading ? '正在加载…' : '暂无举报记录' }}</div>
          <div class="report-row" v-for="r in reports" :key="r.id">
            <div>
              <strong>{{ r.category }}</strong> · 被举报账号 <bdi>{{ r.target }}</bdi>
              <small>#{{ r.id }} · {{ date(r.created) }} · 举报人 <bdi>{{ r.reporter }}</bdi></small>
              <p dir="auto">{{ r.description || '未填写补充说明' }}</p>
              <div v-if="r.decision !== 'pending'" class="review-note">
                <b>{{ r.decision === 'ban' ? (r.expires ? '封禁至 ' + date(r.expires) : '永久封禁') : '不封禁' }}</b>
                · {{ r.reason }}
                <small>{{ r.reviewer }} · {{ date(r.reviewed) }}</small>
              </div>
            </div>
            <button class="link" :disabled="loading" @click="openUser({id: r.targetId}, r)">
              {{ r.decision === 'pending' ? '查看并处理' : '查看详情' }}<ChevronRight />
            </button>
          </div>
          <div v-if="pages > 1" class="pager">
            <button :disabled="loading || page === 1" @click="movePage(-1)">上一页</button>
            {{ page }} / {{ pages }}
            <button :disabled="loading || page === pages" @click="movePage(1)">下一页</button>
          </div>
        </section>
        <section v-else class="list">
          <form class="tools" @submit.prevent="search">
            <div class="search">
              <Search /><input
                type="search"
                v-model="query"
                :placeholder="current === 'users' ? '搜索用户 ID、全信账号或昵称' : '输入完整全信账号'"
                maxlength="50"
              />
            </div>
            <div v-if="current === 'users'" class="select">
              <select aria-label="账号状态" v-model="state" @change="search">
                <option :value="-1">全部状态</option>
                <option :value="3">当前在线</option>
                <option :value="0">正常</option>
                <option :value="1">已封禁</option>
                <option :value="2">已注销</option></select
              ><ChevronDown />
            </div>
            <button class="primary">查询</button><button type="button" @click="go(current)">重置</button>
          </form>
          <div class="scroll">
            <table v-if="current === 'users'">
              <thead>
                <tr>
                  <th>用户 / 全信账号</th>
                  <th>用户 ID</th>
                  <th>账号状态</th>
                  <th>注册时间</th>
                  <th>最近活跃</th>
                  <th>最近登录地（IP）</th>
                  <th>操作</th>
                </tr>
              </thead>
              <tbody>
                <tr v-for="a in people" :key="a.id" @click="openUser(a)">
                  <td>
                    <div class="who">
                      <b :class="'av a' + (Number(a.id) % 4)">{{ Array.from(a.nick || a.account)[0] }}</b>
                      <div>
                        <strong>{{ a.nick || '无昵称' }}</strong
                        ><small>{{ a.account }}</small>
                      </div>
                    </div>
                  </td>
                  <td>{{ a.uid || '—' }}</td>
                  <td>
                    <span :class="'badge s' + a.state">{{ stateName(a.state) }}</span>
                  </td>
                  <td>{{ date(a.created).slice(0, 16) }}</td>
                  <td>
                    <span class="dot" v-if="a.online">在线</span
                    ><span v-else class="last-active">{{ date(a.last).slice(0, 16) }}</span>
                  </td>
                  <td class="login-place">
                    <span>{{ a.lastLogin ? a.lastLoginRegion || '未记录' : '暂无登录记录' }}</span>
                    <small v-if="a.lastLogin">{{ date(a.lastLogin).slice(0, 16) }}</small>
                  </td>
                  <td>
                    <button class="link" @click.stop="openUser(a)">详情与管理<ChevronRight /></button>
                  </td>
                </tr>
              </tbody>
            </table>
            <table v-else>
              <thead>
                <tr>
                  <th>时间（北京）</th>
                  <th>全信账号</th>
                  <th>事件</th>
                  <th>操作方</th>
                  <th>{{ current === 'login' ? '登录地（IP）' : '处理原因 / 截止时间' }}</th>
                </tr>
              </thead>
              <tbody>
                <tr v-for="e in events" :key="e.id">
                  <td>{{ date(e.at) }}</td>
                  <td>{{ e.account || '—' }}</td>
                  <td
                    :class="{
                      red: e.kind === 'mediaFull' || e.kind === 'denied' || e.kind === 'ban' || (e.kind === 'login' && e.code !== 100),
                    }"
                  >
                    {{ result(e) }}
                  </td>
                  <td>{{ e.actor }}</td>
                  <td v-if="e.kind === 'login'" class="wrap">{{ loginRegion(e) }}</td>
                  <td v-else class="wrap">
                    {{ e.reason || '—'
                    }}<small v-if="e.kind === 'ban'">{{ e.expires ? date(e.expires) : '永久' }}</small>
                  </td>
                </tr>
              </tbody>
            </table>
          </div>
          <div v-if="!(current === 'users' ? people : events).length" class="empty">
            {{ loading ? '正在查询…' : error ? '数据不可用' : '暂无匹配记录' }}
          </div>
          <div class="pager">
            共 {{ total }} 条 · 每页 20 条
            <div class="space" />
            <button
              :disabled="page <= 1 || loading"
              aria-label="上一页"
              @click="movePage(-1)"
            >
              <ChevronLeft /></button
            >{{ page }} / {{ pages
            }}<button
              :disabled="page >= pages || loading"
              aria-label="下一页"
              @click="movePage(+1)"
            >
              <ChevronRight />
            </button>
          </div>
        </section>
      </article>
    </main>
    <div v-if="toast" class="toast" role="status">{{ toast }}</div>
    <div class="mask" v-if="selected" @click.self="close">
      <div class="drawer" :inert="!!confirm" role="dialog" aria-modal="true" aria-label="用户详情">
        <header>
          <h3>{{ review ? '举报详情 #' + review.id : '用户详情' }}</h3>
          <div class="space" />
          <button aria-label="关闭" @click="close"><X /></button>
        </header>
        <article>
          <div class="who big">
            <b class="av">{{ Array.from(selected.nick || selected.account)[0] }}</b>
            <div>
              <strong>{{ selected.nick || '无昵称' }}</strong
              ><small>{{ selected.account }} · {{ selected.online ? '在线' : '离线' }}</small>
            </div>
            <div class="space" />
            <span :class="'badge s' + selected.state">{{ stateName(selected.state) }}</span>
          </div>
          <div v-if="selected.state === 1" class="alert">
            {{ selected.reason || '历史封禁，未记录原因' }}<br />{{
              selected.expires ? '解封时间 ' + date(selected.expires) : '无自动解封时间'
            }}
          </div>
          <div v-if="error && !confirm" class="alert">{{ error }}</div>
          <div v-if="review" class="review-note">
            <strong>{{ review.category }}</strong> · 举报人 <bdi>{{ review.reporter }}</bdi>
            <small>{{ date(review.created) }}</small>
            <p dir="auto">{{ review.description || '未填写补充说明' }}</p>
            <template v-if="review.reviewed">
              {{ review.decision === 'ban' ? '封禁' : '不封禁' }} · {{ review.reason }}
              <small>{{ review.reviewer }} · {{ date(review.reviewed) }}</small>
            </template>
          </div>
          <div class="tabs">
            <button
              v-for="(label, key) in { profile: '账号资料', points:'星贝管理', history: '处罚历史', logins: '登录记录' }"
              :key="key"
              :class="{ on: tab === key }"
              @click="tab = key"
            >
              {{ label }}
            </button>
          </div>
          <dl v-if="tab === 'profile'">
            <dt>用户 ID</dt>
            <dd>{{ selected.uid || '—' }}</dd>
            <dt>资料地区</dt>
            <dd>{{ selected.region || '—' }}</dd>
            <dt>个性签名</dt>
            <dd>{{ selected.signature || '—' }}</dd>
            <dt>注册时间</dt>
            <dd>{{ date(selected.created) }}</dd>
            <dt>最近登录</dt>
            <dd>{{ date(selected.lastLogin) }}</dd>
            <dt>登录地（IP）</dt>
            <dd>
              {{ selected.lastLogin ? selected.lastLoginRegion || '未记录' : '暂无登录记录' }}
              <small>按登录时的网络出口估算，可能与实际所在地不同</small>
            </dd>
            <dt>最近活跃</dt>
            <dd>{{ date(selected.last) }}</dd>
            <dt>好友数量</dt>
            <dd>{{ selected.friends }}</dd>
            <dt>所在群聊</dt>
            <dd>{{ selected.groups }}</dd>
          </dl>
          <Points v-else-if="tab === 'points'" :key="selected.id" :user="selected" @failed="fail" />
          <template v-else-if="detail">
            <div
              v-for="e in (tab === 'history' ? detail.history : detail.logins).rows"
              :key="e.id"
              class="event"
            >
              <small>{{ date(e.at) }} · {{ e.actor }}</small
              ><strong>{{ result(e) }}</strong>
              <span v-if="e.kind === 'login' && e.code === 100">登录地（IP）{{ loginRegion(e) }}</span>
              <span v-else>{{ e.reason }}</span>
              <small v-if="e.kind === 'ban'">{{ e.expires ? '至 ' + date(e.expires) : '永久' }}</small>
            </div>
            <p v-if="!(tab === 'history' ? detail.history : detail.logins).total">暂无记录</p>
            <button class="link" @click="go(tab === 'history' ? 'penalty' : 'login', -1, selected.account)">
              查看全部记录<ArrowUpRight />
            </button>
          </template>
        </article>
        <footer>
          <template v-if="review">
            <template v-if="review.decision === 'pending'">
              <button @click="start('dismissReport')">不封禁结案</button>
              <button v-if="selected.state === 0" class="danger" @click="start('banReport')">封禁并结案</button>
              <small v-else>账号{{ stateName(selected.state) }}，结案不会改变账号状态</small>
            </template>
            <button v-else @click="close">返回列表</button>
          </template>
          <template v-else-if="selected.state === 0">
            <small v-if="selected.online" class="reset-hint">在线用户需先强制下线，再重置密码</small>
            <button :disabled="selected.online" @click="start('resetPassword')">重置密码</button>
            <button @click="start('kick')">强制下线</button>
            <button class="danger" @click="start('ban')">封禁账号</button>
          </template>
          <button v-else-if="selected.state === 1" class="primary" @click="start('unban')">解除封禁</button
          ><span v-else>该账号不可操作</span>
        </footer>
      </div>
      <div v-if="confirm" class="mask center">
        <form class="modal" @submit.prevent="apply" role="dialog" aria-modal="true">
          <h3>{{ labels[confirm] }}</h3>
          <p>{{ selected.nick }} · {{ selected.account }}</p>
          <template v-if="confirm === 'ban' || confirm === 'banReport'">
            <label
              >封禁时长<select v-model="duration" @change="permanent = false">
                <option v-for="(m, i) in [60, 1440, 4320, 10080, 43200, -1, 0]" :value="m" :key="m">
                  {{ ['1 小时', '1 天', '3 天', '7 天', '30 天', '自定义截止时间', '永久封禁'][i] }}
                </option>
              </select></label
            >
            <label v-if="duration === -1"
              >截止时间（北京时间）<input type="datetime-local" v-model="until" required
            /></label>
            <label v-if="duration === 0" class="red"
              ><input type="checkbox" required v-model="permanent" /> 确认永久封禁，需手动解除</label
            >
          </template>
          <label
            >处理原因<textarea v-model="reason" maxlength="60" required placeholder="必填，将写入操作审计" />
          </label>
          <p v-if="confirm === 'resetPassword'" class="alert">
            确认将该账号的密码恢复为 <strong>123456</strong>？旧密码和登录凭证将失效。请核实用户身份，并提醒用户登录后立即改密。
          </p>
          <p v-else-if="confirm === 'dismissReport'">仅关闭本条举报，保留账号原有状态和登录会话。</p>
          <p v-else>
            {{
              confirm === 'unban'
                ? '允许重新登录，旧会话保持失效。'
                : '将立即断开聊天与游戏连接，旧登录凭证失效。'
            }}
          </p>
          <div v-if="error" class="alert">{{ error }}</div>
          <footer>
            <button type="button" @click="close" :disabled="saving">取消</button
            ><button :class="confirm === 'unban' || confirm === 'dismissReport' ? 'primary' : 'danger'" :disabled="saving">
              确认{{ labels[confirm] }}
            </button>
          </footer>
        </form>
      </div>
    </div>
  </div>
</template>
