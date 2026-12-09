import { expect, test } from '@playwright/test'
import type { Suggestion } from '../src/core/libCHelperWeb'

test('expands legal block state values before selecting a property', async ({ page }) => {
  await page.setViewportSize({ width: 320, height: 640 })
  await page.goto('/')
  await expect(page.getByText('欢迎使用CHelper')).toBeVisible()
  const editor = page.getByRole('textbox', { name: '命令输入' })
  const list = page.getByRole('listbox', { name: '命令补全' })
  await editor.fill('setblock ~~~ activator_rail[')

  const option = (title: string) =>
    list.getByRole('option').filter({ has: page.getByText(title, { exact: true }) })
  const power = option('"rail_data_bit"')
  await expect(power.locator('span')).toHaveText(['true：收到红石信号', 'false：没有红石信号'])
  const directions = option('"rail_direction"').locator('span')
  await expect(directions).toHaveText([
    '0：南北水平',
    '1：东西水平',
    '2：西低东高',
    '3：东低西高',
    '4：南低北高',
    '5：北低南高',
  ])
  const positions = await directions.evaluateAll((items) =>
    items.map((item) => item.getBoundingClientRect().top),
  )
  expect(new Set(positions).size).toBeGreaterThan(1)

  await power.click()
  await option('=').click()
  await expect(list.getByText('false', { exact: true })).toBeVisible()
  await expect(list.getByText('（默认值）没有红石信号', { exact: true })).toBeVisible()
})

for (const mode of ['lock_in_inventory', 'lock_in_slot']) {
  test(`applies the ${mode} item lock completion in Wasm`, async ({ page }) => {
    await page.goto('/')
    await expect(page.getByText('欢迎使用CHelper')).toBeVisible()
    const editor = page.getByRole('textbox', { name: '命令输入' })
    const list = page.getByRole('listbox', { name: '命令补全' })
    const command = 'give @p acacia_boat 1 0 {"minecraft:item_lock":{"mode":"'

    await editor.fill(command)
    await list.getByText(mode, { exact: true }).click()
    await expect(editor).toHaveText(command + mode)
    await expect(list.getByText('"', { exact: true })).toBeVisible()
    await expect(page.getByText('CHelper 内核加载失败')).toBeHidden()
  })
}

test('applies item lock completion inside deeply nested execute commands in Wasm', async ({
  page,
  context,
}) => {
  await context.grantPermissions(['clipboard-read', 'clipboard-write'])
  await page.goto('/')
  await expect(page.getByText('欢迎使用CHelper')).toBeVisible()
  const editor = page.getByRole('textbox', { name: '命令输入' })
  const list = page.getByRole('listbox', { name: '命令补全' })
  const command =
    'execute as @s run '.repeat(256) + 'give @p acacia_boat 1 0 {"minecraft:item_lock":{"mode":"'

  await editor.fill(command)
  await list.getByText('lock_in_slot', { exact: true }).click()
  await expect(list.getByText('"', { exact: true })).toBeVisible()
  await expect(page.getByText('应用补全失败')).toBeHidden()
  await page.getByRole('button', { name: '复制' }).click()
  await expect
    .poll(() => page.evaluate(() => navigator.clipboard.readText()))
    .toBe(command + 'lock_in_slot')
})

test('reports a completion error with its own title and preserves the command on retry', async ({
  page,
}) => {
  await page.addInitScript(() => {
    const send = Worker.prototype.postMessage
    Worker.prototype.postMessage = function (...args: Parameters<Worker['postMessage']>) {
      const { id, kind } = args[0] as { id: number; kind: string }
      if (kind === 'apply') {
        Worker.prototype.postMessage = send
        queueMicrotask(() => {
          this.dispatchEvent(
            new MessageEvent('message', { data: { id, error: 'memory access out of bounds' } }),
          )
        })
        return
      }
      Reflect.apply(send, this, args)
    }
  })
  await page.goto('/')
  await expect(page.getByText('欢迎使用CHelper')).toBeVisible()
  const editor = page.getByRole('textbox', { name: '命令输入' })
  const command = 'give @s minecraft:diam'
  await editor.fill(command)
  await page
    .getByRole('option', { name: /minecraft:diamond/ })
    .first()
    .click()

  const alert = page.getByRole('alert').filter({ hasText: '应用补全失败' })
  await expect(alert).toContainText('memory access out of bounds')
  await expect(page.getByText('CHelper 内核加载失败')).toBeHidden()
  await expect(editor).toHaveText(command)
  await alert.getByRole('button', { name: '重试' }).click()
  await expect(alert).toBeHidden()
  await expect(editor).toHaveText(command)
})

