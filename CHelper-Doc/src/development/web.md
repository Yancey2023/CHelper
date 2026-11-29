# CHelper 网页接口 / JavaScript 接口文档

如果有不明白的地方，可以直接参考[CHelper 网页版](https://github.com/Yancey2023/CHelper/tree/master/CHelper-Web)的内核对接方式。

## 构建 Web 客户端

从仓库根目录运行 `mise run web:build`。首次运行时，mise 会安装锁定版本的 emsdk，并由 emsdk 安装和激活对应的 Emscripten 工具链。WASM、配套 JavaScript 和 Emscripten 生成的 TypeScript 声明会放到 `build/web_core`，资源包会放到 `build/artifacts/resources/cpack`。单独生成内核可运行 `mise run core:wasm`，它会先准备生成声明所需的 TypeScript。启动开发服务器可运行 `mise run web:dev`。

单元测试使用 `mise run web:test`。首次运行浏览器测试前，在仓库根目录执行 `mise exec -- pnpm --filter @chelper/web exec playwright install chromium`，随后执行 `mise run web:e2e`。

## 与 JavaScript 代码交互

`src/core/libCHelperWeb.ts` 是内核适配器，包含实现和类型。它加载同次构建的 Emscripten 模块和 WASM，并提供以下接口。

```js
export class CHelperCore {
  constructor(cpack) {
    // 构造函数
  }

  release() {
    // 释放内存
  }

  createContext(command) {
    // 把命令文本解析成AST，生成独立的命令上下文
  }
}

export class CommandContext {
  release() {
    // 释放内存
  }

  getCommand() {
    // 获取这个上下文对应的命令文本
  }

  getStructure() {
    // 获取命令结构
  }

  getParamHint(index) {
    // 获取指定位置的参数注释
  }

  getErrorReasons() {
    // 获取错误原因
  }

  getSuggestionSize(index) {
    // 获取指定位置的补全提示数量
  }

  getSuggestion(index, which) {
    // 获取指定位置的其中一个补全提示
  }

  getAllSuggestions(index) {
    // 获取指定位置的所有补全提示
  }

  applySuggestion(index, which) {
    // 把指定位置的其中一个补全提示应用到命令文本，不修改自身状态
  }

  getSyntaxTokens() {
    // 返回 Uint8Array 快照，每个 UTF-16 码元对应一个语法 token 类型
  }

  getNodeCount() {
    // 获取最佳解析路径中已经匹配的命令语义节点数量
  }
}
```

在 `src/core` 目录下，`CPackManager.ts` 并行获取资源包和初始化 WASM。两者就绪后，`getCore` 使用资源包创建内核。并发调用共享同一次 WASM 初始化，初始化失败后下次调用可以重试。

获取到内核后，即可去调用内核的各种接口了。需要注意的是，在内核要被销毁的时候，记得调用`release()`函数释放内存。

命令相关功能都在 `CommandContext` 上执行。通过 `createContext(command)` 把命令文本解析成 AST，生成独立的命令上下文。

```js
const core = await getCore(DEFAULT_BRANCH);
const context = core.createContext('give @s stone 12 1');
console.log(context.getStructure());
console.log(context.getParamHint(8));
console.log(context.getAllSuggestions(context.getCommand().length));
console.log(context.getSyntaxTokens());
context.release();
```

Web 接口在同一个线程上使用。文本改变时调用 `createContext`，光标改变时用新的位置查询。每个上下文在 WASM 内保留最近一个光标位置的补全结果，计数、按索引读取和应用补全共用该结果，上下文释放时一并清理。

`getSyntaxTokens()` 返回的数据由调用方持有，后续 WASM 调用可以继续使用已读取的快照。需要普通数组时，可用 `Array.from()` 转换。

Web 编辑器由 CodeMirror 维护单行文档、选区与撤销历史，组件向内核提供完整文本和 UTF-16 偏移。高亮按已渲染的区间创建，组字阶段保留未修改部分的高亮，输入法提交后再分析新命令。粘贴时将换行转换为空格。

生产页面使用一个经典专用 Worker 加载资源包和调用内核。浏览器无法运行 Worker 或 Worker 在运行中失效时，页面保留编辑内容，在页面线程加载同一套 WASM 内核并恢复分析。兼容模式下，长命令的分析可能占用页面线程；资源包或 WASM 加载失败时仍可点击重试。

切换分支时取消上一次资源包下载，已加载的分支继续工作，直到新分支就绪。分析器保留当前命令上下文，光标移动复用该上下文。页面最多保留一个执行中的分析请求和最新的编辑状态，按资源包、文档和光标查询版本核对返回结果。使用 Worker 时，语法 token 的字节缓冲区转移给页面，补全按虚拟列表读取的区间分批传输。

应用补全时，分析器返回 UTF-16 替换区间、插入文本和新光标位置。编辑器将这次替换记录为一次可撤销的事务。
