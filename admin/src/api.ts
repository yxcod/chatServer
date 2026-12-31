export type Account = {
  id: string
  uid: string
  account: string
  nick: string
  region: string
  signature: string
  state: number
  online: boolean
  created: number
  last: number
  lastLogin: number
  lastLoginRegion?: string
  friends: number
  groups: number
  version: string
  reason: string
  expires: number
}
export type EventRow = {
  id: string
  kind: string
  actor: string
  account: string
  at: number
  reason: string
  expires: number
  code: number
  loginRegion?: string
}
export type Page<T> = { rows: T[]; total: number }
export type Detail = Page<Account> & { history: Page<EventRow>; logins: Page<EventRow> }
export type SafetyState = { phase: number; generation: number; cleanupError: boolean }
export type Report = {
  id: string
  targetId: string
  target: string
  reporter: string
  category: string
  description: string
  created: number
  decision: 'pending' | 'ban' | 'dismiss'
  reviewed: number
  reviewer: string
  reason: string
  expires: number
}
export type MediaStatus = {
  mediaDisk?: string
  mediaAvailable?: number
  mediaBlocked?: boolean
  mediaSpoolLow?: boolean
  mediaOffline?: number
}
export type Pending = SafetyState & MediaStatus & { reportCount?: number; pendingCount: number; latestAccount?: string }
export type Recovery = { id: string; account: string; expires: number }
export type Stats = Pending & {
  total: number
  banned: number
  deleted: number
  active: number
  recent: number
  online: number
  now: number
  trend: number[]
  history: { at: number; count: number }[]
  cpu?: number
  memory?: number
  diskFree?: number
  diskTotal?: number
  revision: string
  started: number
  built: string
}
export class ApiError extends Error {
  constructor(
    public status: number,
    message: string,
  ) {
    super(message)
  }
}
export async function request<T>(action: string, fields: Record<string, unknown> = {}): Promise<T> {
  const response = await fetch('/api/admin/v1', {
    method: 'POST',
    cache: 'no-store',
    credentials: 'same-origin',
    headers: { 'Content-Type': 'application/json', 'X-BigChat-Admin': '1' },
    body: JSON.stringify({ action, ...fields }),
    signal: AbortSignal.timeout(15000),
  })
  if (!response.ok) {
    const errors: Record<number, string> = {
      400: '请检查输入内容',
      401: action === 'login' ? '账号、密码或动态码不正确，请使用新的验证码' : '会话已过期，请重新登录',
      403: '管理入口未授权，请检查站点和代理配置',
      404: '找不到此账号或管理接口',
      422: action === 'points' ? '用户可用星贝不足' : '管理员密码错误，请重新输入',
      424: '签名密钥缺失或不匹配，未开启安全模式',
      409: action === 'games' ? '游戏版本或操作状态已变化，请重新扫描并核对发布记录'
        : action.startsWith('safety') ? '确认已过期或状态已改变，请刷新后重试'
        : action.endsWith('Report') ? '举报已处理或账号状态已变更，请重新核实' : '账号状态已变更，请刷新详情后重试',
      410: '安全码已失效，请刷新申请列表',
      423: '用户当前在线，请先强制下线，再重新打开账号详情',
      429: '登录尝试过多，请五分钟后再试',
      500: '请求未完成，请检查服务端运行日志',
      503: '服务繁忙，请稍后重试',
    }
    throw new ApiError(response.status, errors[response.status] || '管理服务不可用')
  }
  if (!response.headers.get('content-type')?.includes('application/json'))
    throw new Error('尚未连接管理接口，请检查反向代理')
  return response.json()
}
const dateFormat = new Intl.DateTimeFormat('zh-CN', {
  timeZone: 'Asia/Shanghai',
  year: 'numeric',
  month: '2-digit',
  day: '2-digit',
  hour: '2-digit',
  minute: '2-digit',
  second: '2-digit',
  hourCycle: 'h23',
})
export const date = (ms: number) => (ms ? dateFormat.format(ms).replaceAll('/', '-') : '暂无记录')
export const stateName = (state: number) => ['正常', '已封禁', '已注销'][state] ?? '未知'
export const labels: Record<string, string> = {
  mediaSwitch: '媒体切盘',
  mediaFull: '媒体存储预警',
  mediaReady: '媒体写入恢复',
  grant: '官网分发',
  deduct: '官网扣除',
  driveProduct: '云盘扩容商品变更',
  shopSave: '编辑商城商品',
  shopToggle: '商城商品上下架',
  safetyStart: '开启安全模式',
  safetyCleared: '服务器聊天记录清理完成',
  safetyStop: '关闭安全模式',
  safetyDenied: '安全模式密码校验失败',
  ban: '封禁账号',
  banReport: '封禁并结案',
  dismissReport: '不封禁结案',
  unban: '解除封禁',
  kick: '强制下线',
  resetPassword: '重置密码',
  revealRecovery: '查看找回密码安全码',
  expire: '到期解封',
  view: '查看详情',
  signin: '管理员登录',
  signout: '管理员退出',
  denied: '登录被拒绝',
}
export const result = (row: EventRow) =>
  row.kind === 'login'
    ? (
        {
          100: '登录成功',
          101: '密码错误',
          102: '账号不存在',
          103: '账号封禁',
          104: '账号注销',
          105: '会话创建失败',
        } as Record<number, string>
      )[row.code] || '登录失败'
    : labels[row.kind]

export const loginRegion = (row: EventRow) =>
  row.code === 100 ? row.loginRegion || '未记录' : '—'
