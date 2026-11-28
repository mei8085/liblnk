# liblnk 快捷方式头部“启动偏好”解析与展示分析

> 分析对象：liblnk 源码工作区 `task/445`（提交 `e3d18f1`，项目版本 `20261105`）
> 核心问题：**快捷方式中保存的窗口状态、热键等“启动偏好”，在二进制、库接口、文本/Python/调试展示三层分别被如何表达；这些偏好与目标身份、启动上下文之间能支持什么结论，哪些只是格式记录的意图、哪些必须靠外部证据证实的执行事实。**
> 验证方式：静态源码审阅 + 从源码完整构建（普通版、`--enable-debug-output` 版、`--enable-python` 版）+ 手工构造 LNK 样本逐项实测（见第 8 节）。

---

## 0. 结论速览

| # | 结论 | 关键位置 |
|---|---|---|
| C1 | `ShowWindow`（偏移 60，4 字节）与 `Hot Key`（偏移 64，2 字节）在解析层被**逐字节原样解码**，不校验枚举、不做归一化、不记录“是否存在”；任何 32/16 位值都能让文件成功打开。 | `liblnk/liblnk_file_header.c:271-277` |
| C2 | 公开 getter 只回传原始数值，且**恒定返回 1**，没有“未指定/0 表示不可用”的返回语义；因此“已知值、未指定、未识别”三者在库层只有一个表示：原始整数。 | `liblnk/liblnk_file.c:2996-3072`、`:3077-3153` |
| C3 | 文本展示层对两者**只输出原始数值**（`Show Window value : 0x%08x`、`Hot Key value : %u`），没有任何符号化解释。相比之下，文件属性标志是“原始值 + 文字解码”，数据标志则只输出解码文字而不输出原始值——同一份头部字段在展示层的处理粒度并不统一。 | `lnktools/info_handle.c:1035-1071` |
| C4 | 真正与“启动方式”相关的数据标志（`RunAsUser`、`RunInSeparateProcess`、`RunWithShimLayer`、`ForceNoLinkInfo`）在**文本输出中完全不可见**；用 `0x00000000`、`0x00002000`、`0x00020000` 三个只差该位的样本，`lnkinfo` 文本逐字节相同。 | `lnktools/info_handle.c:812-870`；实测第 8.3 节 |
| C5 | 调试层对高位数据标志的**标签与当前格式文档错位**（自 `0x00400000` 起每个标签等于文档中上一项的名字），且完全不输出 `0x04000000`。可追溯的解释必须以原始位 + 文档表为准，不能采信调试标签。 | `liblnk/liblnk_debug.c:144-173` vs `documentation/…asciidoc:205-211` |
| C6 | `ForceNoLinkInfo`（“忽略位置信息”）**未被解析器执行**：置位后 location information 仍被读取并在文本中展示。格式声明的处理意图与库的实际行为不一致。 | `liblnk/liblnk_file.c:1261`；实测第 8.4 节 |
| C7 | 与启动外观直接相关的 console properties / console codepage / shim layer 三个数据块**只打印签名**，内部字段未解析（console 结构体本身是 `/* TODO */`），因此“全屏、窗口尺寸、控制台代码页、shim 名称”等启动偏好经 liblnk 无法获得。 | `liblnk/lnk_data_blocks.h:55-66`、`lnktools/info_handle.c:2393-2434`、`:2460-2713` |
| C8 | 这些字段只能支持“创建者记录的启动意图”这一层结论；**不能**单独支持“目标被执行”“热键被按下”“以某用户身份运行”等执行事实。目标身份来自 shell item 列表/位置信息/tracker GUID，与上述偏好是彼此独立、无交叉校验的字段。 | 第 4-6 节 |

一句话：**库层对启动偏好“零解释、零损失”地保存原始值；文本层对它们“仅原样露出、不做解释”，同时把与执行环境有关的标志整段隐藏。** 因而任何“该快捷方式会隐藏窗口/以管理员运行/全屏运行”的说法，都必须回到原始位与格式文档，并补充执行侧证据。

---

## 1. 范围与方法

### 1.1 范围

- 文件头 `ShellLinkHeader` 中与启动表现相关的字段：`ShowWindow`（偏移 60）、`Hot Key`（偏移 64），以及与之相邻、常被一并解读的 `File Attribute Flags`（偏移 24）、`Icon Index`（偏移 56）、头部时间戳/文件大小（偏移 28–55）。
- 数据标志（偏移 20）中描述启动/解析行为的位：`ForceNoLinkInfo`、`RunInSeparateProcess`、`RunAsUser`、`RunWithShimLayer`、`NoPidlAlias`、`ForceNoLinkTrack`、高位未识别位。
- 与启动外观相关的额外数据块：console properties（`0xA0000002`）、console codepage（`0xA0000004`）、shim layer properties（`0xA0000008`）。
- 展示路径：`lnkinfo` 文本输出、`pylnk` Python 绑定、`-v` 调试输出（需 `--enable-debug-output` 编译）。

不在范围：目标身份字段本身的完整取证（卷身份部分可参见同系列工作区的 `lnk-volume-identity.md` 分析），以及 shell item 内部结构（由 libfwsi 负责）。

### 1.2 方法

1. 静态阅读解析、getter、文本展示、调试输出、Python 绑定与测试代码。
2. 用 `synclibs.sh` 同步 libyal 依赖后，`autogen.sh` + `configure` 从源码构建三套产物：
   - 普通版（默认，无调试输出）：`/tmp/lnkanalysis/build/`；
   - 调试版（`--enable-debug-output`）：`/tmp/lnkanalysis/build-debug/`；
   - Python 版（`--enable-python`）：`/tmp/lnkanalysis/build-py/`。
