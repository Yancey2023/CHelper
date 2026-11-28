# 未复核的 AI 翻译（第 4 优先级）

此目录只存放 AI 生成、尚未经过人工复核的翻译。每个类别一个 JSON 文件
（如 `block.json`、`camera_easing.json`），格式为 `{ "ID": "中文译名" }`。
这些译文会参与生成，因此应视为未经确认的候选内容。
若某条未复核 AI 译文成为最终采用的翻译，生成资源包会在译文后追加
`（AI翻译，仅供参考）`，方便使用者识别。

复核通过的译文（无论最初由人工还是 AI 撰写）应移入 `translations/`；
未复核的 AI 译文留在本目录。两目录内容重复时，`translations/` 的值优先。

翻译优先级：已复核翻译（`translations/`）> wiki > caidlist translation 目录 >
**未复核 AI 翻译（本目录）**。
四级都没有的 ID 在输出中省略 description 字段。

若 caidlist 给出已知未翻译的原文，可用 `{"untranslated": "原文", "translation": "候选译文"}`
精确标记。caidlist 的解析结果与 `untranslated` 一致时才跳过该上游值。引用 AI 译文的描述
也在句尾标记一次。

完整生成 `release`、`beta` 和 `netease` 后，生成器会为已被上游或已复核译文覆盖的 AI 候选
输出警告。警告和生成报告的 `superseded_ai_translations` 字段都会列出对应的文件和 ID。
任何适用的版本或分支仍依赖 AI 候选时会保留该条目。根据报告复核后，在来源文件中删除对应键。

新增条目以生成器的 `output/untranslated/` 清单为准。同一 ID 在各版本间共用译文。
音乐使用 `sound.json` 中的译文，带引号的战利品表 ID 使用 `loot_table.json` 中未加引号的键。

同一 ID 在其他版本有现成译文时，沿用其格式和措辞，并复用对应的术语引用。
新 ID 优先参考同类别、同系列条目。实体、物品、方块等术语使用 caidlist 的引用语法，
例如 `{{entity!allay}}：飞行`、`{{item!acacia_button}}`。
有独立译名的变体优先引用完整 ID，例如 `{{block!oxidized_copper_chest}}`。
共用音效涉及多个变体时，可以引用通用术语，例如 `{{ST!poplar leaves}}：被破坏`。
标准译名表有对应条目时使用 `ST!`，例如 `{{ST!light gray bed}}` 和 `{{ST!arrow of night vision}}`。
标准译名表缺少所需对象或具体变体时，再使用 `BE!`，例如 `{{BE!item.tropicalSchoolDottyback.name}}`。
共用 ID 的状态写在描述中。

- 音效沿用现有字幕的“对象：动作”，例如“蓝冰：被破坏”。同类方块动作使用“被破坏”“被放置”“被踩上”等既有用词。背景音乐、唱片和刷扫提示沿用各自的现有格式。
- 动画与动画控制器使用“对象：动作”，版本或变体放在动作后的全角括号里。实体事件使用动作短语，同组事件使用相同的动词。
- 战利品表沿用“对象的掉落物”“对象的装备”“地点宝箱”等写法。迷雾使用对应地点或环境的名称。
- 配方按 caidlist 格式写为 `<工位>原料*数量+原料->产物*数量`。有序配方使用 `->`，无序配方使用 `~>`，数量为 1 时省略 `*1`。依据对应配方 ID 的原料、用量和产物填写，并引用工位、物品和方块译名。配方 ID 含历史命名时，以配方数据为准。
- 染色是无序配方，例如 `<{{block!crafting_table}}>{{item!bundle}}+{{item!ink_sac}}~>{{item!black_bundle}}`。使用墨囊、可可豆、青金石或骨粉的条目保留对应原料，与使用同色染料的条目分别记录。
