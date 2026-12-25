# 工具清单与维护边界

更新：2026-11-16。本目录保留分析、资源构建、专项回归和自动流程工具；脚本存在不代表对应生产功能已完成或全游戏验证通过。

## 发布与开发

`export-s1-content.py <初代安装目录> <新输出目录>` 读取 `STAGE.BIN` 和原版 CD ISO（或已解出的 `DAT/SUPER.DAT`），把关卡、胜败条件、对话及附加段导出到 `source-stages/stage-*.json`。同时导出职业、等级基值、物品和战斗外观目录，重建 NE 布局的 PRG 组 1–6（战斗精灵和地图）。`ne_candidate` 只映射已确认的条件和简单对白，未映射项按原索引报告；动作表保留初代实际有的序列，不推定缺失动作。`s1-map-attributes.bin` 保留初代地形属性原值，不是已转换的 NE 规则。真实数据验证了 52 关、139 个事件、777 行对话、50 张地图和 5,033 个战斗帧；输出仍不是可玩资源包。字段结构和兼容边界见[初代 IDA 分析](../doc/s1-import-evidence.txt)。

本机转换中间件位于 `analysis/content-imports/s1/import/`，其中 `first-battle/index.json` 记录首关原始地图、单位、事件和资源引用，并校验首关原版头像帧与 XMI 音乐的哈希。它不是运行时的 `content.json`，不能当作可玩关卡发布。IDA 汇编归档于本机仓库 `analysis/ida/s1/SUPER.EXE.asm`。

`source-terrain.json` 保留初代 23 种地面、13 种地物的职业修正矩阵及图块绑定，`s1-movement-table.bin` 将矩阵转置为 NE DAT6 的职业优先布局。特殊格的原码保留，不假设等价于 NE 地形。以 S1 清单加载的战斗使用原始 PRG 地形属性及转换后的 DAT6 表进行 DOS `315F2` 地形查询；`first-battle/terrain-effects.json` 为首关四种职业输出每格的返回码与三个有符号修正字节。该查询不等于完整的初代寻路规则，仍需用可运行战役验证。另导出转职与法术传承链，以及 64 项法术目录和关卡单位初始法术。编译关卡时，可用 `spells` 把初代法术 ID 显式映射为 NE 的 `[组号, 位号]`（均从 1 开始），或在单位映射中提供 `learned`。

导出目录中的 `map-resources.prg`、`map-resources.pal`、`terrain.json` 和 `terrain-names.bin` 可供引擎独立导入地图。它使用原版第 0 号调色板及原始属性，不提供地形名称、战斗规则或战役入口。验证方式：`tools\run-standalone-test.ps1 -Name map_test -TestArguments @('--s1-import', '<初代导出目录>')`。

安装初代中间资源（在安装根目录执行）：`New-Item -ItemType Directory -Force S2NE\analysis\content-imports\s1`，再运行 `python -B S2NE\tools\export-s1-content.py ..\SUPER S2NE\analysis\content-imports\s1\import`。`first-battle/index.json` 按初代编号列出首关实际使用的依赖：双方名册及精灵索引、共享物品池、死亡掉落、法术、地图及事件触发。`first-battle/portraits` 中每位角色的前三帧用于对白、第四帧用于状态；`first-battle/music` 保留编号 1、6 的原始 XMIDI，非已转换成运行时音乐。索引中有这些文件和原 `STAGE.BIN` 的 SHA-256。

`compile-s1-stages.py <初代导出目录> <映射 JSON> <新关卡目录>` 生成 NE 布局的关卡 JSON。映射对象以初代关号为键，每关提供目标 `header`、按原顺序的 `units` 以及按原索引的 `events` 替代记录；存在未映射的条件时必须提供 `conditions`。可以用 `items` 提供初代到 NE 的物品编号映射，自动转换装备与战后物品奖励；金钱奖励原值保留，其他奖励需显式提供 `sections`。首关共享道具池写入类型 256 的关卡附加段，新战役按阵营初始化；死亡掉落写入 `units[].s1_drops`，不进入个人背包。同回合被原版首条事件遮蔽的记录仅保留在源 JSON。