3. 以 76 字节合法头为基底构造一批 LNK 样本（脚本位于仓库外的 `/tmp/lnkanalysis`），逐个改变 `ShowWindow`、`Hot Key`、`data_flags`、属性标志与额外数据块，比较库返回值、文本输出、调试输出与 Python 属性。

构建与依赖目录均在仓库外（`/tmp/lnkanalysis`）；同步出的 `libbfio/` 等目录被 `.gitignore` 中“Local library dependencies specific files”一节忽略，除本报告外工作区保持干净。

---

## 2. 数据流：二进制 → 内部结构 → 公开结果 → 展示

### 2.1 二进制布局

`liblnk/lnk_file_header.h:36-104` 定义了 76 字节头，相关字段：

```
偏移 20  4B  data_flags
偏移 24  4B  file_attribute_flags
偏移 28  8B  creation_time (FILETIME)
偏移 36  8B  access_time
偏移 44  8B  modification_time
偏移 52  4B  file_size
偏移 56  4B  icon_index        （文档：有符号）
偏移 60  4B  show_window       （文档：无符号）
偏移 64  2B  hot_key
偏移 66  2B  unknown1/reserved
偏移 68  4B  unknown2/reserved
偏移 72  4B  unknown3/reserved
```

文档对应：`documentation/Windows Shortcut File (LNK) format.asciidoc:150-173`；`Show Window` 取值表见 `:883-909`（0–11、0xCC），`Hot Key` 双字节定义见 `:911-962`。

### 2.2 解析层：只做端序与边界，不做语义

`liblnk_file_header_read_data`（`liblnk/liblnk_file_header.c:171-408`）只做三件事：

1. 校验 `header_size == 76`（`:199-214`）与类标识 GUID（`:215-228`）；不合法则整个文件打不开。
2. 小端拷贝全部字段（`:243-277`），其中：
   ```c
   byte_stream_copy_to_uint32_little_endian( ...->show_window, file_header->show_window );  // :271-273
   byte_stream_copy_to_uint16_little_endian( ...->hot_key,     file_header->hot_key );      // :275-277
   ```
3. **不校验** `show_window` 是否属于 0–11 或 0xCC，**不校验** `hot_key` 字节范围，**不设置**任何“值异常/未识别”标志，也**不归一化**（例如把非 1/3/7 视作 `SW_SHOWNORMAL` 的 `[MS-SHLLINK]` 规则）。

内部结构 `liblnk_file_header.h:74-80` 保存为 `uint32_t show_window; uint16_t hot_key;`，即完整 32/16 位宽度。保留字节 `unknown1/2/3` 只在调试输出时按原始字节打印（`:397-403`），不进入内部结构，也没有公开 getter。

关键含义：**“已知值 / 未指定 / 未识别”在解析层没有分叉**。只要 76 字节头合法，三个类别都以同一形式（原始整数）存在；没有 presence 位、没有 sentinel、没有校验错误。

### 2.3 公开结果：原始值直通，返回码不含“不可用”

- `liblnk_file_get_data_flags`：`liblnk/liblnk_file.c:2363`，`*data_flags = …->data_flags;`（`:2421`），恒返回 1。
- `liblnk_file_get_file_size`：`:2834`，`:2892`，恒返回 1。
- `liblnk_file_get_icon_index`：`:2915`，`:2973`，恒返回 1（`uint32_t`，符号性由调用方决定；`lnkinfo` 转成 `int32_t` 打印，Python 绑定按无符号打印）。
- `liblnk_file_get_show_window_value`：`:2996-3072`，`:3054`，恒返回 1。
- `liblnk_file_get_hot_key_value`：`:3077-3153`，`:3135`，恒返回 1。
- `liblnk_file_get_file_attribute_flags`：`:3159`，`:3217`，恒返回 1。

对比：位置信息派生 getter（`get_drive_type` `:3241`、`get_drive_serial_number` `:3328` 等）采用“`1` 成功 / `0` 不可用 / `-1` 错误”。**启动偏好类 getter 没有 `0` 分支**，因此调用方无法从 API 层区分“值为 0”和“字段不存在/不可用”。

此外，`File size`、属性标志、三个时间戳的注释写着“only set if the link refers to a file”（`:2831`、`:3156`、`:2585` 等），但实现是**无条件返回头部原始值**，并不检查 `HAS_LOCATION_INFORMATION`。`link_refers_to_file` 只是判断 `HAS_LOCATION_INFORMATION` 位（`:2511-2582`），与这些 getter 的实际返回无耦合。

### 2.4 展示层

#### 文本（`lnkinfo`）

- “Windows Shortcut information:” 段只打印**解码后的数据标志**，不打印原始 `data_flags`：`lnktools/info_handle.c:3138-3152` 调用 `info_handle_data_flags_fprint`（`:780`）。
- “Link information:” 段（`:877` 起，标题在 `:902`）依次打印头部时间、`File size`、`Icon index`、`Show Window value`、`Hot Key value`、`File attribute flags` 及其文字解码，然后才是位置信息/路径。启动偏好因此被放在“Link information”标题下，与目标路径元数据混排。
- 具体格式串：
  ```c
  "\tShow Window value\t\t: 0x%08" PRIx32 "\n"   // :1051
  "\tHot Key value\t\t\t: %" PRIu16 "\n"          // :1070
  "\tFile attribute flags\t\t: 0x%08" PRIx32 "\n" // :1089
  ```
  即窗口状态是完整 32 位十六进制，热键是完整 16 位十进制；**没有** `SW_*` 名称、**没有**热键低/高字节拆分、**没有**修饰键名称。
