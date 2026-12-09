import { onBeforeUnmount, ref, shallowReactive, shallowRef } from 'vue'
import { DEFAULT_BRANCH } from '@/core/CPackManager'
import type { Branch } from '@/core/CPackManager'
import { CommandWorkerClient } from '@/core/CommandWorkerClient'
import { suggestionPageSize } from '@/core/CommandWorkerProtocol'
import type { CommandAnalysisCalls, CommandAnalysisClient } from '@/core/CommandWorkerProtocol'
import type { Suggestion } from '@/core/libCHelperWeb'
import type { EditorCompletion, EditorValue } from '@/types'

type Analysis = NonNullable<CommandAnalysisCalls['analyze']['result']>

interface CommandFailure {
  operation: keyof CommandAnalysisCalls
  branch: Branch
  message: string
}

interface SuggestionList {
  revision: number
  indices: number[]
  read: (index: number) => Suggestion | null | undefined
  cachedTitle: (index: number) => string
}

export function useCommandAnalysis() {
  const activeBranch = ref<Branch>()
  const failure = shallowRef<CommandFailure>()
  const structure = ref('CHelper正在加载中，请稍候')
  const paramHint = ref('作者：Yancey')
  const errorReason = ref('')
  const suggestions = shallowRef<SuggestionList>()
  const editorValue = shallowRef<EditorValue>({ text: '', selectionStart: 0, selectionEnd: 0 })
  const emptyTokens = new Uint8Array()
  const syntaxTokens = shallowRef<Uint8Array>(emptyTokens)

  let client: CommandAnalysisClient | undefined
  let useWorker = true
  let session: number | undefined
  let loadRequest = 0
  let requestedBranch = DEFAULT_BRANCH
  let documentVersion = 0
  let analyzedDocument: number | undefined
  let revision = 0
  let analyzing = false
  let disposed = false

  function showFailure(
    operation: CommandFailure['operation'],
    branch: Branch,
    error: unknown,
  ): void {
    if (operation === 'load' && session === undefined) structure.value = 'CHelper加载失败'
    failure.value = {
      operation,
      branch,
      message: error instanceof Error ? error.message : String(error),
    }
  }

  function closeClient(): void {
    client?.close()
    client = undefined
    session = undefined
    activeBranch.value = undefined
    suggestions.value = undefined
  }

  async function getClient(): Promise<CommandAnalysisClient | undefined> {
    if (client) return client
    if (useWorker) {
      try {
        client = new CommandWorkerClient(() => {
          if (disposed) return
          useWorker = false
          closeClient()
          void loadBranch(requestedBranch)
        })
        return client
      } catch {
        useWorker = false
      }
    }
    const { CommandAnalyzer } = await import('@/core/CommandAnalyzer')
    if (disposed || client) return client
    const analyzer = new CommandAnalyzer()
    client = {
      async request(kind, args) {
        // 兼容模式下先结束输入事件，再在页面线程解析命令。
        if (kind === 'analyze') await new Promise<void>((resolve) => setTimeout(resolve, 0))
        return analyzer.request(kind, args)
      },
      close: () => analyzer.close(),
    }
    return client
  }

  async function loadBranch(branch: Branch): Promise<void> {
    const request = ++loadRequest
    requestedBranch = branch
    failure.value = undefined
    if (session === undefined) structure.value = 'CHelper正在加载中，请稍候'
    try {
      const current = await getClient()
      if (!current || disposed || request !== loadRequest) return
      const next = await current.request('load', { branch })
      if (disposed || request !== loadRequest || current !== client || next === null) return
      session = next
      activeBranch.value = branch
      analyzedDocument = undefined
      failure.value = undefined
      if (!editorValue.value.text) showWelcome()
      invalidateQuery()
    } catch (error) {
      if (!disposed && request === loadRequest) showFailure('load', branch, error)
    }
  }

  function showWelcome(): void {
    structure.value = '欢迎使用CHelper'
    paramHint.value = '作者：Yancey'
    errorReason.value = ''
    syntaxTokens.value = emptyTokens
  }

  function createSuggestions(
    owner: CommandAnalysisClient,
    key: { session: number; revision: number },
    result: Analysis,
  ): SuggestionList {
    const items = shallowReactive(new Map(result.firstPage.map((item, index) => [index, item])))
    const requestedPages = new Set([0])
    const isCurrent = () => session === key.session && suggestions.value?.revision === key.revision

    async function loadPage(start: number): Promise<void> {
      if (!isCurrent()) return
      try {
        const page = await owner.request('suggestions', { ...key, start })
        if (!page || !isCurrent()) return
        page.forEach((item, index) => items.set(start + index, item))
      } catch (error) {
        if (!isCurrent()) return
        suggestions.value = undefined
        showFailure('suggestions', activeBranch.value ?? requestedBranch, error)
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
          // 列表渲染仅安排读取，结果在当前渲染之外交付。
          queueMicrotask(() => void loadPage(start))
        }
        return undefined
      },
      cachedTitle: (index) => items.get(index)?.title.toLowerCase() ?? '',
    }
  }

  function invalidateQuery(): void {
    revision++
    if (failure.value && failure.value.operation !== 'load') failure.value = undefined
    suggestions.value = undefined
    void analyzeLatest()
  }

  async function analyzeLatest(): Promise<void> {
    const owner = client
    const currentSession = session
    if (analyzing || !owner || currentSession === undefined) return

    analyzing = true
    const key = { session: currentSession, revision }
    const document = documentVersion
    const { text, selectionStart: cursor } = editorValue.value
    try {
      const result = await owner.request('analyze', {
        ...key,
        document,
        cursor,
        text: analyzedDocument === document ? undefined : text,
      })
      if (!result || owner !== client || currentSession !== session) return
      analyzedDocument = document
      if (document === documentVersion && result.details) {
        structure.value = result.details.structure
        errorReason.value = result.details.errorReason
        syntaxTokens.value = result.details.syntaxTokens
      }
      if (key.revision === revision) {
        if (text.length > 0) paramHint.value = result.paramHint
        if (result.count > 0) suggestions.value = createSuggestions(owner, key, result)
      }
    } catch (error) {
      if (owner === client && currentSession === session && key.revision === revision) {
        showFailure('analyze', activeBranch.value ?? requestedBranch, error)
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
    const owner = client
    const query = suggestions.value
    const currentSession = session
    if (!owner || !query || currentSession === undefined) return null
    try {
      const result = await owner.request('apply', {
        session: currentSession,
        revision: query.revision,
        index,
      })
      if (query === suggestions.value && currentSession === session) return result
    } catch (error) {
      if (query === suggestions.value && currentSession === session) {
        showFailure('apply', activeBranch.value ?? requestedBranch, error)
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
    failure,
    structure,
    paramHint,
    errorReason,
    suggestions,
    editorValue,
    syntaxTokens,
    loadBranch,
    retryLoad: () => loadBranch(failure.value?.branch ?? requestedBranch),
    onEditorValueChanged,
    applySuggestion,
  }
}
