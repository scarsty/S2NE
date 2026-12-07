# 工具清单与维护边界

更新：2026-11-16。本目录保留分析、资源构建、专项回归和自动流程工具；脚本存在不代表对应生产功能已完成或全游戏验证通过。

## 发布与开发

`restore-dr-classes.py <工作区> <新输出目录>` 从旧 319 职业移植版、原 DR 导出资源、职业编号备份和《复仇北方互转表.xlsx》构建迁移文件，不写入现行资源或存档。DR 原始编号 1–162 恢复；旧移植编号保留供载入旧存档，现行互转入口使用 `content.json` 的 `cross_class_promotions`。DR 专属链不按同名自动配对，保留表中指定及后续明确指定的配对；圣骑士跨线配对取消。空白行不添加额外配对，明确排除优先于同名匹配。不要再运行历史的全局职业替换工具覆盖此版本。

后续修正规则优先于表格及同名匹配：DR 公主只与 NE 公主互转，不与 NE 贵族公主互转；两边的女王不互转。已导入的职业编号仍保留供旧存档读取。

NE 英雄不参与跨线转职；DR 英雄只与 NE 清風互转，DR 大师与 NE 小丑互转。同名但原版职业性别不同的剑士（DR 男、NE 女）和巫师（DR 女、NE 男）不互转；个别原版 NPC 混用的职业不据此定性。两边原有转职分支不变。

`split-dr-npc-classes.py` 在现有252职业之后追加67个DR通用职业副本（253..319），只供敌人和不可控NPC使用；保留我方编号、转职BYTE分支及已有专属DR职业。复用现有DR原帧，恢复原职业动作、移动类别和导入成长表；NPC不提供转职分支。`content.json` 的 `npc_classes` 负责控制权映射，加载旧档只迁移内存副本，不覆盖存档。原始装备类别仍转换为运行时类别，成长仍为既有确定性适配，不代表完整DOS规则还原。部署前备份到 `out/dr-npc-class-backup`，禁止在已拆分数据上重复追加或运行旧的全局职业修复工具。

`repair-dr-axe-classes.py` 仅修正DR原斧系1、32..36的NE职业对应，连同动作、动画、成长、转职分支同步；不改玩家档，备份 `out/dr-axe-class-backup`。`trial-dr-ne-classes.py` 同步采用斧系映射。世界地图修复保留DAT7前四张共用界面背景，只替换并重映射末两张地图标记。

DR大地图修复：`repair-dr-worldmap.py` 从原DR导入完整底图、102个地点和原标记，修正15字节地点记录到NE的14字节布局及商店物品编号；仅替换相关BIN/DAT内容，并同步容器内PAL，备份于 `out/dr-worldmap-backup`。`--check` 只读验证已部署内容与原资源一致及重复执行无变化。完整转换入口 `convert-dr-content.py` 同步处理，避免重新导出退回NE地图。

DR 正式关卡从 `dr/stages/stage-1.json` 至 `stage-103.json` 读取。开场、战斗、部署、剧情、胜败、奖励、路线及单位初始携带物均以这些 JSON 为准；加载时转为现有 NE 内存布局，不改存档格式。地图、音画、职业与物品仍使用现有资源；`SUPERSP.BIN` 仍需随包分发。缺少清单中任一关卡文件或字段无效会报错，不回退到该关的旧二进制记录。

完整转换直接把初始背包写入 `stages`，不生成独立 `inventory` 目录。`python tools/dr_stage_json.py <DR目录>` 可用 BIN/PAL 重生成已有的关卡 JSON，保留其中的初始背包，但会覆盖其他 JSON 修改。日常改关卡直接编辑 `stages`；不要重排旧档已引用的事件或单位。`units[].record` 保留 101 字节 NE 布局，`units[].inventory` 单独列出四个携带物编号。

项目自有模块和类型使用不带 native_/original_、Native/Original 的领域名称；
共享 CRT 随机流为 `RandomStream`（`random_stream.h`），战斗百分比表仍为 `Random`。
独立测试调用示例：`tools\run-standalone-test.ps1 -Name settings_test,battle_reports_test`；
`-TestArguments @('--terrain-bonuses')` 可选择专项路径。旧前缀测试名仍可输入，
实际编译文件和输出 EXE 使用新名。历史分析、资源/协议字段和 MLCC 复制文件不改名。