- 数据标志文字解码只覆盖 9 个位（`:812-870`），且 `HasLinkInfo` 处留有 `/* TODO */`（`:818`）；未输出的包括 `IsUnicode`、`ForceNoLinkInfo`、`RunInSeparateProcess`、`RunAsUser`、`NoPidlAlias`、`RunWithShimLayer`、`HasTargetMetadata`，以及 `0x00000800`、`0x00010000` 和所有 ≥ `0x00100000` 的位。
- 文件属性解码（`:46-142`）覆盖公开枚举中的大部分位，但**缺 `0x00000008` 与 `0x00008000`**（原始值仍会打印）。

#### 调试（`-v`，仅 `--enable-debug-output` 编译存在）

`liblnk/liblnk_file_header.c:387-403` 以原始十六进制打印：

```
show window : 0x%08x
hot key     : 0x%04x
unknown: (10 字节原始数据)
```

数据标志与属性标志由 `liblnk_debug.c:42-174`、`:178-258` 解码。高位标签存在与文档错位的问题，见第 3.4 节。

#### Python（`pylnk`）

- `show_window_value` / `hot_key_value` 属性与 `get_show_window_value()` / `get_hot_key_value()` 直接返回 `int`（`pylnk/pylnk_file.c:375-385`、`:2081-2128`、`:2133-2184`）；窗口用 `PyLong_FromUnsignedLong`（`:2124`），热键用 `PyLong_FromLong`（`:2177`，16 位无符号范围内无符号问题）。
- `data_flags` / `file_attribute_flags` 也是整数（`:1571`、`:1614`、`:2189`、`:2232`）。
- `pylnk.data_flags` / `pylnk.file_attribute_flags` 两个常量类只镜像 C 公开枚举（`pylnk/pylnk_data_flags.c:394` 为止；`pylnk/pylnk_file_attribute_flags.c`），**不含** `0x00100000` 及以上高位，也没有 `ShowWindow`/`HotKey` 相关常量类。
- 因此 Python 层对启动偏好同样“只有原始整数、没有符号含义”。

#### 手页

- `manuals/liblnk.3:279-299` 只列出 getter 原型，未描述取值语义。
- `manuals/lnkinfo.1:47-130` 的示例输出中**没有** `Show Window value` / `Hot Key value` 两行，说明示例文本本身不是展示格式的完整契约。

---

## 3. “已知含义 / 未指定 / 未识别”在三层的表达

### 3.1 `ShowWindow`（4 字节，字段本身总存在）

| 状态 | 二进制表示 | 解析层 | `pylnk` | 文本 | 调试 |
|---|---|---|---|---|---|
| 已知：0–11 | 0x00000000–0x0000000B | 原样 `uint32` | 原样 int | `0x%08x` | `show window : 0x%08x` |
| 已知但未文档化：0xCC (`SW_NORMALNA`) | 0x000000CC | 原样 | 原样 | `0x000000cc` | 原样 |
| 未指定 | **不可表示**（无 presence 位；头部固定存在） | — | — | — | — |
| 未识别：>11 且 ≠0xCC，或高 24 位非零 | 任意 | 原样保留 | 原样 | 原样打印 | 原样 |
| 归一化语义（1/3/7 之外视作 1） | `[MS-SHLLINK]` 规则 | **未实现** | 未实现 | 未实现 | 未实现 |

- “未指定”在格式层不存在：`ShowWindow` 没有“未设置”哨兵。`0` 不是“未设置”，而是有明确含义的 `SW_HIDE`（文档 `:890`）。这与头部时间戳“0 表示未设置”（文档 `:156-161`，工具打印 `Not set (0)`，`info_handle.c:499-505`）形成对比：**时间戳有“未设置”约定，窗口状态没有**。
- 但 `[MS-SHLLINK]` 又给了另一条归一化规则（文档 `:909`）：除 1/3/7 之外都按 `SW_SHOWNORMAL` 处理。于是原始值 `0` 存在两种互相冲突的可读解释：文档表说 `SW_HIDE`，规范归一化说 `SW_SHOWNORMAL`。库和展示层都**没有**表态，只给原始值。
- 高 24 位：字段声明为 `uint32_t` 且无掩码，因此 `0x00010001` 会被完整保留并打印（实测见 8.1），但文档只定义了低位取值。文本读者若把高 24 位非零的任意数当作合法窗口状态会误读。

### 3.2 `Hot Key`（2 字节，字段本身总存在）

文档语义（文档 `:911-962`）：低字节为虚拟键码（数字 `0x30–0x39`、字母 `0x41–0x5A`、功能键 `0x70–0x87`、`0x90/0x91`），高字节为修饰键位（`0x01` Shift、`0x02` Ctrl、`0x04` Alt）。

| 状态 | 二进制表示 | 解析层 | `pylnk` | 文本 | 调试 |
|---|---|---|---|---|---|
| 已知：合法键码 + 合法修饰位 | 如 `0x0241`（Ctrl+A） | 原样 `uint16` | 原样 int | `833`（十进制） | `0x0241` |
| 未指定：0x0000 | `0x0000` | 原样 | 0 | `0` | `0x0000` |
| 未识别：低字节落在文档区间外，或高字节含 `0x08`–`0x80` 位 | 任意 | 原样 | 原样 | 原样十进制 | 原样十六进制 |

- 文档**没有**说明 `0x0000` 的语义（“没有热键”是约定俗成，本身也未写入文档）；也没有独立的“热键存在”标志。因此 **“没有热键”与“热键键码为 0”在全部三层都无法区分**——这是典型的“未指定状态被折叠进已知值”。
- 文本层只给十进制整数（如 `577`），低/高字节结构、修饰键含义全部丢失在“可读性”上；但数值本身无损，可反推 `0x0241`（低字节 `0x41`=A，高字节 `0x02`=Ctrl）。
- 未识别取值（如低字节 `0x01`、`0x10`）在文档中无定义；库不告警，文本只给数。