首关的原版类型 5 事件编成 S1 专用 opcode 241：仅匹配定向的攻击者 1/2/3 与守方首领 21，暂停普通攻击、演出后恢复场景并结算；类型 7 编成 opcode 240，在胜利事件写入旗标 10 后触发。`source-actions.json` 按原 DAT1 索引导出 176 个动作记录。`build-s1-first-battle-tables.py` 生成首关四种职业、七种道具及按外观重排的 DAT6，并附审计报告。`pack-s1-resources.py --shared-interface --first-battle` 可在测试包中加上 NE 的共享界面和 S1 原版头像、XMIDI；头像使用对话第一帧和状态第四帧。首关仍未发布为正式战役：原版动作、法术、地图特殊格及后续关卡衔接均需完成并实测，不以 NE 同号玩法资料填缺。

`stage-s1-first-battle.py <初代导出目录> <NE 目录> <初代原版目录> <新诊断目录>` 组装本地首关诊断包，使用原版地图、阵容、头像与音乐，同时保留 NE 测试宿主数据。该包禁用尚未移植的初代法术，不能安装到 `s1` 或用于打包。加 `--local-preview` 可构建本地前三战及「大剑师」过场的 `s1` 安装目录。该模式将 S1 地面、物件和大型景物放大 2×，按 Scale2x 的局部轮廓规则细化内部斜线和拐角；图块外缘、透明区和物件阴影保留最近邻结果，避免改动拼接边界。战斗人物帧继续最近邻放大 2×。转换同步更新景物尺寸和资源索引，不改格坐标、人物脚底锚点或动作序列。地图与战斗精灵的像素重映射到 NE 调色板，保留透明和物件阴影索引，避免将普通颜色映射到 NE 的循环色；共享 UI 直接使用 NE 调色板。原始导出、诊断包和独立头像不改色。换关保留重叠玩家角色的成长、装备及队伍金币、共享道具；过场结算招募但不发放战斗经验，结束后返回标题。转换报告和备份集中放在本机 `analysis/content-imports/`。

加 `--full-campaign` 可组装完整的 52 关本地战役资源。将输出目录作为安装根下的 `s1/`，并用 `export-s1-media.py` 补齐开场、结局旁白及角色卡；已有合规尺寸的重绘图会保留。`campaign-audit.json` 记录未移植或近似转换的原版事件、法术和道具行为，不属于运行资源。用 `test-s1-campaign-flow.ps1 -ResourceDirectory <S1 目录>` 验证主线、各支线入口、35→52 和两种结局；测试用隔离存档及无界面启动，只模拟战斗胜利和秘境发现，其他流程走正常界面与结算，不验证战斗规则或秘境格的实际走法。全关组装也从原版 `SHOP.BIN` 导入固定宝箱道具；测试副本把首关主角初始格移到 `(6,26)` 后，可加 `-FirstChest` 验证实际走到 `(5,27)` 时入库一次，且读档后不会重生。

已有 S1 安装可运行 `stage-s1-promotions.py <S1 安装目录> <初代导出目录> <该安装原有的 campaign-audit.json> <新输出目录>`，生成补齐转职的五个资源文件。备份后成组替换，不要覆盖存档、关卡或重绘图。完整战役新构建已包含转职，不必再运行迁移工具。原版 `SUPER.EXE` 的 `2ACE1` 中终阶不能转回。本移植版为 S1 增加终阶到本系初阶的候选（共享战士树回士兵），沿用现有转职条件、等级重置和成长规则。已经支持转职的安装可用同一工具加 `--return-only`，仅更新 `KINDSP.BIN`，不改动存档。