| 工具 | 保留原因与用法边界 |
|---|---|
| 根目录 `publish-release.bat` / `publish-release.ps1` | 用户手动构建Release、复制运行文件并打ZIP；BAT同步运行，全ASCII入口避免cmd中文代码页问题，无pause、无新窗口，返回退出码。中文PS入口兼容保留。`-SkipBuild`复制并重打包。日常修改不自动发布。 |
| `package-game.ps1` | 检查打包输入、临时ZIP与条目；调用下面两项，并纳入 `texture`、`chinese.ttf` 与 `cc` 词典目录。纹理仍可在后续资源处理完成后重新打包。 |
| `publish-runtime.ps1` | 仅被显式完整发布开关引用；完整发布复制 SDL3、SDL3_mixer、SDL3_ttf 及其 FreeType/PNG/zlib/bzip2/Brotli 依赖。日常 Release 只同步 `S2NE.exe`，不打包、不复制运行库，Debug 不同步。 |
| `pack-disc-resources.ps1`, `pack_resources.py` | 原DAT/PRG去重容器构建及无损资源保留。 |
| `export-class-catalog.ps1` | 导出离线职业图鉴。NE 读取当前 `KINDSP.BIN`；DR 读取原版导出的 `json/dr/classes.json`，用原始职业编号显示名称和转职，不含移植时的替换职业及 NPC 副本。默认输出到新的 `class-catalog` 目录。使用 `-AuthorizedImages <目录>` 时，NE 使用该目录下的 `ne/<职业ID>.png`（可用 `export-resource-images.py --class-standing-only` 导出），DR 固定使用 `exported-battle-characters/dr` 的原版站立精灵，缺图时失败。外发时一起打包 `index.html` 和 `images`。 |
| `format-code.ps1` | 固定VS clang-format22，显式使用 `C:\project\_clang-format`，格式化后dry-run。 |
| `check-nested-conditionals.py` | C++语法树检查；依赖tree-sitter及tree-sitter-cpp，不修改源码。 |
| `measure-startup.ps1` | 有界启动耗时测量；dummy不代表桌面显示耗时。 |

## 自动流程与回归（保留）

| 工具 | 用途 |
|---|---|
| `check-semantic-campaign.ps1` | 主语义控制器，包含多关策略、保存、等待、错误恢复；尚未迁移Python。 |
| `invoke-campaign002-actions.ps1`, `campaign002-branch.ps1` | 审核源档哈希、动作批、分支确认、转职历史及终局边界；有相互依赖，尚未迁移Python。 |
| `start-campaign-002.ps1` | 原开场／经营／部署入口专项；默认EXE是历史输出，运行前显式指定当前Release。 |
| `check-campaign002-branch.ps1` | 分支／转职审计／停滞回归。 |
| `check-campaign002-town-gate.py`, `check-campaign002-town-gate.ps1` | 城镇服务门禁已实质迁Python：`python tools\check-campaign002-town-gate.py --save <源档> --executable <当前Release> [--village]`。PS仅保留原参数的兼容入口，要求PATH中有Python 3.10+。Python逐请求核对ID、180秒超时不重发、独立日志及SAVE、源档SHA256不变，并在所有退出路径回收自己启动的进程。有村93／无村96真实旧fixture均经当前Release验证通过。 |
| `check-assistance-boundary.ps1` | 检查经验辅助的授权与日志边界。 |
| `check-stdio-contract.ps1`, `check-story-choose-scroll.ps1` | 协议前后置条件及选择滚动期间输入锁回归。 |
| `check-stdio.py`, `check-stdio-ai-skill.py`, `check-stdio-skill.py` | 输入协议、AI施法与合法已学技能专项。 |
| `check-stdio-ai-skill.py --status/--damage/--direction/--drain/--mixed` | 各模式互斥；不带模式测试治疗。默认当前`out\x64\Release\S2NE.exe`，可`--executable`指定。先运行`ai_skill_test`生成受控fixture；六种模式已用当前Release通过，不是自然战役证明。 |
| `check-stdio-growth.py`, `check-stdio-growth-demo.py`, `check-stdio-natural-learning.py` | 成长、经验展示与自然习得；后两项复用前者，不能单删被复用脚本。 |
| `play-stdio.py` | 可见窗口交互管道，不是自动战斗策略。 |
| `assist-campaign002-baoer.ps1` | 历史授权经验辅助；非正常奖励，不默认运行。 |
| `cure-campaign002-stone.ps1`, `prepare-campaign002-leader.ps1`, `prepare-campaign002-weapons.ps1` | 原物品、领导与装备专项动作；部分默认EXE为历史路径，应显式指定或先核对。 |
| `probe-campaign002-rescue.ps1`, `inspect-campaign002-route.ps1` | 救援与路线诊断；有fixture／关卡前提，不当通用策略。 |
| `run-campaign002-stage126-story.ps1` | 第126关剧情续接专项。 |
| `measure-campaign002-slots.py` | 已迁移的第89关六部署槽有向Dijkstra上界测算：`python tools\measure-campaign002-slots.py <证据目录> --reserve 45`。原路径费用、144行输出及T2假定敌位置保留；同距离同成本平局按坐标确定，不再依赖哈希遍历次序。不是敌AI预测或可执行战术证明。 |
| `campaign002-preview.cpp`, `campaign002-threat.cpp` | 调用生产C++规则的只读预估／威胁分析；不迁移成另一套Python战斗公式。 |