### 3.3 数据标志中的启动/解析行为位

| 位 | 文档含义 | 库是否据其行动 | 文本是否显示 | 调试是否显示 |
|---|---|---|---|---|
| `0x00000100` ForceNoLinkInfo | 忽略位置信息 | **否**（仍解析并展示，见 C6） | 否 | 是（“Ignore the location information”） |
| `0x00000400` RunInSeparateProcess | 16 位目标在独立 VM 运行 | 否 | 否 | 是 |
| `0x00002000` RunAsUser | 以不同用户运行 | 否 | 否 | 是 |
| `0x00020000` RunWithShimLayer | 带 shim 层运行 | 否 | 否 | 是（“Contains shim layer properties block”） |
| `0x00008000` NoPidlAlias | 路径解析别名行为 | 否 | 否 | 是（仅打印 `(NoPidlAlias)`） |
| `0x00040000` ForceNoLinkTrack | 不含分布式跟踪块 | 否（解析器只做调试提示） | 是（“Contains no distributed link tracking data block”，但不与块实际存在性核对） | 是 |
| `0x00000800` | 文档：保留 | 否 | 否 | 是（`(reserved)`） |
| `0x00010000` | 文档：保留 | 否 | 否 | **否**（无标签） |
| `0x00100000`–`0x02000000` | 文档给出名称 | 否 | 否 | 是，但**标签错位**（见 3.4） |
| `0x04000000` | 文档：KeepLocalIDListForUNCTarget | 否 | 否 | **否**（无分支） |

结论：**与“怎么启动”最相关的四个位，文本层一个都不显示；公开枚举 `include/liblnk/definitions.h.in:55-77` 也不定义高位，`pylnk` 常量类同样没有。** 想从文本判断“是否要求以其他用户运行/独立进程/shim/忽略位置信息”，只能取原始 `data_flags` 整数并对照文档表。

### 3.4 调试标签 vs 当前文档：可追溯的错位

当前格式文档的数据标志表（`documentation/Windows Shortcut File (LNK) format.asciidoc:205-211`）与调试代码（`liblnk/liblnk_debug.c:144-173`）对照：

| 位 | 文档名称 | 调试输出名称 |
|---|---|---|
| 0x00100000 | DisableLinkPathTracking | DisableLinkPathTracking ✔ |
| 0x00200000 | DisableKnownFolderTracking | DisableKnownFolderTracking ✔ |
| 0x00400000 | **DisableKnownFolderAlias** | **AllowLinkToLink** ✘ |
| 0x00800000 | **AllowLinkToLink** | **UnaliasOnSave** ✘ |
| 0x01000000 | **UnaliasOnSave** | **PreferEnvironmentPath** ✘ |
| 0x02000000 | **PreferEnvironmentPath** | **KeepLocalIDListForUNCTarget** ✘ |
| 0x04000000 | **KeepLocalIDListForUNCTarget** | （无输出）✘ |

自 `0x00400000` 起，调试标签整体“下移一格”。实测（8.5）确认：置 `0x00400000` 时调试打印 `AllowLinkToLink`。**因此解释边界是：高位数据标志只能以 `liblnk_file_get_data_flags()` 的整数 + 文档表为依据；调试文本在这些位上不可作为独立证据。** 这一点直接影响对“启动/跟踪行为”的表述。

---

## 4. 原始值与可读解释之间是否存在信息损失

按“二进制 → 内部结构 → 公开结果 → 展示”逐跳判定：

| 跳转 | ShowWindow | Hot Key | Data flags | File attr flags |
|---|---|---|---|---|
| 二进制 → 内部结构 | 无损（32 位） | 无损（16 位） | 无损（32 位） | 无损（32 位） |
| 内部结构 → C getter | 无损，无解释，恒返回 1 | 同左 | 无损 | 无损 |
| → `pylnk` | 无损（int） | 无损（int） | 无损（int） | 无损（int） |
| → 文本 | **数值无损**，但**零解释**（无 `SW_*`、无归一化） | **数值无损**，但**结构丢失**（不拆字节、不显示修饰键） | **有损**：原始值不打印，只打印 9 个位的文字；其余位在文本中不可观察 | 数值无损（原始十六进制），解码是子集（缺 0x8、0x8000），但可回读原始值 |
| → 调试 | 数值无损 | 数值无损 | 数值无损，但高位**标签与文档错位** | 数值无损 |

要点：

1. **库层对启动偏好没有信息损失**，也没有任何“可读解释”。所谓“可读解释”在库层完全不存在——这是设计选择，不是缺陷。
2. **文本层唯一的严重损失在 `data_flags`**：因为它不打印原始值，被省略的位（含 `RunAsUser` 等）在文本中彻底静默。对 `show_window`/`hot_key`/`file_attribute_flags`，原始数值都完整可见，损失只发生在“人把数值读成含义”这一步。
3. **解释层的信息损失来自文档缺口而非代码**：`hot_key = 0` 的含义、`show_window = 0` 在归一化规则下的含义、高位保留位的名称，都没有一个“唯一权威、与代码一致”的来源。
4. **路径类字符串另有一套转义**：文本层对路径类字符串（Local path、Relative path、Working directory、Command line arguments 等）调用 `path_string_copy_from_file_entry_path`（`lnktools/info_handle.c:708-775`、`lnktools/path_string.c:37-296`）做转义，反斜杠被写成 `\\`、控制字符写成 `\x##`。因此文本中的路径**不是**原始字节的逐字呈现；若要精确比对，应使用库接口的字符串 getter。这一点与窗口/热键的“原始数值直通”不同。
5. **“值存在”不等于“值有效”**：解析不校验取值范围，也不因异常值置 corrupt 标志；异常值照样出现在输出中。文本中“出现了某值”不能反推“该值合法”。