S1 战场形象可用 `stage-s1-visual-plan.py --s1 <原版外观安装或备份> --ne <NE> --dr <DR> --plan <方案 index.html> --output <新目录>` 构建全量替换包。方案 HTML 和 `s1-visual-slots.csv` 必须在同一目录。输出包含两域同步的 PAL/PRG/DAT、四向战场精灵对照及逐槽动作报告；不直接覆盖安装。对照使用同画布、同脚底锚点。仅沿用已有动作和调整调色板，保持原有动作槽与帧数；缺少专用姿势时借同一供体已有的普攻，不混回 S1 帧、不重绘。先验证并备份，再成组替换。若要从替换包恢复原外观，使用 `reuse-s1-battle-sprites.py --s1 <安装目录> --restore-from <有原版战场形象的完整S1构建> --audit <campaign-audit.json> --output <新输出目录>`。备份后成组替换输出的 PAL/PRG/DAT；只还原 PRG 两组战场人物资源，DAT 仅同步内嵌 PAL，不替换职业、关卡或存档。S1 原版关卡和动作表保留原朝向编号；运行时读取关卡时换成引擎编号，选原版动画时换回，NE/DR 不转换。旧战场存档可能混有两种来源的方向值，加载时不猜测或批量改写；下一次移动或转向后按新规则显示。还原命令加 `--enlarge` 可在未额外放大的原画快照基础上把人物再放大约 25%，保留调色板、帧编号、脚底锚点与战场格坐标；不放大地形或界面。

初代美术重绘从仓库目录运行 `pwsh -File .\tools\redraw-s1-art.ps1`，默认用 `gpt-image-2` 生成首批五张。加 `-Plan` 只列出素材和输出路径；加 `-Check` 通过绘图 CLI 离线校验实际参数，不调用绘图服务。默认在 Codex 本机目录里找 `image_gen.py`，优先使用 `out\s1-imagegen-venv` 的 Python（需安装 `openai`），然后找仓库 `.venv` 或 PATH 上的 Python；也可显式使用 `-ImagegenCli`、`-Python`。正常运行时，API 配置优先取当前终端环境，缺失时从 Windows 用户环境读取，仅在启动绘图 CLI 时传入，不打印或写入脚本。

S1 未选中的单位停在当前帧，不随全局待机时钟循环；点选单位时保留当前动画组和帧，不再沿用 NE 的选中动作；移动使用 DOS `17FF5` / `222A0` 对应的第 0 组四向序列，攻击仍独立选帧。头像按 DOS `1D4B2` 读取：有角色编号优先用自身头像；无编号单位用原 DAT1 职业记录 `+0Ah`，导入到 `KINDSP.BIN` 的职业头像字段。构建器会把职业头像也打入 `portraits.bin`，供未加载 PNG 时显示。已安装的完整战役可从新构建成组更新这两个文件，无须覆盖重绘、关卡或存档。回归测试：`tools\run-standalone-test.ps1 -Name battle_test -TestArguments @('--s1-action-economy', '<S1 安装目录>')`。

S1 战报中的「强度」是运行时根据单位属性等计算的综合值。导出的 `KINDSP.BIN` 在有效职业记录 `+0x21` 写入中性系数 10（共享公式中的 10/10），避免漏填的 0 把所有单位的强度压到下限 1。这不是原版职业强度排名，也不改变职业属性、成长、命中或伤害公式；使用该强度的战报、AI 和经验计算都会读到修复后的值。旧安装只需换用同版本重新构建的职业表，无需迁移存档。

如果 `OPENAI_BASE_URL` 只有主机地址，脚本仅在绘图 CLI 子进程运行期间为它补上 `/v1`；已指定的 API 路径不变。失败时会显示错误类别和图片编号，不输出原始服务响应。确认首批构图、人物辨识度和透明边缘后，加 `-Batch All` 跑全部 113 张。已有 PNG 草稿会跳过；需要重画时移走相应草稿再重跑。头像仍输出到 `out/s1-art-redraw/raw/portraits/`。加 `-Batch ScenePilot` 只重跑标题和结局 34，改为仅提交 S1 原图作为构图参照，明确要求保留人物数量、位置和留白，不得添加新人物。新版场景另存于 `out/s1-art-redraw/scene-revision/`，旧试稿和已生成的头像不动。若只重绘被误换成参考人物的五张偶数头像（80、124、134、138、200），使用 `-Batch PortraitFix`：仅提交各自的 S1 原图，结果另存 `out/s1-art-redraw/portrait-revision/portraits/`，不覆盖原先的输出。脚本不会自动部署或覆盖画集。

