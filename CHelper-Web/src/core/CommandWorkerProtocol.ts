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

export interface CommandWorkerCalls {
  load: { args: { branch: Branch }; result: number | null }
  analyze: {
    args: Query & { document: number; cursor: number; text?: string }
    result: CursorAnalysis | null
  }
  suggestions: { args: Query & { start: number }; result: (Suggestion | null)[] | null }
  apply: { args: Query & { index: number }; result: EditorCompletion | null }
}

export type WorkerRequest = {
  [Kind in keyof CommandWorkerCalls]: {
    id: number
    kind: Kind
    args: CommandWorkerCalls[Kind]['args']
  }
}[keyof CommandWorkerCalls]

export type WorkerResponse =
  | { id: number; value: CommandWorkerCalls[keyof CommandWorkerCalls]['result'] }
  | { id: number; error: string }