---

## 5. 与目标身份、启动上下文的关联：能支持什么、不能支持什么

### 5.1 文件内字段的角色划分

| 类别 | 字段 | 说明 |
|---|---|---|
| 启动意图（外观/触发） | `ShowWindow`、`Hot Key`、`RunAsUser`、`RunInSeparateProcess`、`RunWithShimLayer`、console properties/codepage、shim layer | 创建者写入的“希望怎样启动/呈现” |
| 启动配方（参数） | `Relative Path`、`Working Directory`、`Command Line Arguments`、`Environment Variables Location`、`Icon Location` | 描述“怎样启动”，可被 shell 用于解析与兜底 |
| 目标身份 | link target identifier（shell item 列表）、location information（local/network path、volume type/serial/label）、distributed link tracker（machine identifier + droid GUID） | 描述“指向什么” |

关键事实：**这三类字段彼此独立、没有交叉一致性校验**。库不会检查“热键是否与目标同名”“`ShowWindow` 是否与 console 块兼容”“`RunAsUser` 是否与 tracker 的机器/用户一致”。因此文件内部不存在能把“意图”升级为“事实”的自证据。

### 5.2 格式所表达的意图（可直接陈述）

- “该快捷方式在创建/保存时，被要求以某种初始窗口状态呈现目标主窗口”（`ShowWindow`）。
- “该快捷方式被关联了一个键盘加速键”（`Hot Key`）。
- “创建者声明：忽略位置信息”（`ForceNoLinkInfo`）/“以其他用户运行”（`RunAsUser`）/“独立进程”（`RunInSeparateProcess`）/“带 shim 运行”（`RunWithShimLayer`）。
- “创建者声明了一组启动参数与工作目录”（`Relative Path` / `Working Directory` / `Command Line Arguments` / `Environment Variables Location`）。

这些是**格式语义层**的陈述，来源是文件字节；它们描述的是“写入时的意图”。

### 5.3 仍需外部证据证实的执行事实

| 想得到的结论 | 为什么文件本身不够 | 需要的旁证类型 |
|---|---|---|
| 目标确实被执行 | LNK 只是链接定义；存在不等于被点击/解析 | `.lnk` 与目标文件的 `$MFT`/`$UsnJrnl` 时间、Prefetch、Amcache、SRUM、UserAssist、BAM/DAM、Jump Lists、EDR/进程创建日志（如 Sysmon 1、4688） |
| `ShowWindow` 生效（如“窗口被隐藏”） | `[MS-SHLLINK]` 归一化规则、shell 启动路径、目标程序自身 `ShowWindow` 调用均可覆盖；且 0 值本身有冲突解释 | 受控环境复现 + 目标进程 `STARTUPINFO.wShowWindow`/实际窗口状态观测 |
| 热键被注册/被按下 | 字段只表示关联；只有 `.lnk` 位于桌面/开始菜单等由 shell 注册时才可能生效 | shell 注册状态、键击审计/EDR、UserAssist 计时 |
| 以其他用户/提权运行 | `RunAsUser` 只是请求位；实际令牌取决于调用方与系统策略 | 4624/4672/4688、EDR 进程令牌、UAC 日志 |
| 以独立进程/带 shim 运行 | 位只是请求；实际由 loader/兼容性引擎决定 | Shim 数据库、AppCompat/事件日志、进程树 |
| 启动参数即实际参数 | 参数字符串是文件内的声明，可能被 shell 追加/替换，也可能是攻击者写入 | 进程命令行审计、EDR、Prefetch 参数痕迹 |
| 快捷方式与某次执行属于同一对象 | tracker GUID 可绑定到 NTFS 对象，但不绑定进程；快捷方式可被复制/伪造 | 卷/文件对象 ID 比对 + 执行侧时间线 |

### 5.4 展示顺序带来的额外风险

`lnkinfo` 先打印“Link information”（含 `Show Window value`、`Hot Key value`），**之后**才打印“Link target identifier”和额外数据块（`lnktools/info_handle.c:902`、`:2261`、`:3296-3303`）。当目标标识打印失败（例如空的目标 ID 列表）时，工具以退出码 1 中止，但**已经输出的启动偏好仍然留在 stdout**，而目标身份与 tracker 块不再出现（实测 8.6）。此时文本呈现的是“有意图、无身份”的半截证据，容易被误读为完整结论。分析时应显式记录退出码与 stderr，并优先从库接口取原始值，而不是依赖单次文本输出的完整性。

---

## 6. 逐项解释边界（展示层未处理的取值）

以下给出“文本层没有处理/无法表达”的取值，以及可追溯到源码或文档的解释边界。

### 6.1 `Show Window value`

- 文本只给 `0x%08x`（`info_handle.c:1051`）。可追溯边界：
  1. 若值 ∈ {1,3,7}：`[MS-SHLLINK]` 与文档一致，可直接表述为“请求正常/最大化/最小化但不激活”。
  2. 若值 = 0：文档表称 `SW_HIDE`（文档 `:890`），但 `[MS-SHLLINK]` 归一化规则（文档 `:909`）会把它当 `SW_SHOWNORMAL`。**不能单凭 0 断言“隐藏窗口”**；需说明两种解释并标注依赖的实现/规范。
  3. 若值 ∈ {2,4,5,6,8,9,10,11}：文档有名称，但同样受归一化规则影响；实际效果需目标程序与 OS 版本验证。
  4. 若值 = 0xCC：文档标注“未文档化（据 wine 项目）”（文档 `:905`）；只能报“未文档化取值 0xCC”。
  5. 其余值、或高 24 位非零：**未识别**；只能报原始 32 位值，不得映射为任何 `SW_*` 名称。
