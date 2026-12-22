import { test, expect } from '@playwright/test'

for (const width of [390, 1440]) {
  test('安全模式必须二次验证、等待十秒且手动确认 ' + width, async ({ page }) => {
    await page.setViewportSize({ width, height: 900 })
    await page.clock.install()
    let phase = 0
    const operations: string[] = []
    await page.route('**/api/admin/v1', async (route) => {
      const q = route.request().postDataJSON()
      let json: Record<string, unknown> = { name: 'fixture', pendingCount: 0, rows: [], total: 0 }
      if (q.action === 'safetyPrepare') {
        expect(q.password).toBe('test-only')
        expect(q).not.toHaveProperty('otp')
        json.ticket = 'once'
      }
      if (q.action === 'safetyStart') {
        expect(q.ticket).toBe('once')
        expect(q).not.toHaveProperty('password')
        operations.push(q.action)
        phase = 2
      }
      if (q.action === 'safetyStop') {
        expect(q.password).toBe('test-only')
        operations.push(q.action)
        phase = 0
      }
      await route.fulfill({ json: { ...json, phase, generation: phase ? 1700000000000 : 0 } })
    })
    await page.goto('/')
    if (width === 390) await page.getByLabel('菜单').click()
    await page.getByRole('button', { name: '安全模式', exact: true }).click()
    const pwd = page.getByLabel('再次输入管理员登录密码')
    await pwd.fill('test-only')
    await page.getByText('验证密码并开始倒计时').click()
    const start = page.getByText('确认开启并删除聊天记录')
    await expect(start).toBeDisabled()
    await page.clock.runFor(9000)
    await expect(start).toBeDisabled()
    await page.clock.runFor(1500)
    await expect(start).toBeEnabled()
    expect(operations).toEqual([])
    await start.click()
    await expect(page.getByText(/正在分批清理/)).toBeVisible()
    await expect(page.getByText('关闭安全模式', { exact: true })).toHaveCount(0)
    phase = 1
    await page.getByText('刷新', { exact: true }).click()
    await expect(pwd).toHaveValue('')
    await pwd.fill('test-only')
    await page.getByText('关闭安全模式', { exact: true }).click()
    await expect(page.getByText('安全模式已关闭')).toBeVisible()
    expect(operations).toEqual(['safetyStart', 'safetyStop'])
    expect(await page.evaluate(() => document.documentElement.scrollWidth)).toBe(width)
  })
}
