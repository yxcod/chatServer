import {test, expect} from '@playwright/test'

for(const width of [390,1280]) test('扩容商品管理 '+width,async({page})=>{
  await page.setViewportSize({width,height:860})
  let items: Record<string, unknown>[]=[]
  await page.route('**/api/admin/v1',async r=>{
    const q=r.request().postDataJSON()
    if(q.action==='driveProducts'){
      if(q.op==='save')items=[{...q,sku:1,revision:q.revision+1,changed:Date.now()}]
      return r.fulfill({json:{products:items}})
    }
    const mock:Record<string,unknown>={me:{name:'test'},overview:{total:1,online:1,trend:[0,0,0,0,0,0,1]},users:{rows:[],total:0},points:{suites:[],effects:[]}}
    return r.fulfill({json:mock[q.action]||{}})
  })
  await page.goto('/')
  if(width===390)await page.getByRole('button',{name:'菜单',exact:true}).click()
  await page.getByText('商城管理',{exact:true}).first().click()
  await page.getByRole('button',{name:'云盘扩容'}).click()
  await page.getByText('新增扩容商品').click()
  await page.getByLabel('商品名称').fill('影像收藏包')
  await page.getByLabel('每次增加容量').fill('30')
  await page.getByLabel('售价').fill('208')
  await page.getByLabel('上架销售').check()
  await page.getByText('保存并上架').click()
  await expect(page.locator('.storage article')).toContainText('+30 GB')
  await expect(page.locator('.storage article')).toContainText('208 星贝')
  await page.getByRole('button',{name:'下架',exact:true}).click()
  await expect(page.locator('.storage article')).toContainText('已下架')
  await page.getByRole('button',{name:'编辑',exact:true}).click()
  await page.getByLabel('售价').fill('158')
  await page.getByLabel('上架销售').check()
  await page.getByText('保存并上架').click()
  await expect(page.locator('.storage article')).toContainText('158 星贝')
  if(process.env.QX_DRIVE_PREVIEW)await page.screenshot({path:'/tmp/shop137-'+width+'.png'})
  expect(await page.evaluate(()=>document.documentElement.scrollWidth)).toBeLessThanOrEqual(width)
})
