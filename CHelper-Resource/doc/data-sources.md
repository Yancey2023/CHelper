# 数据源与缓存

## 数据源一览

| 用途 | 来源 | 说明 |
| --- | --- | --- |
| release / beta 的 ID 与包版本 | `XeroAlpha/caidlist@master` 的 `version/release`、`version/beta` | `autocompletion/<branch>.json`（OCR 枚举）、`package/data.json`（APK 静态分析枚举）、`beta/gametest/all.json`（方块属性） |
| netease 的 ID | `XeroAlpha/caidlist` 上**指定 commit** 的 `version/release` | 默认 `f719874f`，对应基岩版 26.52（`1.26.52.3`）。版本锚点由 `config.toml` 的 `[netease] commit` 指定 |
| caidlist 翻译目录（第 3 级） | 同 master 快照的 `translation/*.json` | 引用的 ST / JE / BE 资源由本工具自行抓取，不使用 caidlist 已抓好的缓存文件 |
| 标准译名表（ST） | `zh.minecraft.wiki` 的 `Module:Autolink/{Block,Item,Entity,Biome,Effect,Enchantment,Environment,Other,Exclusive}` | Scribunto 控制台执行 `mw.text.jsonEncode(p)` + `Module:ZhConversion` 简繁转换 |
| gamerule 类型（int/bool） | `Module:Gamerule_type_values_BE` | LSON 解析 |
| 方块属性描述 | `Module:Block_property_descriptions_BE` | LSON 解析 |
| gamerule 描述（第 2 级） | wiki 页面《游戏规则》`?action=raw` | wikitext 解析（移植 `update_translation.py`） |
| particle 描述（第 2 级） | wiki 页面《基岩版粒子》`?action=raw` | 同上 |
| 补全媒体 | 中文 Wiki 的基岩版数据值子表、音效表和文件索引，Mojang 的基岩版声音定义 | 优先按 Wiki 表中的基岩版 ID 获取。缺少图标时查询同名精灵图并解析文件重定向。补齐音效时优先使用资源包对应的 Mojang 版本标签，从 Wiki 文件索引获取实际文件名，同时核对文件是否对应唯一音源并使用受支持的编码 |
| Java 版语言文件（JE） | `piston-meta.mojang.com` 版本清单 → 最新快照（跳过愚人节版本）→ 资源索引定位 `zh_cn.json` | 语言资源按 sha1 校验缓存 |
| 基岩版语言文件（BE） | `Mojang/bedrock-samples` 的 `resource_pack/texts/zh_CN.lang` | release→`main`、beta→`preview`；netease 先按 `v<包版本>` 尝试标签，失败回退 `main` |
| 命令人工审阅来源 | 中文 Wiki 的 `命令/<命令>` 和命令总览原始页面 | 保存到 `output/command_wiki`，不自动推导节点说明 |

> 注意：`resource_pack` 是单数——bedrock-samples 仓库顶层目录名即如此。

## 仓库快照缓存（tarball）

```
cache/refs/<repo>/<ref>.json          # 分支 → commit 解析缓存（ref_ttl_minutes）
cache/tarballs/<repo>/<sha>.tar.gz    # codeload tarball（按 sha 缓存，永不重复下载）
cache/extract/<repo>/<sha>/…          # 只解压 version/ 与 translation/ 两个子树
```

- 分支指向通过 `git ls-remote` 解析（不走 GitHub API，避开匿名 60 次/小时的限流）；
  指定 commit 的数据源跳过解析（commit 永不变更）。
- sha 未变时直接复用解压结果，**不重新下载 tarball**。
- `--refresh` 跳过 ref 缓存并强制重新下载。
- 只支持公开仓库（codeload 匿名下载）；所有用到的仓库均为公开。

## HTTP 缓存

```
cache/http/data/<sha256(url)>   # 响应体
cache/http/meta/<sha256(url)>.json  # { fetched_at, extra }
```

- TTL 默认 24 小时（`http_ttl_hours`）；wiki 模块页为 1 小时（对齐 caidlist）；
  tarball、Mojang 语言资源为长期（内容不可变或按 sha 校验）。
- 下载失败时自动回退旧缓存并警告（对齐 caidlist wiki.js 的行为）；
  无旧缓存时才报错终止。
- Mojang 语言资源额外做 sha1 校验，不匹配则重新下载。
- 命令页面缓存使用 1 小时 TTL；下载失败时保留已导出的原文快照，
  `source.json` 标记为 `retained` 并记录错误，不将旧快照标为本次成功抓取。