- 另需注明：库既不归一化也不校验（`:271-273`），因此“输出中出现 0x00000003”只证明“文件这样写”，不证明“窗口曾最大化”。

### 6.2 `Hot Key value`

- 文本只给十进制 `%u`（`info_handle.c:1070`）。可追溯边界：
  1. 必须自行拆 `low = v & 0xFF`、`mod = v >> 8`，再对照文档低字节表（文档 `:915-951`）与高字节位表（文档 `:953-962`）。
  2. `0x0000`：**未指定含义**；库、`pylnk`、文本、调试均无区别表示。只能表述为“原始值 0（通常视为未设置热键，但格式文档未规定）”。
  3. 低字节落在文档区间外（如 `0x01`、`0x10`）、或高字节含 `0x08`/`0x10`/`0x20`/`0x40`/`0x80`：**未识别**；只能报原始 16 位值与拆分后的字节，不得猜测键名。
  4. 高字节同时含多个修饰位（如 `0x03`）在文档中是按位组合，不是未识别；但若出现文档未列位则归为未识别。
- 由于没有 presence 位，“无热键”和“热键为 0”无法区分，这一点应在任何结论中显式声明为边界。

### 6.3 数据标志（`data_flags`）

- 文本**不打印原始值**，只打印 9 个已知位的文字（`info_handle.c:812-870`）。可追溯边界：
  1. 需要“是否以其他用户/独立进程/shim 运行、是否忽略位置信息、是否 Unicode、是否含 Darwin/元数据块”时，**必须**通过 `liblnk_file_get_data_flags()` 取整数（`liblnk_file.c:2363/2421`）并对照文档 `:182-211`；文本缺失不代表位为 0。
  2. 高位（≥ `0x00100000`）名称**不要采信调试标签**（3.4 的错位）；以文档表 + 原始位为准，并在报告中注明文档本身对这些高位多标为 Unknown。
  3. `0x00000800`、`0x00010000` 在任何文本层都不可见，只能从原始值判断；其中 `0x00010000` 连调试也无标签。
  4. 公共枚举 `include/liblnk/definitions.h.in:55-77` 未定义高位；`pylnk.data_flags` 常量类同样缺失（`pylnk_data_flags.c:394` 结束于 `HAS_METADATA_PROPERTY_STORE_DATA_BLOCK`）。因此高位只能作为裸整数处理。
- 一致性提示（与“意图 vs 行为”直接相关）：`ForceNoLinkInfo` 未被解析器执行（C6）；即便位为 1，文本仍会显示从位置信息解出的路径。`ForceNoLinkTrack` 与 tracker 块共存时，调试信息的措辞与其判定条件**不一致**：代码在 `NO_DISTRIBUTED_LINK_TRACKING_DATA_BLOCK` **置位**（`!= 0`）时打印“data block found but data flag was not set”（`liblnk/liblnk_file.c:1877`）。即“块存在”这半句属实，但“flag was not set”恰与所检查的条件相反，容易被读成“标志未置位”（实测 8.7）。这类调试文本不可单独作为“标志与块是否一致”的判据。

### 6.4 文件属性标志

- 文本同时打印原始十六进制与部分解码（`:1089-1093`）。边界：
  1. `0x00000008`（文档称“卷标”/保留，文档 `:861-862`）与 `0x00008000`（文档称 Win95 FAT 上见过，文档 `:878`）**没有解码文字**；必须回读原始值。
  2. `0x00010000` 被解码为 `FILE_ATTRIBUTE_VIRTUAL`（`:140`），但文档注明“目前保留、LNK 格式未使用”（文档 `:879`）；不应据此推断目标“是虚拟文件”。
  3. 位组合的语义（如 `NORMAL` 要求其他位不置位，文档 `:867-869`）未被校验；`0xFFFFFFFF` 会打印出全部 15 条属性（实测 8.8），这不代表文件真的同时具备这些属性。

### 6.5 额外数据块中的启动外观

- console properties（`0xA0000002`）：结构体仅定义了 signature，其余 `/* TODO */`（`liblnk/lnk_data_blocks.h:55-66`）；解析器 default 分支只给调试提示“unsupported extra data block type”（`liblnk/liblnk_file.c:2110-2118`），文本只打印签名（`info_handle.c:2393-2397`）。文档 `:565-607` 定义的屏幕缓冲尺寸、窗口尺寸、字体、全屏、插入模式、自动定位等**全部不可获得**。
- console codepage（`0xA0000004`）：同样只打印签名（`info_handle.c:2405-2409`），代码页值不可获得。
- shim layer properties（`0xA0000008`）：只打印签名（`info_handle.c:2429-2433`），第二个解码 switch 没有该分支（`:2460-2713`），shim 名称不可获得。
- 解释边界：**不能**从 liblnk 输出推断“控制台全屏运行”“窗口尺寸”“shim 名称/兼容性修复”。若任务需要这些，必须直接解析对应块（结构见文档 `:565-607`、`:676-697`、`:763-780`）。

### 6.6 头部保留字节、类标识与头大小

