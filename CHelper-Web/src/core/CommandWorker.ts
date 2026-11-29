/// <reference lib="webworker" />

import { CommandAnalyzer } from './CommandAnalyzer'
import type { WorkerRequest, WorkerResponse } from './CommandWorkerProtocol'

const scope = self as DedicatedWorkerGlobalScope
const analyzer = new CommandAnalyzer()

scope.addEventListener(
  'message',
  async ({ data: { id, kind, args } }: MessageEvent<WorkerRequest>) => {
    try {
      if (kind === 'analyze') {
        const value = await analyzer.request(kind, args)
        scope.postMessage(
          { id, value } satisfies WorkerResponse,
          value?.details ? [value.details.syntaxTokens.buffer] : [],
        )
      } else {
        const value = await analyzer.request(kind, args)
        scope.postMessage({ id, value } satisfies WorkerResponse)
      }
    } catch (error) {
      scope.postMessage({
        id,
        error: error instanceof Error ? error.message : String(error),
      } satisfies WorkerResponse)
    }
  },
)
scope.postMessage({ ready: true } satisfies WorkerResponse)