大型控制器的Python迁移须逐项保留源档哈希、隔离SAVE、请求日志、超时不重发、合法转职、剧情选择审核及可见模式交回控制等语义，并用同一fixture对比行为。迁移完成前保留原脚本，不用Python套壳伪称已迁移。

## 逆向与原资源维护（非日常运行）

`match-dr-class-names.py`：在319职业资源上安装确定同名职业及语义对应，对我方、友军和敌军全部生效，保持职业编号和存档不变。清风、刑天、伊娃、秋月、依琳娜、芙蓉、戴薇拉、无双的原DR专属职业链68..99及152优先保留，即使与NE同名也不替换。语义对应为斥候→弓兵、牧师→修士、主教→大神官、暗黑骑士→黑骑士、刺客→杀手、女祭司→圣徒、女主教→祈导师、女神官→圣女；女性分支不套男性神职。NE职业记录、成长、基准和动作/外观替换；保留原DR头像，以及NE未涵盖的DR武器动作以免现有巨斧等装备失去攻击。可控角色仅在完整NE后继均已导入时替换转职分支，否则保留原树；NPC不加入转职。备份和哈希在out/dr-exact-name-backup，后续资源变化时拒绝覆盖。

`repair-dr-data.py` 对当前252职业DR试用资源做有备份的定点修复，不重跑完整转换：
`export-dr-endings.py`从本地DR源资源导出十张结局全身图、人物顺序表、原剧情文本、背景及五段动画到`dr/texture/ending`；完整转换也会调用此导出。更新现有运行资源时可只部署新增的`121.png`、`story.bin`和`movie-11.flc`至`movie-15.flc`，保留已重绘的`111.png`至`120.png`。

斥候映射NE男性弓兵（4，而非女性射手39）、DR专属职业的NE实力量表倍率归一为10、索妮娅最初三种神术映射NE神术组、
从原DR BIN第4组bigmap目录恢复地图固定物品到NE第5类物品链。
原DR每标记一个固定物品，NE四候选槽填相同物品；保留原版拒绝第11关无效物品273的行为。
执行后用 `test-dr-data.py` 核对原始字段和已部署字节。备份及哈希位于
`out/dr-data-corrections-backup`；后续资源已变化时拒绝覆盖。未改任何存档或ITEMSP装备掩码。
旧存档保留已保存的角色技能／职业／能力，初始修正应开新DR战役验证。
后期索妮娅新增技能及其他DR技能组仍未完成语义转换，不能视为全部法术已适配。

| 工具 | 保留原因／风险 |
|---|---|
| `simplify-resource-images.py` | 将审计导出转换为PNG/TXT；背景每编号一张，完整流水多帧取最长色段8/13帧、统一100ms，不叠加、不求公倍数；法术Alpha及人物集中帧表，无indices/JSON及不透明副本。源哈希检查后读取，不覆盖旧输出；当前输出textures-sdl-compact，游戏--texture-experiment可加载实验，尚非全战场迁移。 |
| `export-resource-images.py` | 原CEL界面／头像／133组法术、PRG地面／物件／景物／人物帧／50张战场大图导出；人物按外观／动作／方向分目录，法术按图组分目录并保留索引、混色与播放表。支持合并PRG，输出必须新目录，不改原资源或生产读取器；影片暂不处理。范围与用法见[图片导出](../doc/resource-images.md)。 |
| `export_functions.idc`, `opening.idc`, `ida_opening.py` | IDA导出与开场分析；只能在IDA环境运行。 |
| `extract-windows-cd.ps1` | 从用户本地原光盘提取资源。 |
| `recover-intro.ps1` | 原视频头恢复及分析重现；日常游戏已直接读取原资源，不需重复执行。 |
| `generate-stubs.ps1` | 函数表／stub原始生成器；会覆盖生成文件，不可用于日常“补功能”。保留以重现分析来源。 |

## 已清理

- `clean-development-output.ps1`：已执行的一次性清理，写死历史保存路径且会删除out中的其它文件；保留证据为 `out\retained-saves\manifest.json`，不保留危险的重复执行入口。
- `measure-campaign002-slots.ps1`：已删除；Python版本与真实六图fixture的144行预算、最短距离、路径费用一致，历史战役文档中的旧名称仅表示当时证据来源。

其它历史专项仍有回归／证据意义，不能仅因旧默认路径或暂未引用就判定无用。未删除个人SAVE、源光盘、分析数据库及历史验证证据。
