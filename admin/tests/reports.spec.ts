import { test, expect } from '@playwright/test'

for (const width of [390, 1440]) {
  test('举报审核和结案 ' + width, async ({ page }) => {
    await page.setViewportSize({ width, height: 844 })
    const user = { id: '8', account: 'subject', state: 0, version: '9', nick: '被举报者' }
    const empty = { total: 0, rows: [] }
    const reports = ['2', '1'].map(id => ({
      id, targetId: '8', target: 'subject', reporter: 'reporter' + id, category: '骚扰辱骂',
      description: '说明 <img src=x> 📨', decision: 'pending', created: Date.now(),
      reviewed: 0, reviewer: '', reason: '',
    }))
    const decisions: string[] = []
    await page.route('**/api/admin/v1', async route => {
      const q = route.request().postDataJSON()
      const reportCount = reports.filter(r => !r.reviewed).length
      if (q.action === 'reports') {
        const rows = reports.filter(r => !!r.reviewed === q.reviewed)
        return route.fulfill({ json: { rows, total: rows.length, reportCount } })
      }
      if (q.action === 'detail') {
        expect(q.id).toBe(user.id)
        return route.fulfill({ json: { total: 1, rows: [user], history: empty, logins: empty } })
      }
      if (['banReport','dismissReport'].includes(q.action)) {
        expect(q.id).toBe(user.id)
        expect(q.version).toBe('9')
        expect(q.reason).toBe('核实完成')
        const r = reports.find(r => r.id === q.reportId)!
        expect(r.reviewed).toBe(0)
        if (q.action === 'banReport') {
          expect(q.minutes).toBe(1440)
          user.state = 1
        }
        Object.assign(r, { reviewed: Date.now(), reviewer: 'test', reason: q.reason,
          decision: q.action === 'banReport' ? 'ban' : 'dismiss' })
        decisions.push(q.action + q.reportId)
        return route.fulfill({ json: {} })
      }
      return route.fulfill({ json: { ...empty, name: 'test', reportCount, trend: [] } })
    })
    await page.goto('/')
    await page.getByText('有 2 条举报待处理').click()
    for (const choice of ['不封禁结案', '封禁并结案']) {
      const row = page.locator('.report-row').first()
      await expect(row).toContainText('说明 <img src=x> 📨')
      await expect(row.locator('img')).toHaveCount(0)
      await row.getByText('查看并处理').click()
      await page.getByText(choice, {exact:true}).click()
      await page.locator('.modal textarea').fill('核实完成')
      await page.getByText('确认' + choice, {exact:true}).click()
      await expect(page.locator('.modal')).toHaveCount(0)
    }
    await expect(page.getByText('暂无举报记录')).toBeVisible()
    expect(decisions).toEqual(['dismissReport2','banReport1'])
    await page.getByText('已处理', {exact:true}).click()
    await expect(page.locator('.review-note')).toHaveCount(2)
    expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBe(width)
  })
}

test('沿用管理中心状态检查提醒新举报，打开列表后才获取内容', async ({ page }) => {
  await page.clock.install()
  let count = 0
  let lists = 0
  await page.route('**/api/admin/v1', async route => {
    const q = route.request().postDataJSON()
    if (q.action === 'reports') {
      lists++
      const rows = Array.from({ length: count }, (_, i) => ({
        id: String(i + 1), reporter: 'sender', target: 'subject', category: '其他',
        description: '举报内容' + (i + 1), created: Date.now(), decision: 'pending',
      }))
      return route.fulfill({ json: { rows, total: count, reportCount: count } })
    }
    await route.fulfill({ json: { name: 'test', rows: [], total: 0, reportCount: count, trend: [] } })
  })
  await page.goto('/')
  await expect(page.getByText('累计注册')).toBeVisible()
  count++
  await page.clock.runFor(16000)
  await expect(page.getByText('有 1 条举报待处理')).toBeVisible()
  expect(lists).toBe(0)
  await page.getByText('有 1 条举报待处理').click()
  await expect(page.getByText('举报内容1')).toBeVisible()
  await page.clock.runFor(16000)
  expect(lists).toBe(1)
  count++
  await page.clock.runFor(16000)
  await expect(page.getByText('举报内容2')).toBeVisible()
  expect(lists).toBe(2)
})