对自己持有的 DOS 原版运行 `export-s1-media.py <初代原版目录> <s1 安装目录> --ffmpeg <FFmpeg>`。标题和十张结局静画按 DR 规格输出 640×480，102 张偶数头像按 106×124 输出，奇数状态头像在运行时按 NE 规则线性缩为 92×111；不重新导出已符合尺寸的 PNG，以保留手工替换图。状态页保留现有二进制头像回退。初代启动时直接进入静态标题菜单，按 CD 音乐设置播放曲号 21；选择「开始游戏」后先选难度；确认后播放原版 `CUT01`（`texture/cutscene/movie-1.flc`），播放结束或按键／点击跳过后直接进入第一关。完整战役第 35 关胜利后播放 `OVER.FLI` 和两段静画旁白，再进入第 52 关；第 52 关的抉择决定旁白分支，随后按队伍成员播放原版角色卡，结束后回标题。十张角色卡来自 DOS DAT 12–21（`texture/ending/cast-1.png` 至 `cast-10.png`），不是 `STORY.CEL` 静画。DOS `69773` 以第一轨（数据轨 1）加曲号定位 CD 音轨，所以曲号 1–23 使用 `MP3/SUPERSP_A02.mp3`–`A24.mp3`；关闭 CD 音乐、对应 MP3 缺失或播放曲号 24 时，使用 `music/<曲号>.mid`。对应 MID 生成后，旧 `.xmi` 只需保留在导出资料或旧安装中，不是发布依赖。转换后的游戏素材仅供本地使用，不提交到源码仓库。

`restore-dr-classes.py <工作区> <新输出目录>` 从旧 319 职业移植版、原 DR 导出资源、职业编号备份和《复仇北方互转表.xlsx》构建迁移文件，不写入现行资源或存档。DR 原始编号 1–162 恢复；旧移植编号保留供载入旧存档，现行互转入口使用 `content.json` 的 `cross_class_promotions`。DR 专属链不按同名自动配对，保留表中指定及后续明确指定的配对；圣骑士跨线配对取消。空白行不添加额外配对，明确排除优先于同名匹配。不要再运行历史的全局职业替换工具覆盖此版本。

后续修正规则优先于表格及同名匹配：DR 公主只与 NE 公主互转，不与 NE 贵族公主互转；两边的女王不互转。已导入的职业编号仍保留供旧存档读取。

NE 英雄不参与跨线转职；DR 英雄只与 NE 清風互转，DR 大师与 NE 小丑互转。同名但原版职业性别不同的剑士（DR 男、NE 女）和巫师（DR 女、NE 男）不互转；个别原版 NPC 混用的职业不据此定性。两边原有转职分支不变。

旧的 252／319 职业试用版迁移链已退役，不应对现役 DR 资源重复执行。世界地图修复保留DAT7前四张共用界面背景，只替换并重映射末两张地图标记。

DR 法师及神官移动修复：`python tools/repair-dr-movement.py` 只读检查现行 336 职业资源，加 `--apply` 才写入 `dr/KINDSP.BIN`。旧导出将原 DR 职业记录偏移 `+17` 的装备类别误用作移动类型；完整转换及修复均对这两系采用原始记录偏移 `+18` 的移动值。修复仅更新原 DR 职业与对应的旧存档兼容编号的移动字节，保留真正会浮空的职业和移植的 NE 职业。

DR 弓具按 `SUPER2` 的 `41E76` / `424EF` 使用非直线的环形射程，最小和最大距离仍取原武器字节。原物品编号 247、248 是汇编中明确保留的直线例外。转换只修改 DR 弓具，不改变 NE 物品或任何物品编号。

