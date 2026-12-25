import { test, expect } from '@playwright/test'

for (const width of [390,1440]) {
  test('星贝调整与流水 '+width,async({page})=>{
    await page.setViewportSize({width,height:844})
    let balance=80
    const list={rows:[{id:'7',account:'fixture',nick:'小夏',state:0}],total:1}
    const keys=new Set()
    const rows:Record<string,unknown>[]=[]
    await page.route('**/api/admin/v1',async route=>{
      const q=route.request().postDataJSON()
      if(q.action==='points'){
        expect(q.id).toBe('7')
        if(q.op==='list') return route.fulfill({json:{balance,pending:0,rows,more:false}})
        expect(q.note).toBe('测试奖励')
        expect(q.amount).toBe(10)
        expect(q.key).toHaveLength(36)
        expect(keys.has(q.key)).toBe(false)
        keys.add(q.key)
        const delta=q.op==='grant'?10:-10
        balance+=delta
        rows.unshift({id:String(keys.size),kind:q.op,delta,after:balance,at:Date.now(),note:q.note})
        return route.fulfill({json:{code:100}})
      }
      const data:Record<string,unknown>={me:{name:'test'},users:list,detail:list,overview:{total:1,online:1,trend:[0,0,0,0,0,0,1]}}
      await route.fulfill({json:data[q.action]||{}})
    })
    await page.goto('/')
    await page.getByText('详情与管理').click()
    await page.getByText('星贝管理').click()
    await expect(page.locator('.balance b')).toHaveText('80')
    await expect(page.locator('.balance')).toContainText('可用星贝')
    await expect(page.locator('.star-shell')).toHaveJSProperty('naturalWidth',128)
    for(const op of ['grant','deduct']){
      await page.getByLabel('调整类型').selectOption(op)
      await page.getByPlaceholder('星贝数量').fill('10')
      await page.getByPlaceholder('操作原因（用户可见）').fill('测试奖励')
      await page.getByText('核对调整').click()
      await expect(page.locator('.review')).toContainText('10 枚星贝')
      await page.getByText(op==='grant'?'确认官网分发':'确认官网扣除').click()
      await expect(page.locator('.balance b')).toHaveText(op==='grant'?'90':'80')
      await expect(page.locator('.entry').first()).toContainText(op==='grant'?'官网分发 +10':'官网扣除 -10')
    }
    expect(keys.size).toBe(2)
    expect(await page.locator('.drawer article').evaluate(el=>el.scrollWidth<=el.clientWidth)).toBe(true)
  })
}