- 补全媒体复用 HTTP 缓存与 `http_ttl_hours`。`--refresh` 会请求最新数据，
  临时下载失败时仍可使用旧缓存。目录只记录媒体地址。
- Wiki 与游戏音源命名不一致时，生成器使用经波形核对的文件名作为查找别名，
  再通过 Wiki API 解析当前文件地址与编码。别名仅适用于资源包中引用该音源的声音事件。

## 配置项（config.toml）

```toml
http_ttl_hours = 24
ref_ttl_minutes = 60
command_wiki_dir = "output/command_wiki"

[master]            # 主数据源：repo + ref（或直接 commit）
repo = "XeroAlpha/caidlist"
ref = "master"

[netease]           # netease 数据源：直接指定 commit
repo = "XeroAlpha/caidlist"
commit = "f719874fcee61f6f0286de0c7f8b862c0d423a0e"

[bedrock_lang]
release_ref = "main"
beta_ref = "preview"
netease_ref = ""    # 留空 = release_ref + 按版本号尝试标签
try_version_tag = true

```

路径类配置（`cache_dir`、`output_dir`、`untranslated_dir`、`translations_dir`、
`ai_translations_dir`、`data_dir`、`netease_extra_dir`、`command_wiki_dir`）默认固定在项目根下，可覆盖；
相对路径相对项目根解析。

## netease 多出内容（netease_extra）

netease 相对指定的 release 版本**只多不少**。多出的 ID 放在
`netease_extra/<branch>/<输出类别名>.json`（JSONC 对象：`{ "ID": "中文描述" }`，
描述可为空字符串）。规则：

- **只叠加不覆盖**：已存在于正常管线结果中的 ID 会被忽略；
- 只能叠加到本版本生成结果中已存在的类别（版本特性门控之外的类别会被跳过并警告）；
- 文件按输出名命名（`entity.json`、`block.json`、`music.json`……）。

## 静态语法与JSON定义

`data/resource_definitions`是`grammer`、`json`、`repeat`的规范数据源：公共四份定义复用于六包，
网易execute单独覆盖，保留该版本维度。可继续按`<版本>/<分支>/`覆盖整份同路径文件。
维护说明应修改这里的数据，而非`resources`中的24份生成快照。

生成器开始时验证并固定本轮所用定义，直接写入资源包，并刷新所选版本的静态快照。
必需公共文件、网易专用定义缺失或结构损坏会报错，不能回退旧快照。
目录与文件约定见[data/resource_definitions/README.md](../data/resource_definitions/README.md)。

命令正文与参数说明仍从`data/wiki_patches`应用后的中文Wiki提取，ID译文沿用既有`translations`入口。

需要支持 `*` 的参数在节点内填写 `wildcardDescription`。非空字符串同时启用星号解析，
并用作星号补全说明。字段省略、为 `null` 或为空字符串时禁用星号解析和补全。
目前支持 `NORMAL_ID`、`INTEGER` 和 `TARGET_SELECTOR`。其中 `NORMAL_ID` 也识别带引号的 `"*"`。
参数沿用原来的语法路径，例如 `/recipe give <player: target> <recipe: string>`。
如果共用节点的多个语法位置对星号的支持不同，应按参数用途拆分节点。

`NAMESPACE_ID` 的 `key` 引用资源包里的 ID 词表。只填写 `contents` 时，
它定义独立的 ID 词表，省略 `idNamespace` 的条目使用默认命名空间 `minecraft`。
同时填写 `key` 和 `contents` 时，`contents` 补充该参数专用的选项。
省略 `idNamespace` 的选项按原名解析和补全，例如 `/loot` 的 `mainhand` 和 `offhand`。
带有非空 `idNamespace` 的选项补充命名空间 ID。命令参数内联选项的 `description`
由命令 Wiki 原文和对应的 `data/wiki_patches` 提取。生成后通过 `resources:sync` 同步到内置快照。

## 已知限制

- 只支持公开仓库：caidlist 与 bedrock-samples 均为公开仓库，无需任何令牌。
- netease 的数据锚点固定为 26.52。升级版本时，修改 `[netease] commit` 并重新生成资源包。
- 基岩版语言文件取自 bedrock-samples（官方示例包），与旧流程从 APK 中提取的
  语言文件在个别键上可能存在差异（教育版内容覆盖面）。