- `unknown1/2/3`（偏移 66–75）只在调试输出中按原始字节打印（`liblnk_file_header.c:397-403`），无 getter；非零保留字节不影响打开（实测 8.9）。边界：这些字节不是“启动偏好”，只能作为文件构造/写入痕迹的辅助证据。
- 类标识与头大小只被校验（`:199-228`），不作为公开结果暴露；无法通过库接口取回原始 GUID。

---

## 7. 建议的取证表述模板（意图 vs 事实）

对任一 LNK 文件，建议按下列分层表述，避免把展示层文本直接当结论：

1. **原始层（可复现）**：`data_flags=0x…`、`show_window=0x…`、`hot_key=0x…`、`file_attribute_flags=0x…`（来自 `liblnk_file_get_*`，并注明库版本 `20261105` 与构建是否启用调试）。
2. **格式意图层（有文档依据）**：按第 3、6 节把原始值映射为“请求的窗口状态/关联热键/声明的运行方式”；对 0、0xCC、高位、未文档化取值显式标注“未指定/未文档化/未识别”。
3. **目标身份层（独立字段）**：shell item 列表、local/network path、volume type/serial/label、tracker machine identifier 与 droid GUID；注明这些是“写入时快照”，可被复制/伪造。
4. **执行事实层（需外部证据）**：仅在具备第 5.3 节所列旁证时陈述“执行过/以何身份执行/窗口实际状态/热键被使用”。

---

## 8. 复现实验与观察

构建：`./synclibs.sh --use-head && ./autogen.sh && configure --disable-nls --disable-shared`（调试版加 `--enable-debug-output`，Python 版加 `--enable-python`）。说明：在仓库外（`/tmp`）的 out-of-tree 构建中，`make` 在 `po/` 子目录因 `config.status` 路径问题报错退出，但此前 `liblnk/`、`lnktools/`、`pylnk/` 已完成编译，`lnkinfo` 与 `pylnk.cpython-312-*.so` 均可用；这是构建目录布局问题，不影响本报告的解析行为结论。

下表“调试”列的数值来自 `--enable-debug-output` 构建版本配合 `-v`；默认构建即使加 `-v` 也**不会**输出这些头部字段（`HAVE_DEBUG_OUTPUT` 未定义时整段调试代码不编译）。样本均为 76 字节头（GUID `{00021401-0000-0000-c000-000000000046}`）加速度数据块。

### 8.1 已知值直通（无解释）

| 样本 `show_window` | 文本 | 调试 | `pylnk.show_window_value` |
|---|---|---|---|
| 0 | `0x00000000` | `0x00000000` | 0 |
| 1 | `0x00000001` | `0x00000001` | 1 |
| 3 | `0x00000003` | `0x00000003` | 3 |
| 0xCC | `0x000000cc` | `0x000000cc` | 204 |
| 0x00010001 | `0x00010001` | `0x00010001` | 65537 |
| 0xFFFFFFFF | `0xffffffff` | `0xffffffff` | 4294967295 |

文本中始终没有 `SW_*` 名称，异常值不触发 corrupt。

### 8.2 热键：数值无损、结构不展示（`hotlow0x01` 文件内为 `0x0101`）

| `hot_key` | 文本 | 调试 | `pylnk.hot_key_value` | 可读结构（文档反推） |
|---|---|---|---|---|
| 0x0000 | `0` | `0x0000` | 0 | 无文档定义（通常视为无热键） |
| 0x0241 | `577` | `0x0241` | 577 | Ctrl+A |
| 0x0141 | `321` | `0x0141` | 321 | Shift+A |
| 0x0474 | `1140` | `0x0474` | 1140 | Alt+F5 |
| 0x0101 | `257` | `0x0101` | 257 | 低字节 0x01 未文档化 |
| 0x0007 | `7` | `0x0007` | 7 | 高字节 0x00、低字节 0x07 未文档化 |
| 0x1000 | `4096` | `0x1000` | 4096 | 高字节 0x10 未文档化 |
| 0xFFFF | `65535` | `0xffff` | 65535 | 未识别 |

### 8.3 文本层对启动相关数据标志“静默”

三个样本仅 `data_flags` 不同（`0x00000000` / `0x00002000` RunAsUser / `0x00020000` RunWithShimLayer）。`lnkinfo` 的 stdout（去掉版本行）**逐字节相同**；`pylnk.data_flags` 分别为 `0x0` / `0x2000` / `0x20000`。同法验证 `0x00000400`（RunInSeparateProcess）、`0x00000100`（ForceNoLinkInfo）、`0xFF000000` 也都与基线文本相同。

### 8.4 ForceNoLinkInfo 未被执行

样本同时置 `HasLinkInfo`（0x2）与 `ForceNoLinkInfo`（0x100），并携带完整位置信息。`lnkinfo` 仍打印：

```
Drive type        : Fixed (3)
Drive serial number : 0xc868f004
Volume label      : System
Local path        : C:\Windows\System32\calc.exe
```

即“忽略位置信息”的声明未生效。代码依据：`liblnk/liblnk_file.c:1261` 只检查 `HAS_LOCATION_INFORMATION`。

### 8.5 调试高位标签错位

对 `data_flags = 1<<20 … 1<<26` 逐位实测：`0x00100000`→DisableLinkPathTracking、`0x00200000`→DisableKnownFolderTracking、`0x00400000`→**AllowLinkToLink**、`0x00800000`→**UnaliasOnSave**、`0x01000000`→**PreferEnvironmentPath**、`0x02000000`→**KeepLocalIDListForUNCTarget**、`0x04000000`→**无输出**。与格式文档数据标志表（文档 `:205-211`）逐行比较即为 3.4 的错位。

### 8.6 打印失败导致“有意图、无身份”的半截文本