test('identifies the failed resource branch and retries with a fresh pack', async ({ page }) => {
  await page.route(
    '**/*.cpack',
    (route) => route.fulfill({ body: Buffer.from([0]), contentType: 'application/octet-stream' }),
    { times: 1 },
  )
  await page.goto('/')
  const alert = page.getByRole('alert').filter({ hasText: 'CHelper 内核加载失败' })
  await expect(alert).toContainText(/资源包初始化失败（正式版-实验性玩法 .+）/)
  await alert.getByRole('button', { name: '重试' }).click()
  await expect(page.getByText('欢迎使用CHelper')).toBeVisible()
  await expect(alert).toBeHidden()
})

test('retries failed Wasm initialization without reloading the page', async ({ page }) => {
  await page.addInitScript(() => {
    const send = Worker.prototype.postMessage
    Worker.prototype.postMessage = function (...args: Parameters<Worker['postMessage']>) {
      const message: { kind?: string } = args[0]
      if (message.kind === 'load') {
        Worker.prototype.postMessage = send
        document.documentElement.dataset.loadHeld = 'true'
        window.addEventListener('release-held-load', () => Reflect.apply(send, this, args), {
          once: true,
        })
        return
      }
      Reflect.apply(send, this, args)
    }
  })
  const spawned = page.waitForEvent('worker', (worker) => worker.url().includes('CommandWorker'))
  await page.goto('/')
  await expect(page.locator('html')).toHaveAttribute('data-load-held', 'true')
  const worker = await spawned
  await worker.evaluate(() => {
    const { instantiate, instantiateStreaming } = WebAssembly
    globalThis.addEventListener(
      'restore-wasm-instantiation',
      () => {
        WebAssembly.instantiate = instantiate
        WebAssembly.instantiateStreaming = instantiateStreaming
      },
      { once: true },
    )
    const fail = () => Promise.reject(new Error('测试 Wasm 初始化失败'))
    WebAssembly.instantiate = fail
    WebAssembly.instantiateStreaming = fail
  })
  await page.evaluate(() => window.dispatchEvent(new Event('release-held-load')))
  await expect(page.getByText('CHelper 内核加载失败')).toBeVisible()
  const navigationStart = await page.evaluate(() => performance.timeOrigin)

  await worker.evaluate(() => globalThis.dispatchEvent(new Event('restore-wasm-instantiation')))
  await page.getByRole('button', { name: '重试' }).click()
  await expect(page.getByText('欢迎使用CHelper')).toBeVisible()
  await expect(page.getByRole('button', { name: '重试' })).toBeHidden()
  expect(await page.evaluate(() => performance.timeOrigin)).toBe(navigationStart)
})