`export-dr-route.ps1` 的 `skills.json` 保留原版 105 条法术的组、槽位、效果和 27 字节记录，供校对，不是运行时技能表。DR 正式关卡仍使用 NE 技能表，但加载初始单位（含增援）时先修正已确认的错槽：核融爆使用黑暗漩渦、狂雷怒濤使用連環閃電、冰柱漩渦使用寒冰風暴、降低防禦使用会同时降低攻防的毒擊；金蠶蠱、裂地術、吸血大法、黑暗漩渦和傀儡血咒改用 NE 同名记录。这不是原版 105 条法术的完整移植，替代法术沿用 NE 的射程、伤害和消耗；两个来源若指向同一技能则合并。NE/S1、共用序章和道具直接施法不变。

旧 DR 存档只在角色身份、职业、阵营和完整旧技能位均与当前关卡来源吻合时自动迁移。不匹配的角色（例如转职、额外学技或仅存在于前一关的队员）保留原技能，避免覆盖后天习得的 NE 法术。新存档及迁移后重新保存的 DR 存档带 `S2NEDRS` 扩展标记，避免二次转换；这种存档须用支持该标记的版本打开。回归测试：在仓库根目录运行 `.\tools\run-standalone-test.ps1 -Name dr_spell_test`。

DR大地图修复：`repair-dr-worldmap.py` 从原DR导入完整底图、102个地点和原标记，修正15字节地点记录到NE的14字节布局及商店物品编号；仅替换相关BIN/DAT内容，并同步容器内PAL，备份于 `out/dr-worldmap-backup`。`--check` 只读验证已部署内容与原资源一致及重复执行无变化。完整转换入口 `convert-dr-content.py` 同步处理，避免重新导出退回NE地图。

DR 正式关卡从 `dr/stage/stage-1.json` 至 `stage-103.json` 读取。开场、战斗、部署、剧情、胜败、奖励、路线及单位初始携带物均以这些 JSON 为准；JSON 加载仅转为现有 NE 内存布局；DR 法术迁移使用上述独立的存档扩展。地图、音画、职业与物品仍使用现有资源；`SUPERSP.BIN` 仍需随包分发。缺少清单中任一关卡文件或字段无效会报错，不回退到该关的旧二进制记录。

完整转换直接把初始背包写入 `stage`，不生成独立 `inventory` 目录。`python tools/dr_stage_json.py <DR目录>` 可用 BIN/PAL 重生成已有的关卡 JSON，保留其中的初始背包，但会覆盖其他 JSON 修改。旧目录 `stages` 可作为读取输入，生成与职业恢复输出只写 `stage`。日常改关卡直接编辑 `stage`；不要重排旧档已引用的事件或单位。`units[].record` 保留 101 字节 NE 布局，`units[].inventory` 单独列出四个携带物编号。

Windows 本地运行包包含 `ne/`、`dr/` 和 `s1/`，各自使用 `stage/`；EXE、DLL、`chinese.ttf`、`cc/` 与 `audio/` 音色库为共享资源。打包会验证三个战役的关卡及 S1 媒体，并排除个人 `SAVE`、`.s2ne-backup` 和可选的纹理归档源 `ne/texture1/`。转换中间文件应放在安装目录之外。安装根的 BAT 入口转发到仓库脚本，可从任意当前目录调用。

项目自有模块和类型使用不带 native_/original_、Native/Original 的领域名称；
共享 CRT 随机流为 `RandomStream`（`random_stream.h`），战斗百分比表仍为 `Random`。
独立测试调用示例：`tools\run-standalone-test.ps1 -Name settings_test,battle_reports_test`；
`-TestArguments @('--terrain-bonuses')` 可选择专项路径。旧前缀测试名仍可输入，
实际编译文件和输出 EXE 使用新名。历史分析、资源/协议字段和 MLCC 复制文件不改名。

