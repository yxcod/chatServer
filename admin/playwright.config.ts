import { defineConfig } from '@playwright/test'
export default defineConfig({
  testDir: 'tests',
  use: { channel: 'chrome', baseURL: 'http://127.0.0.1:5188' },
  webServer: {
    command: 'node node_modules/vite/bin/vite.js --host 127.0.0.1 --port 5188 --strictPort',
    url: 'http://127.0.0.1:5188',
  },
})
