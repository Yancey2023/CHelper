# chelper 输出格式契约

产物目录：`output/chelper/{release,beta,netease}/{vanilla,experiment}/`，其中包含
`manifest.json`、`id/*.json` 以及已复核的 `command`、`grammer`、`json`、`repeat`
定义。ID 文件使用 caidlist `new_chelper` 分支 `src/generators/chelper.js` 的格式；
方块新增属性的值域补全、中国版扩展目录和本项目新增类别会产生内容差异。

`manifest.json` 的 `version` 使用本次生成的包版本，并记录版本类型、分支、资源包 ID
和 CHelper 内置包标记。

未翻译 ID 清单单独写在 `output/untranslated/{版本}/{分支}/{类别}.json`，每个文件是
ID 字符串数组。只要类别仍有未翻译 ID 就保留该文件；漏译清空后会删除旧文件，
避免过期清单造成误读。

最终采用 `ai_translations/` 中未复核译文的条目，会在资源包 `description` 后追加
`（AI翻译，仅供参考）`；已复核、wiki 和 caidlist 来源的译文不添加该标记。

游戏规则的 Boolean 和 Integer 目录分别只收录对应类型；`playerwaypoints` 的枚举值
由人工复核的 `command/gamerule.json` 分支提供。新出现的其他类型仍输出带规则名称的
警告，供后续人工复核。

## 全局格式规则

- UTF-8，无 BOM；
- 4 空格缩进（对齐 `JSON.stringify(value, null, 4)`）；
- **CRLF** 行尾（JS 侧为 `JSON.stringify(...).replace(/\n/g, '\r\n')`）；
- 文件**末尾无换行符**（以 `}` 结束）；
- 键顺序 = 构造顺序（JSON 对象键保序）；
- 值为 `undefined` / 空时**整个字段省略**（如 `description`、`properties`、`valid`）；
- `description`、`descriptionTrue` 和 `descriptionFalse` 省略末尾的句号，句中的 `。` 改为 `；`，保留省略号。
- 整数值的浮点数按 JS 规则输出为整数（`1.0` → `1`）；
- ID 文件不包含版本号 / uuid / 生成时间元信息；版本信息由资源包根目录的 manifest 提供。

## 四种条目类型

### normal（绝大多数类别）

```json
{
    "id": "cameraEasing",
    "type": "normal",
    "content": [
        {
            "name": "in_back",
            "description": "缓入（回弹效果）"
        },
        {
            "name": "camera_relative"
        }
    ]
}
```

- 条目仅 `name`（+ 可选 `description`）；无翻译时 `description` 整个省略。

### namespace（entity.json 和 summonableEntity.json）

同 normal，使用 `type: "namespace"`。`minecraft` 为默认命名空间，其他命名空间以 `idNamespace` 保存。

### block（仅 block.json）

```json
{
    "id": "block",
    "type": "block",
    "content": {
        "blockStateValues": [
            {
                "name": "acacia_button",
                "description": "金合欢木按钮",
                "properties": [
                    { "name": "button_pressed_bit", "defaultValue": false },
                    { "name": "wood_type", "defaultValue": "acacia", "valid": ["acacia"] }
                ]
            }
        ],
        "blockPropertyDescriptions": {
            "common": [
                {
                    "propertyName": "age",
                    "description": "积累随机刻数",
                    "values": [ { "valueName": 0 }, { "valueName": 1 } ]
                }
            ],
            "block": [
                { "blocks": ["bamboo_sapling"], "properties": [] }
            ]
        }
    }
}
```

- 方块属性数据**固定取 `version/beta/gametest/all.json`**（与生成的是哪个版本无关）；
  `valid` 来自 `validStateOverrides`（仅存在时输出）；
- 方块在 gametest 数据中不存在 → 仅有 `name`/`description`，`properties` 省略并告警；
- 属性描述来源为 wiki `Module:Block_property_descriptions_BE`，三种形态：
  - 字符串 → 整段 `description`；
  - 首元素为字符串的数组（弃用标记）→ 取**末元素**为 `description`，values 无描述；
  - `[[键, 描述], …]` 对数组 → 按 `valueName` 匹配（键可为字符串或字符串数组）；
  - wiki 文本先经 `parseWikiText` 清洗（`<br>`→空格、去 `<b>`/`<code>`/`[[ ]]`/`{{…}}`）；
- Wiki 尚未覆盖的方块属性，从该方块的 Script API `validValues` 补全值域，
  不添加 `description`，确保新实验方块也满足 Core 的资源格式要求；
- `block[n].properties` 恒为数组（可能为空）——复刻 JS 对普通对象取 `.size` 恒为
  `undefined` 的行为。

### item（仅 item.json）

同 normal，另对 `potion` / `splash_potion` / `lingering_potion` 三种物品附加
`descriptions` 数组（47 条药水描述，来自 `data/potion_descriptions.json`）。

## 文件清单与特殊规则

| 文件 | 规则 |
| --- | --- |
| `gameRuleInteger.json` / `gameRuleBoolean.json` | gamerule 按 wiki 类型表拆分；输出 `name` 为类型表中的 camelCase 原名（匹配大小写不敏感）；类型表之外的类型告警并跳过 |
| `entity.json` | `namespace` 类型；跳过 `minecraft:` 前缀键 |
| `summonableEntity.json` | 使用 caidlist 对应版本和分支扫描的 `summonableEntities`，合并裸名和 `minecraft:` 别名，沿用实体译名 |
| `lootTable.json` | 键来自 `lootTableWrapped`：全部键的 JSON 引号化形式（`"\"entities/armor_stand\""`），不含 `/` 的键另有去引号形式 |
| `music.json` | `sound` 结果中 `music.` / `record.` 前缀子集 |
| `structure.json` | `location` 类别改名 |
| `enchantType.json` | `enchant` 类别改名 |
| `gameMode.json` | 本工具新增，内容来自 `data/game_mode.json` |
| `particleEmitter.json` | 本工具新增，wiki《基岩版粒子》页解析（`minecraft:` 前缀键） |

类别排除：`ability`、`command`、`blockState`、`lootTool`
以及未改名前的 `lootTable` 不输出（对齐 chelper.js 的过滤与改名表）。

## 补全媒体

生成器从中文 Minecraft Wiki 自动抓取基岩版图标和音效表，并按各分支的 ID 生成包根目录的
`suggestion_media.json`。文件按 `block`、`item`、`entity`、`effect` 和 `sound` 分类，记录
`https://zh.minecraft.wiki/images/` 下的 PNG、GIF、WebP、Ogg Vorbis 或 WAV 直链。原版 ID 省略
`minecraft:`，其他命名空间保留完整 ID。`music` 与 `sound` 复用同一份映射，
`summonableEntity` 复用 `entity` 的图标映射。
常规 `generate` 随版本和 ID 自动生成媒体目录。`mise run resources:pack` 使用内置快照中的
媒体网址。可以运行 `cargo run --locked --release -- refresh-suggestion-media` 单独刷新快照。

单文件 JSON 将目录写入 `suggestionMedia`，二进制包将它追加在现有语法数据之后。
这部分可省略。缺少映射时仍可使用普通文本补全。`cameraEasing` 的曲线和染料色样由客户端根据 ID 绘制。
`spring` 展示阻尼振荡的示意曲线。媒体来自[中文 Minecraft Wiki](https://zh.minecraft.wiki/)。
