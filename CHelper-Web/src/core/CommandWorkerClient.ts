import CommandWorker from './CommandWorker?worker'
import type {
  CommandAnalysisCalls,
  CommandAnalysisClient,
  WorkerResponse,
} from './CommandWorkerProtocol'

type WorkerResult = Extract<WorkerResponse, { value: unknown }>['value']

const workerStartupTimeout = 5000

export class CommandWorkerClient implements CommandAnalysisClient {
  private readonly worker = new CommandWorker()
  private readonly pending = new Map<
    number,
    { resolve: (value: WorkerResult) => void; reject: (error: Error) => void }
  >()
  private requestId = 0
  private closed = false
  private readonly startupTimeout: ReturnType<typeof setTimeout>

  constructor(private readonly onFailure: () => void) {
    this.startupTimeout = setTimeout(
      () => this.fail(new Error('命令分析启动超时')),
      workerStartupTimeout,
    )
    this.worker.onmessage = ({ data: response }: MessageEvent<WorkerResponse>) => {
      if ('ready' in response) {
        clearTimeout(this.startupTimeout)
        return
      }
      const request = this.pending.get(response.id)
      if (!request) return
      this.pending.delete(response.id)
      if ('error' in response) request.reject(new Error(response.error))
      else request.resolve(response.value)
    }
    this.worker.onerror = (event) => {
      event.preventDefault()
      this.fail(new Error(event.message || '命令分析 Worker 运行失败'))
    }
    this.worker.onmessageerror = () => this.fail(new Error('无法读取命令分析结果'))
  }

  request<Kind extends keyof CommandAnalysisCalls>(
    kind: Kind,
    args: CommandAnalysisCalls[Kind]['args'],
  ): Promise<CommandAnalysisCalls[Kind]['result']> {
    if (this.closed) return Promise.reject(new Error('命令分析已结束'))
    const id = ++this.requestId
    return new Promise((resolve, reject) => {
      this.pending.set(id, {
        resolve: (value) => resolve(value as CommandAnalysisCalls[Kind]['result']),
        reject,
      })
      try {
        this.worker.postMessage({ id, kind, args })
      } catch (error) {
        this.fail(error instanceof Error ? error : new Error(String(error)))
      }
    })
  }

  private fail(error: Error): void {
    if (this.closed) return
    this.close(error)
    this.onFailure()
  }

  close(error = new Error('命令分析已结束')): void {
    if (this.closed) return
    this.closed = true
    clearTimeout(this.startupTimeout)
    this.worker.terminate()
    for (const request of this.pending.values()) request.reject(error)
    this.pending.clear()
  }
}
