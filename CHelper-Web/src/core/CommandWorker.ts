/// <reference lib="webworker" />

import { getCore } from './CPackManager'
import { suggestionPageSize } from './CommandWorkerProtocol'
import type { CommandWorkerCalls, WorkerRequest, WorkerResponse } from './CommandWorkerProtocol'
import type { CHelperCore, ClickSuggestionResult, CommandContext } from './libCHelperWeb'
import type { EditorCompletion } from '../types'

const scope = self as DedicatedWorkerGlobalScope
let core: CHelperCore | undefined
let session: number | undefined
let loading: AbortController | undefined
let context: CommandContext | undefined
let documentVersion: number | undefined
let commandText = ''
let query: { revision: number; cursor: number; count: number } | undefined

function releaseContext(): void {
  context?.release()
  context = undefined
  documentVersion = undefined
  commandText = ''
  query = undefined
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

function analyze(
  args: CommandWorkerCalls['analyze']['args'],
): CommandWorkerCalls['analyze']['result'] {
  if (!core || args.session !== session) return null

  let details
  if (args.text !== undefined) {
    releaseContext()
    context = core.createContext(args.text)
    documentVersion = args.document
    commandText = args.text
    if (args.text.length > 0) {
      const errors = context.getErrorReasons()
      details = {
        structure: context.getStructure(),
        errorReason:
          errors.length > 1
            ? [
                '可能的错误原因：',
                ...errors.map((error, index) => `${index + 1}. ${error.errorReason}`),
              ].join('\n')
            : (errors[0]?.errorReason ?? ''),
        syntaxTokens: context.getSyntaxTokens(),
      }
    }
  }
  if (!context || documentVersion !== args.document) return null

  const count = context.getSuggestionSize(args.cursor)
  query = { revision: args.revision, cursor: args.cursor, count }
  return {
    details,
    paramHint: context.getParamHint(args.cursor),
    count,
    firstPage: readPage(context, args.cursor, count, 0),
  }
}

async function load(
  id: number,
  branch: CommandWorkerCalls['load']['args']['branch'],
): Promise<number | null> {
  loading?.abort()
  const controller = new AbortController()
  loading = controller
  try {
    const next = await getCore(branch, controller.signal)
    if (loading !== controller) {
      next.release()
      return null
    }
    releaseContext()
    core?.release()
    core = next
    session = id
    return id
  } finally {
    if (loading === controller) loading = undefined
  }
}

scope.addEventListener('message', async ({ data: request }: MessageEvent<WorkerRequest>) => {
  function reply(
    value: Extract<WorkerResponse, { value: unknown }>['value'],
    transfer: Transferable[] = [],
  ) {
    scope.postMessage({ id: request.id, value } satisfies WorkerResponse, transfer)
  }

  try {
    switch (request.kind) {
      case 'load':
        reply(await load(request.id, request.args.branch))
        break
      case 'analyze': {
        const value = analyze(request.args)
        reply(value, value?.details ? [value.details.syntaxTokens.buffer] : [])
        break
      }
      case 'suggestions':
      case 'apply': {
        const args = request.args
        if (!context || args.session !== session || !query || args.revision !== query.revision) {
          reply(null)
        } else if (request.kind === 'suggestions') {
          reply(readPage(context, query.cursor, query.count, request.args.start))
        } else {
          const result = context.applySuggestion(query.cursor, request.args.index)
          reply(result ? completionEdit(commandText, result) : null)
        }
        break
      }
    }
  } catch (error) {
    scope.postMessage({
      id: request.id,
      error: error instanceof Error ? error.message : String(error),
    } satisfies WorkerResponse)
  }
})
