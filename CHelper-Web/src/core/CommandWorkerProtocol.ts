import type { Branch } from './CPackManager'
import type { Suggestion } from './libCHelperWeb'
import type { EditorCompletion } from '../types'

export const suggestionPageSize = 16

interface Query {
  session: number
  revision: number
}

interface CursorAnalysis {
  details?: {
    structure: string
    errorReason: string
    syntaxTokens: Uint8Array
  }
  paramHint: string
  count: number
  firstPage: (Suggestion | null)[]
}

export interface CommandAnalysisCalls {
  load: { args: { branch: Branch }; result: number | null }
  analyze: {
    args: Query & { document: number; cursor: number; text?: string }
    result: CursorAnalysis | null
  }
  suggestions: { args: Query & { start: number }; result: (Suggestion | null)[] | null }
  apply: { args: Query & { index: number }; result: EditorCompletion | null }
}

export interface CommandAnalysisClient {
  request<Kind extends keyof CommandAnalysisCalls>(
    kind: Kind,
    args: CommandAnalysisCalls[Kind]['args'],
  ): Promise<CommandAnalysisCalls[Kind]['result']>
  close(): void
}

export type WorkerRequest = {
  [Kind in keyof CommandAnalysisCalls]: {
    id: number
    kind: Kind
    args: CommandAnalysisCalls[Kind]['args']
  }
}[keyof CommandAnalysisCalls]

export type WorkerResponse =
  | { ready: true }
  | { id: number; value: CommandAnalysisCalls[keyof CommandAnalysisCalls]['result'] }
  | { id: number; error: string }
