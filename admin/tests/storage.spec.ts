import { test, expect } from '@playwright/test'

for (const width of [390, 1440]) {
  test('媒体预警、恢复和切盘审计 ' + width, async ({ page }) => {
    await page.setViewportSize({ width, height: 844 })
    let blocked = true
    await page.route('**/api/admin/v1', async r => {
      const q = r.request().postDataJSON()
      const now = Date.now()
      const state = { now, mediaBlocked: blocked, mediaSpoolLow: blocked, mediaDisk: 'E:', mediaAvailable: 22 * 1073741824, mediaOffline: 0 }
      const json = q.action === 'events' ? { rows: [
        { id: '1', at: now, kind: 'mediaSwitch', actor: 'ChatServer', reason: '媒体写入盘由 C: 切换到 E:' },
        { id: '2', at: now, kind: 'mediaFull', actor: 'ChatServer', reason: '没有可用盘' },
        { id: '3', at: now, kind: 'mediaReady', actor: 'ChatServer', reason: '恢复' },
      ], total: 3 } : { name: 'test', ...state, rows: [], total: 0 }
      await r.fulfill({ json })
    })
    await page.goto('/')
    await expect(page.getByText(/上传临时目录空间不足/)).toBeVisible()
    await page.getByText(/媒体暂停写入/).click()
    await expect(page.getByText('暂停上传')).toBeVisible()
    blocked = false
    await page.getByText('刷新', { exact: true }).click()
    await expect(page.getByText('22.00 GiB')).toBeVisible()
    await expect(page.getByText(/媒体暂停写入/)).toHaveCount(0)
    await expect(page.getByText(/上传临时目录空间不足/)).toHaveCount(0)
    await page.getByText('查看切盘及预警日志').click()
    for (const label of ['媒体切盘', '媒体存储预警', '媒体写入恢复'])
      await expect(page.getByText(label, { exact: true })).toBeVisible()
  })
}
