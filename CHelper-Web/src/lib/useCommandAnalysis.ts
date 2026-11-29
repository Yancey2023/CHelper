import { onBeforeUnmount, ref, shallowReactive, shallowRef } from 'vue'
import { DEFAULT_BRANCH } from '@/core/CPackManager'
import type { Branch } from '@/core/CPackManager'
import { CommandWorkerClient } from '@/core/CommandWorkerClient'
import { suggestionPageSize } from '@/core/CommandWorkerProtocol'
import type { CommandWorkerCalls } from '@/core/CommandWorkerProtocol'
import type { Suggestion } from '@/core/libCHelperWeb'
import type { EditorCompletion, EditorValue } from '@/types'

type Analysis = NonNullable<CommandWorkerCalls['analyze']['result']>

interface SuggestionList {
  revision: number
  indices: number[]
  read: (index: number) => Suggestion | null | undefined
  cachedTitle: (index: number) => string
}

export function useCommandAnalysis() {
  const activeBranch = ref<Branch>()
  const loadError = ref('')
  const structure = ref('CHelper正在加载中，请稍候')
  const paramHint = ref('作者：Yancey')
  const errorReason = ref('')
  const suggestions = shallowRef<SuggestionList>()
  const editorValue = shallowRef<EditorValue>({ text: '', selectionStart: 0, selectionEnd: 0 })
  const emptyTokens = new Uint8Array()
  const syntaxTokens = shallowRef<Uint8Array>(emptyTokens)

  let client: CommandWorkerClient | undefined
  let session: number | undefined
  let loadRequest = 0
  let requestedBranch = DEFAULT_BRANCH
  let failedBranch: Branch | undefined
  let documentVersion = 0
  let workerDocument: number | undefined
  let revision = 0
  let analyzing = false
  let disposed = false

  function showFailure(branch: Branch, error: unknown): void {
    if (session === undefined) structure.value = 'CHelper加载失败'
    failedBranch = branch
    loadError.value = error instanceof Error ? error.message : String(error)
  }

  function closeClient(): void {
    client?.close()
    client = undefined
    session = undefined
    activeBranch.value = undefined
    suggestions.value = undefined
  }

  async function loadBranch(branch: Branch): Promise<void> {
    const request = ++loadRequest
    requestedBranch = branch
    loadError.value = ''
    if (session === undefined) structure.value = 'CHelper正在加载中，请稍候'
    try {
      client ??= new CommandWorkerClient((error) => {
        if (disposed) return
        closeClient()
        showFailure(requestedBranch, error)
      })
      const next = await client.request('load', { branch })
      if (disposed || request !== loadRequest || next === null) return
      session = next
      activeBranch.value = branch
      workerDocument = undefined
      failedBranch = undefined
      if (!editorValue.value.text) showWelcome()
      invalidateQuery()
    } catch (error) {
      if (!disposed && request === loadRequest) showFailure(branch, error)
    }
  }

  function showWelcome(): void {
    structure.value = '欢迎使用CHelper'
    paramHint.value = '作者：Yancey'
    errorReason.value = ''
    syntaxTokens.value = emptyTokens
  }

  function createSuggestions(
    worker: CommandWorkerClient,
    key: { session: number; revision: number },
    result: Analysis,
  ): SuggestionList {
    const items = shallowReactive(new Map(result.firstPage.map((item, index) => [index, item])))
    const requestedPages = new Set([0])
    const isCurrent = () => session === key.session && suggestions.value?.revision === key.revision

    async function loadPage(start: number): Promise<void> {
      if (!isCurrent()) return
      try {
        const page = await worker.request('suggestions', { ...key, start })
        if (!page || !isCurrent()) return
        page.forEach((item, index) => items.set(start + index, item))
      } catch (error) {
        if (!isCurrent()) return
        suggestions.value = undefined
        showFailure(activeBranch.value ?? requestedBranch, error)
      }
    }

    return {
      revision: key.revision,
      indices: Array.from({ length: result.count }, (_, index) => index),
      read(index) {
        const item = items.get(index)
        if (item !== undefined) return item
        const start = index - (index % suggestionPageSize)
        if (!requestedPages.has(start)) {
          requestedPages.add(start)
          // 列表渲染仅安排读取，结果由 Worker 在当前渲染之外交付。
          queueMicrotask(() => void loadPage(start))
        }
        return undefined
      },
      cachedTitle: (index) => items.get(index)?.title.toLowerCase() ?? '',
    }
  }

  function invalidateQuery(): void {
    revision++
    suggestions.value = undefined
    void analyzeLatest()
  }

  async function analyzeLatest(): Promise<void> {
    const worker = client
    const currentSession = session
    if (analyzing || !worker || currentSession === undefined) return

    analyzing = true
    const key = { session: currentSession, revision }
    const document = documentVersion
    const { text, selectionStart: cursor } = editorValue.value
    try {
      const result = await worker.request('analyze', {
        ...key,
        document,
        cursor,
        text: workerDocument === document ? undefined : text,
      })
      if (!result || worker !== client || currentSession !== session) return
      workerDocument = document
      if (document === documentVersion && result.details) {
        structure.value = result.details.structure
        errorReason.value = result.details.errorReason
        syntaxTokens.value = result.details.syntaxTokens
      }
      if (key.revision === revision) {
        if (text.length > 0) paramHint.value = result.paramHint
        if (result.count > 0) suggestions.value = createSuggestions(worker, key, result)
      }
    } catch (error) {
      if (worker === client && currentSession === session && key.revision === revision) {
        showFailure(activeBranch.value ?? requestedBranch, error)
      }
    } finally {
      analyzing = false
      // 每次只发送一个分析请求，输入期间只保留最新一版。
      if (key.revision !== revision || currentSession !== session) void analyzeLatest()
    }
  }

  function onEditorValueChanged(value: EditorValue): void {
    const previous = editorValue.value
    const textChanged = value.text !== previous.text
    const cursorChanged = value.selectionStart !== previous.selectionStart
    if (!textChanged && !cursorChanged && value.selectionEnd === previous.selectionEnd) return
    editorValue.value = value
    if (textChanged) {
      documentVersion++
      if (!value.text.length && session !== undefined) showWelcome()
    }
    if (textChanged || cursorChanged) invalidateQuery()
  }

  async function applySuggestion(index: number): Promise<EditorCompletion | null> {
    const worker = client
    const query = suggestions.value
    const currentSession = session
    if (!worker || !query || currentSession === undefined) return null
    try {
      const result = await worker.request('apply', {
        session: currentSession,
        revision: query.revision,
        index,
      })
      if (query === suggestions.value && currentSession === session) return result
    } catch (error) {
      if (query === suggestions.value && currentSession === session) {
        showFailure(activeBranch.value ?? requestedBranch, error)
      }
    }
    return null
  }

  onBeforeUnmount(() => {
    disposed = true
    closeClient()
  })
  void loadBranch(DEFAULT_BRANCH)

  return {
    activeBranch,
    loadError,
    structure,
    paramHint,
    errorReason,
    suggestions,
    editorValue,
    syntaxTokens,
    loadBranch,
    retryLoad: () => loadBranch(failedBranch ?? requestedBranch),
    onEditorValueChanged,
    applySuggestion,
  }
}
