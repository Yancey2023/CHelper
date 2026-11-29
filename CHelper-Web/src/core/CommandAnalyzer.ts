import { getCore } from './CPackManager'
import { suggestionPageSize } from './CommandWorkerProtocol'
import type { CommandAnalysisCalls } from './CommandWorkerProtocol'
import type { CHelperCore, ClickSuggestionResult, CommandContext } from './libCHelperWeb'
import type { EditorCompletion } from '../types'

type Handlers = {
  [Kind in keyof CommandAnalysisCalls]: (
    args: CommandAnalysisCalls[Kind]['args'],
  ) => CommandAnalysisCalls[Kind]['result'] | Promise<CommandAnalysisCalls[Kind]['result']>
}

function readPage(command: CommandContext, cursor: number, count: number, start: number) {
  const size = Math.max(0, Math.min(suggestionPageSize, count - start))
  return Array.from({ length: size }, (_, index) => command.getSuggestion(cursor, start + index))
}

function completionEdit(
  before: string,
  { newText, cursorPosition }: ClickSuggestionResult,
): EditorCompletion {
  let from = 0
  const commonLength = Math.min(before.length, newText.length)
  while (from < commonLength && before.charCodeAt(from) === newText.charCodeAt(from)) from++

  let to = before.length
  let insertEnd = newText.length
  while (
    to > from &&
    insertEnd > from &&
    before.charCodeAt(to - 1) === newText.charCodeAt(insertEnd - 1)
  ) {
    to--
    insertEnd--
  }
  return { from, to, insert: newText.slice(from, insertEnd), cursorPosition }
}

export class CommandAnalyzer {
  private core: CHelperCore | undefined
  private session = 0
  private loading: AbortController | undefined
  private context: CommandContext | undefined
  private documentVersion: number | undefined
  private commandText = ''
  private query: { revision: number; cursor: number; count: number } | undefined
  private closed = false

  private readonly handlers: Handlers = {
    load: ({ branch }) => this.load(branch),
    analyze: (args) => this.analyze(args),
    suggestions: ({ session, revision, start }) => {
      const { context, query } = this
      if (!context || !query || session !== this.session || revision !== query.revision) return null
      return readPage(context, query.cursor, query.count, start)
    },
    apply: ({ session, revision, index }) => {
      const { context, query } = this
      if (!context || !query || session !== this.session || revision !== query.revision) return null
      const result = context.applySuggestion(query.cursor, index)
      return result ? completionEdit(this.commandText, result) : null
    },
  }

  async request<Kind extends keyof CommandAnalysisCalls>(
    kind: Kind,
    args: CommandAnalysisCalls[Kind]['args'],
  ): Promise<CommandAnalysisCalls[Kind]['result']> {
    if (this.closed) throw new Error('命令分析已结束')
    return this.handlers[kind](args)
  }

  close(): void {
    this.closed = true
    this.loading?.abort()
    this.loading = undefined
    this.releaseContext()
    this.core?.release()
    this.core = undefined
  }

  private releaseContext(): void {
    this.context?.release()
    this.context = undefined
    this.documentVersion = undefined
    this.commandText = ''
    this.query = undefined
  }

  private analyze(
    args: CommandAnalysisCalls['analyze']['args'],
  ): CommandAnalysisCalls['analyze']['result'] {
    if (!this.core || args.session !== this.session) return null

    let details
    if (args.text !== undefined) {
      this.releaseContext()
      this.context = this.core.createContext(args.text)
      this.documentVersion = args.document
      this.commandText = args.text
      if (args.text.length > 0) {
        const errors = this.context.getErrorReasons()
        details = {
          structure: this.context.getStructure(),
          errorReason:
            errors.length > 1
              ? [
                  '可能的错误原因：',
                  ...errors.map((error, index) => `${index + 1}. ${error.errorReason}`),
                ].join('\n')
              : (errors[0]?.errorReason ?? ''),
          syntaxTokens: this.context.getSyntaxTokens(),
        }
      }
    }
    if (!this.context || this.documentVersion !== args.document) return null

    const count = this.context.getSuggestionSize(args.cursor)
    this.query = { revision: args.revision, cursor: args.cursor, count }
    return {
      details,
      paramHint: this.context.getParamHint(args.cursor),
      count,
      firstPage: readPage(this.context, args.cursor, count, 0),
    }
  }

  private async load(
    branch: CommandAnalysisCalls['load']['args']['branch'],
  ): Promise<number | null> {
    this.loading?.abort()
    const controller = new AbortController()
    this.loading = controller
    try {
      const next = await getCore(branch, controller.signal)
      if (this.loading !== controller) {
        next.release()
        return null
      }
      this.releaseContext()
      this.core?.release()
      this.core = next
      return ++this.session
    } finally {
      if (this.loading === controller) this.loading = undefined
    }
  }
}