for (const failure of ['missing', 'blocked', 'script error', 'silent'] as const) {
  test(`analyzes on the page when the Worker is ${failure}`, async ({ page }) => {
    if (failure === 'script error') {
      await page.route(
        (url) =>
          /\/CommandWorker-[\w-]+\.js$/.test(url.pathname) ||
          (url.pathname.endsWith('/CommandWorker.ts') && url.searchParams.has('worker_file')),
        (route) => route.abort(),
      )
    } else {
      await page.addInitScript((mode) => {
        if (mode === 'missing') {
          Object.defineProperty(window, 'Worker', { value: undefined })
          Object.defineProperty(AbortSignal.prototype, 'throwIfAborted', { value: undefined })
        } else if (mode === 'blocked') {
          window.Worker = new Proxy(Worker, {
            construct() {
              throw new DOMException('Worker is blocked', 'SecurityError')
            },
          })
        } else {
          const idleScript = 'data:text/javascript,'
          window.Worker = new Proxy(Worker, {
            construct(NativeWorker) {
              return new NativeWorker(idleScript)
            },
          })
        }
      }, failure)
    }

    await page.goto('/')
    await expect(page.getByText('欢迎使用CHelper')).toBeVisible({ timeout: 12_000 })
    await expect(page.getByText('CHelper 内核加载失败')).toBeHidden()
    const editor = page.getByRole('textbox', { name: '命令输入' })
    const command = 'give @s minecraft:diam'
    await editor.fill(command)
    await page
      .getByRole('option', { name: /minecraft:diamond/ })
      .first()
      .click()
    await expect(editor).toHaveText(/give @s minecraft:diamond\s*$/)
    await editor.press('ControlOrMeta+z')
    await expect(editor).toHaveText(command)
  })
}

test('retries a failed page-thread resource load and keeps the command', async ({ page }) => {
  await page.addInitScript(() => Object.defineProperty(window, 'Worker', { value: undefined }))
  await page.route('**/*.cpack', (route) => route.fulfill({ status: 503 }), { times: 1 })
  await page.goto('/')
  await expect(page.getByText('CHelper 内核加载失败')).toBeVisible()
  const editor = page.getByRole('textbox', { name: '命令输入' })
  await editor.fill('give @s minecraft:diam')
  await page.getByRole('button', { name: '重试' }).click()
  await expect(page.getByRole('option', { name: /minecraft:diamond/ }).first()).toBeVisible()
  await expect(page.getByText('CHelper 内核加载失败')).toBeHidden()
  await expect(editor).toHaveText('give @s minecraft:diam')
})

test('recovers the open command if the Worker fails after startup', async ({ page }) => {
  const spawned = page.waitForEvent('worker', (worker) => worker.url().includes('CommandWorker'))
  await page.goto('/')
  const worker = await spawned
  await expect(page.getByText('欢迎使用CHelper')).toBeVisible()
  const editor = page.getByRole('textbox', { name: '命令输入' })
  await editor.fill('give @s minecraft:diam')
  await expect(page.getByRole('option', { name: /minecraft:diamond/ }).first()).toBeVisible()

  const closed = new Promise<void>((resolve) => worker.once('close', () => resolve()))
  await worker.evaluate(() => {
    setTimeout(() => {
      throw new Error('测试 Worker 运行失败')
    }, 20)
  })
  await closed
  await expect(editor).toHaveText('give @s minecraft:diam')
  await editor.fill('give @s minecraft:ston')
  await expect(page.getByRole('option', { name: /minecraft:stone/ }).first()).toBeVisible()
  await expect(page.getByText('CHelper 内核加载失败')).toBeHidden()
  expect(page.workers()).toHaveLength(0)
})

test('keeps editing while analysis is pending and drops an older document result', async ({
  page,
}) => {
  await page.addInitScript(() => {
    const send = Worker.prototype.postMessage
    Worker.prototype.postMessage = function (...args: Parameters<Worker['postMessage']>) {
      const message: { kind?: string; args?: { text?: string } } = args[0]
      if (message.kind === 'analyze' && message.args?.text?.startsWith('tellraw @s ')) {
        document.documentElement.dataset.analysisHeld = 'true'
        window.addEventListener('release-held-analysis', () => Reflect.apply(send, this, args), {
          once: true,
        })
        return
      }
      Reflect.apply(send, this, args)
    }
  })
  await page.goto('/')
  await expect(page.getByText('欢迎使用CHelper')).toBeVisible()
  const editor = page.getByRole('textbox', { name: '命令输入' })
  const oldCommand = 'tellraw @s {"rawtext":[{"text":"' + '旧命令'.repeat(2000) + '"}]}'
  await editor.fill(oldCommand)
  await expect(page.locator('html')).toHaveAttribute('data-analysis-held', 'true')

  const newCommand = 'give @s minecraft:diam'
  await editor.fill(newCommand)
  await expect(editor).toHaveText(newCommand)
  await page.evaluate(() => {
    const header = document.querySelector('header')!
    new MutationObserver(() => {
      if (header.textContent?.includes('tellraw')) {
        document.documentElement.dataset.staleAnalysisRendered = 'true'
      }
    }).observe(header, { childList: true, characterData: true, subtree: true })
    window.dispatchEvent(new Event('release-held-analysis'))
  })
  await expect(page.getByRole('option', { name: /minecraft:diamond/ }).first()).toBeVisible()
  await expect(page.locator('html')).not.toHaveAttribute('data-stale-analysis-rendered', 'true')
})