| 工具 | 保留原因与用法边界 |
|---|---|
| 安装根 `copy-json.bat` / `script/copy-json.bat` | 从仓库 `json` 同步 `stage-*.json` 到 `ne/stage/`，并同步 `towns.json` 到 `ne/`。不删除本地文件，不复制参考 JSON 或分析报告。 |
| 安装根 `publish-release.bat` / `script/publish-release.bat` | 使用已有的 Windows x64 Release 二进制，先同步 NE JSON、校验资源，再用 7z 打包并核对条目和大小；不构建程序。若同时存在已导出的 `S2NE-android-release.apk` 和 `readme-apk.txt`，则一并收录，不构建 APK。 |
| `package-game.ps1` | 接受 `-ResourceDirectory`，调用同一个发布脚本；可用 `-RebuildTextureArchive` 将 `ne/texture1` 打成 `ne/texture.zip`，源目录不入发布包。 |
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

`export-dr-endings.py`从本地DR源资源导出十张结局全身图、人物顺序表、原剧情文本、背景及五段动画到`dr/texture/ending`；完整转换也会调用此导出。更新现有运行资源时可只部署新增的`121.png`、`story.bin`和`movie-11.flc`至`movie-15.flc`，保留已重绘的`111.png`至`120.png`。

旧试用版回归 `test-dr-data.py` 保留独立的跨线转职等检查；依赖 252 职业资源与 `out` 备份的旧检查不适用于现役资源，不能把全套直接当作现役验收。历史图像与维护工具仍可能需要手工提供旧备份。

| 工具 | 保留原因／风险 |
|---|---|
| `simplify-resource-images.py` | 将审计导出转换为PNG/TXT；背景每编号一张，完整流水多帧取最长色段8/13帧、统一100ms，不叠加、不求公倍数；法术Alpha及人物集中帧表，无indices/JSON及不透明副本。源哈希检查后读取，不覆盖旧输出；当前输出textures-sdl-compact，游戏--texture-experiment可加载实验，尚非全战场迁移。 |
| `export-resource-images.py` | 原CEL界面／头像／133组法术、PRG地面／物件／景物／人物帧／50张战场大图导出；人物按外观／动作／方向分目录，法术按图组分目录并保留索引、混色与播放表。支持合并PRG，输出必须新目录，不改原资源或生产读取器；影片暂不处理。范围与用法见[图片导出](../doc/resource-images.md)。 |
| `export_functions.idc`, `opening.idc`, `ida_opening.py` | IDA导出与开场分析；只能在IDA环境运行。 |
| `extract-windows-cd.ps1` | 从用户本地原光盘提取资源。 |
| `recover-intro.ps1` | 原视频头恢复及分析重现；日常游戏已直接读取原资源，不需重复执行。 |
| `generate-stubs.ps1` | 函数表／stub原始生成器；会覆盖生成文件，不可用于日常“补功能”。保留以重现分析来源。 |

排查 S1 借用形象的颜色时，先对照供体帧和 `battle-sprite-report.json` 的换色记录。未换色的帧沿用共用调色板的原索引；战斗中，已行动单位另有灰化提示，炎魔等用到循环色的形象会随画面调色板轮转。这两种运行时效果不会写入人物资源。

复现八种 S1 外观修订：运行 `stage-s1-visual-plan.py` 构建时加 `--refine-original <初代导出目录>`。职业 53、54、55、61、62、80、83、85 的实战槽改用 S1 原始动作帧，经边缘导向放大和分色阶微调，保留四向、锚点和动作序列，不补画新动作。职业对照优先显示有效槽；61、62 的闲置 PMAN 槽不作为代表。

## 已清理

- `clean-development-output.ps1`：已执行的一次性清理，写死历史保存路径且会删除out中的其它文件；保留证据为 `out\retained-saves\manifest.json`，不保留危险的重复执行入口。
- `measure-campaign002-slots.ps1`：已删除；Python版本与真实六图fixture的144行预算、最短距离、路径费用一致，历史战役文档中的旧名称仅表示当时证据来源。

其它历史专项仍有回归／证据意义，不能仅因旧默认路径或暂未引用就判定无用。未删除个人SAVE、源光盘、分析数据库及历史验证证据。
