import { defineConfig } from '@playwright/test';

export default defineConfig({
    testDir: './test',
    timeout: 120_000,
    workers: 1,
    use: {
        baseURL: 'http://127.0.0.1:8170',
        launchOptions: { args: ['--enable-unsafe-swiftshader'] },
        screenshot: 'only-on-failure',
    },
    webServer: {
        command: 'python preview_server.py --no-open --port 8170',
        url: 'http://127.0.0.1:8170/api/library',
        timeout: 30_000,
    },
});