test('loads every bundled resource pack with the generated Wasm core', async ({ page }) => {
  const errors: string[] = []
  page.on('pageerror', (error) => errors.push(error.message))
  await page.goto('/')

  const results = await page.evaluate(async () => {
    const modulePath = '/src/core/CPackManager.ts'
    const { ALL_BRANCH, getCore } = await import(/* @vite-ignore */ modulePath)
    const results = []
    for (const branch of ALL_BRANCH) {
      const core = await getCore(branch)
      try {
        const context = core.createContext('say hello')
        try {
          results.push({ branch, command: context.getCommand(), errors: context.getErrorReasons() })
        } finally {
          context.release()
        }
      } finally {
        core.release()
      }
    }
    return results
  })

  expect(results).toHaveLength(6)
  for (const result of results) {
    expect(result.command, result.branch).toBe('say hello')
    expect(result.errors, result.branch).toEqual([])
  }
  expect(errors).toEqual([])
})

test('keeps UTF-16 code units and owns the syntax snapshot across Wasm calls', async ({ page }) => {
  await page.goto('/')
  const result = await page.evaluate(async () => {
    const modulePath = '/src/core/CPackManager.ts'
    const { getCore, DEFAULT_BRANCH } = await import(/* @vite-ignore */ modulePath)
    const core = await getCore(DEFAULT_BRANCH)
    try {
      const command = 'say ' + 'a'.repeat(8187) + '🙂\ud800 end'
      const original = core.createContext(command)
      try {
        const tokens: Uint8Array = original.getSyntaxTokens()
        const expected = tokens.slice()
        const roundTrip = original.getCommand() === command
        const nextCommand = '\uFEFFgive @s minecraft:stone ' + 'a'.repeat(300) + '🙂'
        const next = core.createContext(nextCommand)
        try {
          next.getSyntaxTokens()
          return {
            roundTrip: roundTrip && next.getCommand() === nextCommand,
            ownsTokens:
              tokens instanceof Uint8Array &&
              tokens.length === command.length &&
              tokens.every((token, index) => token === expected[index]),
          }
        } finally {
          next.release()
        }
      } finally {
        original.release()
      }
    } finally {
      core.release()
    }
  })
  expect(result).toEqual({ roundTrip: true, ownsTokens: true })
})

