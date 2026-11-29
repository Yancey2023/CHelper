import type { CommandWorkerCalls, WorkerResponse } from './CommandWorkerProtocol'

type WorkerResult = Extract<WorkerResponse, { value: unknown }>['value']

export class CommandWorkerClient {
  private readonly worker = new Worker(new URL('./CommandWorker.ts', import.meta.url), {
    type: 'module',
  })
  private readonly pending = new Map<
    number,
    { resolve: (value: WorkerResult) => void; reject: (error: Error) => void }
  >()
  private requestId = 0
  private closed = false

  constructor(onFailure: (error: Error) => void) {
    this.worker.onmessage = ({ data: response }: MessageEvent<WorkerResponse>) => {
      const request = this.pending.get(response.id)
      if (!request) return
      this.pending.delete(response.id)
      if ('error' in response) request.reject(new Error(response.error))
      else request.resolve(response.value)
    }
    const fail = (error: Error) => {
      if (this.closed) return
      this.close(error)
      onFailure(error)
    }
    this.worker.onerror = (event) => {
      event.preventDefault()
      fail(new Error(event.message || '无法启动命令分析'))
    }
    this.worker.onmessageerror = () => fail(new Error('无法读取命令分析结果'))
  }

  request<Kind extends keyof CommandWorkerCalls>(
    kind: Kind,
    args: CommandWorkerCalls[Kind]['args'],
  ): Promise<CommandWorkerCalls[Kind]['result']> {
    if (this.closed) return Promise.reject(new Error('命令分析已结束'))
    const id = ++this.requestId
    return new Promise((resolve, reject) => {
      this.pending.set(id, {
        resolve: (value) => resolve(value as CommandWorkerCalls[Kind]['result']),
        reject,
      })
      try {
        this.worker.postMessage({ id, kind, args })
      } catch (error) {
        this.pending.delete(id)
        reject(error)
      }
    })
  }

  close(error = new Error('命令分析已结束')): void {
    if (this.closed) return
    this.closed = true
    this.worker.terminate()
    for (const request of this.pending.values()) request.reject(error)
    this.pending.clear()
  }
}