样本置 `HasTargetIDList` 且目标列表长度为 0，另附 tracker 块。`lnkinfo` stdout 在打印完 `Show Window value` / `Hot Key value` / 属性标志后停止；stderr 报 `invalid link target identifier data size value out of bounds`，退出码 1；tracker 数据块未打印。库接口本身仍能打开文件（`pylnk` 打开成功、`link_target_identifier_data` 为 `None`）。

### 8.7 tracker 调试提示与判定条件不一致

样本置 `ForceNoLinkTrack`（0x40000）并携带 `0xA0000003` tracker 块。调试输出：

```
Reading distributed link tracker properties data block:
… distributed link tracker properties data block found but data flag was not set
```

但该标志恰好**已置位**；代码条件为 `!= 0`（`liblnk/liblnk_file.c:1877`），可输出却写“data flag was not set”，措辞与所检查的条件相反。环境变量块的同类提示使用 `== 0`（`:1842`），措辞与条件一致。两者对读时必须区分“块是否存在”与“哪一位被置位”。

### 8.8 属性标志解码缺口

| `file_attribute_flags` | 文本解码 |
|---|---|
| 0x00000008 | （无行） |
| 0x00008000 | （无行） |
| 0x00010000 | `Is virtual (FILE_ATTRIBUTE_VIRTUAL)` |
| 0xFFFFFFFF | 15 条属性全部列出（含互斥的 NORMAL 与其他位） |

### 8.9 保留字节

`unknown1..3` 置为 `11 22 33 44 55 66 77 88 99 AA`，文件正常打开；仅 `-v` 调试输出该 10 字节原始数据；文本层无任何相关行。

### 8.10 空字符串与缺失字符串

- 字符串长度字段为 0（存在标志已置位）：`lnkinfo` 打印到该字段时报 `invalid data string - missing data` 并中止后续打印；`pylnk` 对应属性抛 `OSError`。
- 字符串长度字段为 1 且内容为一个 NUL：文本打印空值，`pylnk` 返回空字符串。
- 说明“字段存在但内容为空”与“字段不存在”在展示层表现不同，但启动偏好字段（`show_window`/`hot_key`）没有这种区分，因为它们不存在 presence 语义。

---

## 9. 关键代码索引

| 主题 | 位置 |
|---|---|
| 76 字节头布局（二进制） | `liblnk/lnk_file_header.h:36-104` |
| 头部解析（含 show/hot 拷贝） | `liblnk/liblnk_file_header.c:171-277`（函数止于 `:408`，`HAVE_DEBUG_OUTPUT` 块在 `:279-404`） |
| 头部调试输出（原始值 + 保留字节） | `liblnk/liblnk_file_header.c:279-403` |
| 内部头结构（uint32/uint16） | `liblnk/liblnk_file_header.h:37-81` |
| 打开流程与头部读取 | `liblnk/liblnk_file.c:1160-1218` |
| `HasLinkInfo` 门控（未执行 ForceNoLinkInfo） | `liblnk/liblnk_file.c:1261-1302` |
| 额外数据块解析 switch / default | `liblnk/liblnk_file.c:1833-2120` |
| tracker 调试提示（反向条件） | `liblnk/liblnk_file.c:1870-1884` |
| env 块调试提示（正确条件） | `liblnk/liblnk_file.c:1836-1849` |
| data flags getter | `liblnk/liblnk_file.c:2363-2439` |
| file size / icon index getter | `liblnk/liblnk_file.c:2834-2991` |
| show window getter | `liblnk/liblnk_file.c:2996-3072` |
| hot key getter | `liblnk/liblnk_file.c:3077-3153` |
| attribute flags getter | `liblnk/liblnk_file.c:3159-3235` |
| `link_refers_to_file` | `liblnk/liblnk_file.c:2511-2582` |
| drive type/serial（1/0/-1 语义） | `liblnk/liblnk_file.c:3241-3409` |
| 公开数据标志/属性枚举 | `include/liblnk/definitions.h.in:55-100` |
| 数据标志调试解码（高位错位） | `liblnk/liblnk_debug.c:42-174` |
| 属性标志调试解码 | `liblnk/liblnk_debug.c:176-258` |
| console 结构体 TODO | `liblnk/lnk_data_blocks.h:55-66` |
| 文本：数据标志打印 | `lnktools/info_handle.c:780-872` |
| 文本：Link information 段与 show/hot/attr | `lnktools/info_handle.c:877-1510`（show/hot/attr 在 `:1035-1093`） |
| 文本：属性标志解码 | `lnktools/info_handle.c:46-142` |
| 文本：额外数据块打印 | `lnktools/info_handle.c:2344-2713` |
| 文本：打印顺序（身份在偏好之后） | `lnktools/info_handle.c:3138-3152`、`:3296-3303` |
| Python：show/hot 属性与 getter | `pylnk/pylnk_file.c:375-385`、`:2081-2128`、`:2133-2184` |
| Python：data/attr 常量类（无高位） | `pylnk/pylnk_data_flags.c:140-399`、`pylnk/pylnk_file_attribute_flags.c` |
| 测试：头部仅断言 file_size | `tests/lnk_test_file_header.c:329-332` |
| 测试：启动偏好 getter 仅测错误路径 | `tests/lnk_test_file.c:2022-2239` |
| 手页：无取值语义 | `manuals/liblnk.3:279-299`、`manuals/lnkinfo.1:47-130` |
| 格式文档：头/数据标志/属性/窗口/热键 | `documentation/Windows Shortcut File (LNK) format.asciidoc:150-211`、`:851-962` |
| 格式文档：console/shim/tracker 块 | 同上 `:565-607`、`:641-674`、`:676-697`、`:763-780` |