test('exposes typed previews through both Wasm suggestion readers', async ({ page }) => {
  await page.goto('/')
  const previews = await page.evaluate(async () => {
    const modulePath = '/src/core/CPackManager.ts'
    const { getCore } = await import(/* @vite-ignore */ modulePath)
    const core = await getCore('release-vanilla')
    try {
      return [
        ['give @s diamond', 'diamond'],
        ['setblock ~ ~ ~ minecraft:dirt', 'minecraft:dirt'],
        ['playsound random.levelup', 'random.levelup'],
        ['playsound dig.stone', 'dig.stone'],
        ['camera @s set minecraft:free ease 1 in_quad', 'in_quad'],
        ['give @s blue_dye', 'blue_dye'],
        ['effect @s speed', 'speed'],
        ['give @s command_block', 'command_block'],
        ['setblock ~ ~ ~ minecraft:chain_command_block', 'minecraft:chain_command_block'],
        ['playsound mob.imitate.blaze', 'mob.imitate.blaze'],
        ['summon minecraft:zombie', 'minecraft:zombie'],
        ['setblock ~ ~ ~ air', 'air'],
        ['give @s minecraft:air', 'minecraft:air'],
      ].map(([command, id]) => {
        const context = core.createContext(command)
        try {
          const item = context
            .getAllSuggestions(command.length)
            .find((entry: Suggestion) => entry.title === id)
          const single = item && context.getSuggestion(command.length, item.id)
          return [item?.preview, single?.preview]
        } finally {
          context.release()
        }
      })
    } finally {
      core.release()
    }
  })
  expect(previews.map(([entry]) => entry?.kind)).toEqual([
    'icon',
    'icon',
    'audio',
    'audio',
    'easing',
    'icon',
    'icon',
    'icon',
    'icon',
    'audio',
    'icon',
    'icon',
    'icon',
  ])
  for (const [entry, single] of previews) {
    expect(single).toEqual(entry)
    if (entry.kind === 'icon')
      expect(entry.value).toMatch(/^https:\/\/zh\.minecraft\.wiki\/images\/[^/]+\.(png|gif|webp)$/)
    if (entry.kind === 'audio')
      expect(entry.value).toMatch(/^https:\/\/zh\.minecraft\.wiki\/images\/[^/]+\.(ogg|wav)$/)
  }
  expect(previews[4][0].value).toBe('in_quad')
  expect(previews[5][0].value).toMatch(/blue-dye\.png$/)
  expect(previews[7][0].value).toMatch(/\/Impulse_Command_Block\.gif$/)
  expect(previews[8][0].value).toMatch(/\/Chain_Command_Block\.gif$/)
})

test('uses verified Wiki files for missing previews in each edition', async ({ page }) => {
  await page.goto('/')
  const previews = await page.evaluate(async () => {
    const modulePath = '/src/core/CPackManager.ts'
    const { getCore } = await import(/* @vite-ignore */ modulePath)
    const cases = [
      ['release-vanilla', 'playsound note.bassattack', 'note.bassattack'],
      ['release-vanilla', 'playsound block.shelf.break', 'block.shelf.break'],
      ['beta-vanilla', 'give @s poplar_hanging_sign', 'poplar_hanging_sign'],
      ['beta-vanilla', 'playsound block.comparator.click', 'block.comparator.click'],
      ['beta-vanilla', 'playsound place.hanging_sign', 'place.hanging_sign'],
      ['beta-experiment', 'playsound mob.baby_nautilus.swim', 'mob.baby_nautilus.swim'],
      ['netease-vanilla', 'give @s iron_chain', 'iron_chain'],
      [
        'netease-experiment',
        'playsound trial_spawner.charge_activate',
        'trial_spawner.charge_activate',
      ],
    ]
    const previews = []
    for (const [branch, command, id] of cases) {
      const core = await getCore(branch)
      try {
        const context = core.createContext(command)
        try {
          const suggestion = context
            .getAllSuggestions(command.length)
            .find((entry: Suggestion) => entry.title === id)
          previews.push(suggestion?.preview)
        } finally {
          context.release()
        }
      } finally {
        core.release()
      }
    }
    return previews
  })
  expect(previews).toEqual([
    { kind: 'audio', value: expect.stringMatching(/\/Note\.bassattack\.wav$/) },
    { kind: 'audio', value: expect.stringMatching(/\/Chiseled_Bookshelf_break1\.ogg$/) },
    { kind: 'icon', value: expect.stringMatching(/\/BlockSprite_poplar-hanging-sign\.png$/) },
    { kind: 'audio', value: expect.stringMatching(/\/[^/]+\.(ogg|wav)$/) },
    { kind: 'audio', value: expect.stringMatching(/\/Hanging_Sign_break1\.ogg$/) },
    { kind: 'audio', value: expect.stringMatching(/\/Mob\.nautilus\.swim2\.wav$/) },
    { kind: 'icon', value: expect.stringMatching(/\/Iron_Chain_%28UD%29_BE1\.png$/) },
    { kind: 'audio', value: expect.stringMatching(/\/Trial_Spawner_ominous_activate\.ogg$/) },
  ])
})
