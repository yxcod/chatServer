import { test, expect } from '@playwright/test'
for (const width of [390, 1440]) {
  test('用户管理 ' + width, async ({ page }) => {
    await page.setViewportSize({ width, height: 844 })
    const user = {
      id: '1',
      uid: '10001',
      account: 'fixture',
      nick: '测试用户',
      version: '6',
      state: 0,
      online: true,
    }
    const log = { rows: [], total: 0 }
    const list = { rows: [user], total: 1 }
    const operations: string[] = []
    await page.route('**/api/admin/v1', async (r) => {
      const q = r.request().postDataJSON()
      expect(r.request().headers()['x-bigchat-admin']).toBe('1')
      const json = (
        {
          me: { name: 'test' },
          users: list,
          detail: { ...list, history: log, logins: log },
          overview: { total: 1, online: 1, recent: 1, active: 1, trend: [0, 0, 0, 0, 0, 0, 1] },
        } as Record<string, unknown>
      )[q.action]
      if (!json) {
        expect(q.id).toBe(user.id)
        expect(q.version).toBe(user.version)
        expect(q.reason).toBe('回归验证')
        operations.push(q.action)
        if (q.action === 'ban') {
          expect(q.permanent).toBe(true)
          expect(q.minutes).toBe(0)
          user.state = 1
        } else user.state = 0
        if (q.action === 'kick') user.online = false
        expect(q).not.toHaveProperty('password')
        user.version = String(Number(user.version) + 1)
      }
      await r.fulfill({ json: json || {} })
    })
    await page.goto('/')
    for (const action of ['封禁账号', '解除封禁', '强制下线', '重置密码']) {
      await page.getByText('详情与管理').click()
      if (action === '强制下线') await expect(page.getByText('重置密码', {exact:true})).toBeDisabled()
      await page.getByText(action, { exact: true }).click()
      if (action === '重置密码') await expect(page.locator('.modal')).toContainText('123456')
      if (action === '封禁账号') {
        await page.locator('.modal select').selectOption({ label: '永久封禁' })
        await page.getByRole('checkbox').check()
      }
      await page.locator('textarea').fill('回归验证')
      await page.getByText('确认' + action, { exact: true }).click()
      await expect(page.getByText(action + '成功', { exact: false })).toBeVisible()
    }
    expect(operations).toEqual(['ban', 'unban', 'kick', 'resetPassword'])
    user.state = 2
    await page.getByText('刷新', { exact: true }).click()
    await expect(page.locator('tbody').getByText('已注销', { exact: true })).toBeVisible()
    await page.getByText('详情与管理').click()
    await expect(page.getByText('该账号不可操作')).toBeVisible()
    expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBe(width)
  })
}

for (const width of [390, 1440]) {
  test('安全码提醒、按需查看和隐藏 ' + width, async ({ page }) => {
    await page.setViewportSize({ width, height: 844 })
    const now = Date.now()
    const row = { id: '7', account: 'fixture', expires: now + 900000 }
    let pending = false
    let reads = 0
    await page.clock.install()
    await page.route('**/api/admin/v1', async (r) => {
      const q = r.request().postDataJSON()
      const notice = { pendingCount: pending ? 1 : 0, latestAccount: pending ? row.account : '' }
      if (q.action === 'revealRecovery') {
        expect(q.query).toBe(row.account)
        expect(q.id).toBe(row.id)
        reads++
      }
      const json = ({
        me: { name: 'test', ...notice },
        users: { rows: [], total: 0 },
        overview: { ...notice, now },
        recovery: { ...notice, rows: pending ? [row] : [] },
        revealRecovery: { securityCode: '0023', now },
      } as Record<string, unknown>)[q.action]
      await r.fulfill({ json })
    })
    await page.goto('/')
    await expect(page.getByText('累计注册')).toBeVisible()
    pending = true
    await page.clock.runFor(16000)
    await page.getByText(/fixture 申请了找回密码安全码/).click()
    await expect(page.getByText('查看安全码')).toBeVisible()
    expect(reads).toBe(0)
    await page.getByText('查看安全码').click()
    await expect(page.getByText('0023')).toBeVisible()
    expect(reads).toBe(1)
    expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBe(width)
    await page.clock.runFor(16000)
    await expect(page.getByText('0023')).toHaveCount(0)
    pending = false
    await page.getByText('刷新', { exact: true }).click()
    await expect(page.getByText('暂无有效的安全码申请')).toBeVisible()
  })
}
