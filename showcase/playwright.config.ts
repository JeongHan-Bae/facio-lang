import { defineConfig } from '@playwright/test';

export default defineConfig({
  testDir: './tests',
  testMatch: 'breakout-game.spec.ts',
  timeout: 30_000,
  use: {
    browserName: 'chromium',
    headless: true,
  },
  projects: [
    { name: 'dev', use: { baseURL: 'http://127.0.0.1:15173/' } },
    { name: 'built-nested', use: { baseURL: 'http://127.0.0.1:15174/dist/' } },
  ],
  webServer: [
    {
      command: 'npm run dev -- --port 15173 --strictPort',
      url: 'http://127.0.0.1:15173',
      reuseExistingServer: false,
      timeout: 30_000,
    },
    {
      command: 'npm run preview:nested',
      url: 'http://127.0.0.1:15174/dist/index.html',
      reuseExistingServer: false,
      timeout: 30_000,
    },
  ],
});
