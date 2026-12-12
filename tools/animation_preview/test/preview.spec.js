import { expect, test } from '@playwright/test';

// Starting PowerShell and loading the native decoder can exceed 5 s on a cold machine.
const decodeOptions = { timeout: 30_000 };

test('decodes Ichimonji and scrubs the native rig', async ({ page }) => {
    const errors = [];
    page.on('pageerror', error => errors.push(error.message));
    await page.goto('/');
    await expect(page.getByRole('heading', { name: 'Ichimonji' })).toBeVisible();
    await expect(page.locator('#status')).toContainText(/146 joints · 95 frames/, decodeOptions);
    await expect(page.locator('#viewport canvas')).toBeVisible();
    await page.getByRole('button', { name: 'Pause' }).click();
    await page.getByRole('slider', { name: 'Timeline' }).fill('1.33');
    await expect(page.locator('#clock')).toHaveText('1.33 / 3.13 s');
    await page.getByRole('searchbox').fill('sword thrust');
    await page.getByRole('button', { name: 'Sword thrust' }).click();
    await expect(page.locator('#status')).toContainText('66 frames', decodeOptions);
    expect(errors).toEqual([]);
});

test('loads a different native character from the full extraction', async ({ page, request }) => {
    const catalog = await (await request.get('/api/library')).json();
    const enemy = catalog.clips.find(clip => clip.character === 'c1050');
    test.skip(!enemy, 'The default extraction contains Wolf only.');
    await page.goto('/');
    await page.selectOption('#character', enemy.character);
    await page.getByRole('searchbox').fill(enemy.name);
    await page.getByRole('button', { name: new RegExp(enemy.name) }).first().click();
    await expect(page.locator('#status')).toContainText(/\d+ joints · \d+ frames/, decodeOptions);
});

test('bakes a textured Ichimonji model and scrubs the actual GLB', async ({ page, request }, info) => {
    const catalog = await (await request.get('/api/library')).json();
    test.skip(!catalog.banana, 'Banana Agent and the UEFormat importer are not installed locally.');
    const imageErrors = [];
    page.on('console', message => {
        if (message.type() === 'error' && /blob:|texture|GLTFLoader/i.test(message.text())) imageErrors.push(message.text());
    });
    await page.goto('/');
    await expect(page.locator('#status')).toContainText('95 frames', decodeOptions);
    const download = page.waitForResponse(response => /\/api\/clip\/\d+\/banana$/.test(response.url()));
    await page.selectOption('#mode', 'banana');
    const response = await download;
    expect(response.ok(), response.ok() ? '' : await response.text()).toBeTruthy();
    const glb = await response.body();
    expect(glb.subarray(0, 4).toString('ascii')).toBe('glTF');
    const jsonLength = glb.readUInt32LE(12);
    const metadata = JSON.parse(glb.subarray(20, 20 + jsonLength));
    expect(metadata.animations).toHaveLength(1);
    expect(metadata.animations[0].channels.length).toBeGreaterThan(15);
    expect(metadata.skins.length).toBeGreaterThanOrEqual(2);
    expect(metadata.images).toHaveLength(2);
    await expect(page.locator('#status')).toContainText('Textured retarget');
    await page.getByRole('slider').fill('1.33');
    await expect(page.getByRole('button', { name: 'Play', exact: true })).toBeEnabled();
    const transport = await page.locator('.transport').boundingBox();
    expect(transport.y + transport.height).toBeLessThanOrEqual(page.viewportSize().height);
    expect(imageErrors).toEqual([]);
    await page.screenshot({ path: info.outputPath('ichimonji-viewport.png') });
});
