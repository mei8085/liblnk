# liblnk 对 Darwin 附加信息的读取、字符表示与公开输出分析

> 分析对象：当前仓库（分支 `task/451`，提交 `e3d18f1`）的 liblnk 源码。
> 结论范围限定于 **LNK 静态文件内** 的 Darwin properties 数据块（MS-SHLLINK 中的
> DarwinDataBlock，块签名 `0xA0000006`）。本文所有"库的行为"均来自源码与按源码逻辑
> 复刻的独立模拟，不涉及对真实 Windows 安装数据库（MSI）的任何断言。

---

## 0. 背景与术语：Darwin 描述是什么，不是什么

Windows 安装器（MSI）在为"通告的（advertised）"快捷方式写入 LNK 时，会放入一个
Darwin properties 数据块，其字符串字段通常承载一个 **Darwin 应用标识符（AppID）**，
典型形态为产品/组件描述符，例如 `MSI` 风格的组件键或形如
`{ProductCode}` 相关的描述串。这个字符串是一条**身份线索**：它"指向"某个产品或组件。

但需要严格区分两件事：

- **保存了一条描述/标识符**（LNK 文件里有这段字节）；
- **该标识符对应的产品/组件确实在本机安装过、组件被落盘、或其目标被执行过**。

liblnk 是一个**纯文件解析库**。它只做第一件事——把块里的字节读出来并按编码转成字符串；
它完全不接触第二件事所需的任何系统状态。下文用代码逐条证明这条边界。

---

## 1. 数据块在磁盘上的结构与库的读取入口

### 1.1 磁盘布局（库内定义）

`liblnk/lnk_data_blocks.h:34-53` 定义了所有"字符串型"块共用的 C 结构，Darwin 与
环境变量块（`0xA0000001`）、图标位置块（`0xA0000007`）共用同一布局：

| 偏移 | 大小 | 字段 | 含义 |
|---|---|---|---|
| 0 | 4 | `signature` | Darwin 为 `0xA0000006` |
| 4 | 260 | `string[260]` | ANSI（按代码页）Darwin 应用标识符，NUL 结尾，余量置 0 |
| 264 | 520 | `unicode_string[520]` | UTF-16LE Darwin 应用标识符，NUL 结尾，余量置 0 |

项目自带格式文档 `documentation/Windows Shortcut File (LNK) format.asciidoc:720-736`
给出的总块大小为 **788 字节**（含最前面 4 字节的块长度字段），与上表一致
（4 + 4 + 260 + 520 = 788）。

### 1.2 读取入口与分发

- 块的循环读取在 `liblnk/liblnk_file.c:1676`
  （`liblnk_internal_file_read_extra_data_blocks`）。每个块先由
  `liblnk_data_block_read_file_io_handle`（`liblnk/liblnk_data_block.c:372`）
  读入：前 4 字节是块大小，随后整块载入 `internal_data_block->data`。
- 命中 Darwin 签名后，在 `liblnk/liblnk_file.c:1942-1971` 分发到**通用字符串块解析器**
  `liblnk_strings_data_block_read`（`liblnk/liblnk_strings_data_block.c:39`）。
  注意：**Darwin 没有自己专属的解析器或专属内部对象**，它与环境变量块、图标块走完全相同的代码。
- 解析得到的块被追加进通用数组 `data_blocks_array`
  （`liblnk/liblnk_file.c:2122-2137`）。Darwin 不像环境变量块/分布式链接跟踪块那样
  拥有 `internal_file->xxx_data_block` 专用指针——它只能通过"按索引枚举数据块"被访问。

### 1.3 头部标志位与块实际存在性是两条独立线索

- 链接标志 `HasDarwinID = 0x00001000`
  （`liblnk/liblnk_definitions.h.in:82`，`LIBLNK_DATA_FLAG_HAS_DARWIN_IDENTIFIER`）。
- 库**不会**因为该标志置位就假定块存在，也不会因为块存在就回写标志。两者只在
  **verbose 调试输出**里做一致性提示：
  `liblnk/liblnk_file.c:1949-1954`——块出现但标志未置位时，仅打印
  "darwin application identifier data block found but data flag was not set"，
  解析照常成功。
- 标志的人类可读打印在 `liblnk/liblnk_debug.c:107-111`（字符串里 "properites"
  是上游原有拼写）。

含义：**标志位与块本身可能不一致，库以"实际读到的块"为准**；标志位只能作为旁证，
不能单独证明块内容，更不能证明安装。

---

## 2. 字符串的选择、字符表示与一条真实的回退缺陷

`liblnk_strings_data_block_read` 的核心是"分别扫描两个定长字段，再二选一保留"。
以下行为均已用独立脚本按 C 逻辑逐分支复刻验证（见本文第 6 节）。

### 2.1 ANSI 字段扫描（`liblnk_strings_data_block.c:114-140`）

在 260 字节内逐字节找第一个 `0x00`：

- 找到 NUL → 记录长度 = 下标 + 1（含结尾 NUL），该字段"可用"；
- 260 字节内**没有 NUL**（或边界检查失败）→ 判定为 "unsupported data block strings"，
  该字段长度置 0，**静默放弃**（仅 `HAVE_VERBOSE_OUTPUT` 下打印，普通运行不可见）。

### 2.2 UTF-16 字段扫描（`liblnk_strings_data_block.c:172-200`）

在 520 字节内**按 2 字节步进**，找第一个"两字节均为 0"的 UTF-16 NUL：

- 找到 → 长度 = 偏移 + 2（含 NUL），可用；
- 520 字节内没有 NUL → "unsupported Unicode string"，长度置 0，静默放弃。

### 2.3 二选一的优先级：Unicode 永远优先（`liblnk_strings_data_block.c:239-306`）

```c
if( unicode_string_size > 0 ) { ... 保留 unicode_string_data，is_unicode = 1; }
else if( string_size > 0 )      { ... 回退保留 ANSI，is_unicode = 0; }
```

关键推论（模拟验证）：

1. **只要 UTF-16 字段以 NUL 开头（即"空 Unicode 字符串"），扫描在偏移 0 命中，
   `unicode_string_size = 2 > 0`，Unicode 分支立即胜出。** 此时即使 ANSI 字段有完整内容，
   ANSI 内容也**永远不会被采用**——库最终对外给出的是一个**空字符串**。
   也就是说，"ANSI 有值、Unicode 留空"这类文件，库的实际结果是空串，而不是 ANSI 值。
2. 真正进入 ANSI 回退分支的条件非常苛刻：**UTF-16 字段 520 字节完全没有 NUL**
   （畸形/被填满）且 ANSI 字段恰好正常终止。

### 2.4 ANSI 回退分支里的真实复制缺陷（`liblnk/liblnk_strings_data_block.c:291-294`）

进入 ANSI 回退后，代码本应从 ANSI 字段 `string_data` 拷贝，实际却：

```c
if( memory_copy( data_string->data,
                 unicode_string_data,   // ← 第 293 行：复制源写成了 UTF-16 字段
                 data_string->data_size ) == NULL )
```

- 复制长度用的是 ANSI 扫描出的 `string_size`，源却是 UTF-16 字段的开头。
- 边界安全：长度 ≤ 260，而 UTF-16 字段有 520 字节，**不会越界读**；
- 但语义错误：被标记为 `is_unicode = 0`（单字节/代码页）的数据，内容其实取自
  UTF-16 字段的前若干字节。对 ASCII 文本，UTF-16LE 是 `字符 00 字符 00 ...`，
  按单字节代码页解码会得到夹杂 `\x00`/被截断的乱码。
- 触发面窄：如 2.3 所述，仅当 UTF-16 字段无 NUL（畸形块）才会走到这里；正常文件
  （含"Unicode 留空"的文件）走的是 Unicode 分支，不触发本缺陷。
- 影响对象：该函数被 Darwin、环境变量、图标三类块共用，缺陷并非 Darwin 独有。

### 2.5 字符编码的对外转换（`liblnk/liblnk_data_string.c`）

保留下来的字节存在 `liblnk_data_string_t`（含 `data`、`data_size`、`is_unicode`），
对外通过 libuna 转码：

- `is_unicode=1`：`libuna_utf8_string_copy_from_utf16_stream` /
  `libuna_utf16_string_copy_from_utf16_stream`，小端，**不带**
  `LIBUNA_UTF16_STREAM_ALLOW_UNPAIRED_SURROGATE`
  （`liblnk_data_string.c:747、917`）。
- `is_unicode=0`：`libuna_*_from_byte_stream`，使用文件的 ASCII 代码页。
  默认代码页是 **Windows-1252**（`liblnk/liblnk_io_handle.c:94、173`），
  可用 `liblnk_file_set_ascii_codepage` 在读取前更换
  （`liblnk_file.c:2221`，白名单见 `:2253-2267`）。

**未配对代理项（unpaired surrogate）的边界差异：**

- 调试转储（`liblnk_strings_data_block.c:204-208`）只对**环境变量块和图标块**
  加上 `ALLOW_UNPAIRED_SURROGATE`；**Darwin 不加**。
- 正式 getter 的普通字符串路径同样不带该标志；带该标志的是独立的
  `*_path_string*` 系列（`liblnk_data_string.c:1001、1094、1173、1266`）。
- 因此，当 Darwin 的 UTF-16 字段含未配对代理项时，普通 UTF-8/UTF-16 getter
  会因严格 UTF-16 校验而**返回错误（-1）**，调用方拿不到字符串；这与图标块
  （文档明确允许未配对代理，见格式文档 `:756-758`）的容忍策略不同。

### 2.6 尺寸不足时的硬失败

`liblnk_strings_data_block.c:79-89`：块数据小于 `sizeof(lnk_data_block_strings_t)`
（784 字节，即不含最前块长度字段的载荷部分）即返回
"invalid data block - data size out of bounds"，整个文件读取走 `on_error` 失败。
模拟中 100 字节载荷即触发该硬失败。

---

## 3. 库对外公开输出的完整清单（以及它刻意不提供的东西）

### 3.1 C 公共 API（`include/liblnk.h.in`）

Darwin 块**没有任何 Darwin 专属函数**。调用方必须：

1. `liblnk_file_get_number_of_data_blocks` / `liblnk_file_get_data_block_by_index`
   （`liblnk.h.in:1010-1027`，实现 `liblnk_file.c:7599、7671`）枚举；
2. 用 `liblnk_data_block_get_signature`（`:1041`）识别 `0xA0000006`；
3. 对该块使用通用字符串块接口：
   - `liblnk_strings_data_block_get_utf8_string_size/_get_utf8_string`（`:1074、1084`）
   - `liblnk_strings_data_block_get_utf16_string_size/_get_utf16_string`（`:1095、1105`）
   - 原始字节出口：`liblnk_data_block_get_data_size`（`:1050`）、
     `liblnk_data_block_copy_data`（`:1059`）。

注意路径型接口 `liblnk_strings_data_block_get_utf8_path_string*` /
`..._utf16_path_string*`（`:1117` 起）在实现里**显式拒绝 Darwin 签名**：
`liblnk_strings_data_block.c:702-703、781-782、860-861、939-940` 只允许
环境变量块与图标块，对 Darwin 返回 `ARGUMENT_ERROR_UNSUPPORTED_VALUE`。
即 Darwin 标识符在库语义里**不是"可展开路径"**，没有路径规范化、环境变量展开或
代理容忍处理。

### 3.2 命令行工具 `lnkinfo`（`lnktools/info_handle.c`）

- 签名标签打印为 "(Darwin properties)"（`info_handle.c:2417-2421`）。
- 值的输出走**普通**字符串接口（`:2462-2550`），标签固定为 `String`；
  与环境变量/图标块走 `*_path_string*`（`:2552-2615`）形成对照。
- 当尺寸查询返回 0（空串）时不打印 `String` 行，仅打印空行。
- 因此 `lnkinfo` 对 Darwin 只呈现"一个签名字面量 + 一个字符串字面值"，
  不做任何产品/组件/路径解释。

### 3.3 Python 绑定 `pylnk`

- Darwin 块被包装成通用 `pylnk.strings_data_block` 类型
  （`pylnk/pylnk_data_block.c:216-218`）。
- 暴露 `.string` / `get_string()`（普通 UTF-8 解码，
  `pylnk/pylnk_strings_data_block.c:175-291`）与
  `.path_string` / `get_path_string()`（`:296-418`）。
- 对 Darwin 调用 `get_path_string()` 会因底层 C 接口拒绝该签名而抛 `IOError`；
  `get_string()` 在空串时返回 `None`（`:219-226`），在严格 UTF-16 校验失败时抛 `IOError`。
- 数据标志侧暴露常量 `HAS_DARWIN_IDENTIFIER`（`pylnk/pylnk_data_flags.c:303-310`）。

### 3.4 OSS-Fuzz 目标（`ossfuzz/file_fuzzer.cc:335-356`）

fuzzer 对 Darwin 块同时调用普通与 path 系列 getter；path 系列因签名被拒返回非 1，
fuzzer 随即 `return` 跳过（`file_fuzzer.cc:234-240、272-278`），不视为崩溃。
这从侧面固化了"Darwin 不支持 path 接口"的实际契约。

### 3.5 库刻意不提供的能力（grep 全仓可证）

在 `liblnk/`、`include/`、`pylnk/` 全量检索 `msi / installer / product code /
component code / advertised / resolve`，**没有任何与 Windows 安装器、产品码、组件码、
通告解析相关的代码**。库不查询 MSI 服务、不读注册表、不解析 `{ProductCode}` 形态、
不做标识符到文件路径/组件的解析，也不验证目标是否存在或被运行过。Darwin 值在库内
始终是一个**不透明字符串（opaque string）**，外加一块可原样取回的原始字节。

---

## 4. 问题一：当前结果保留了哪些安装身份线索，还缺哪些关联

### 4.1 静态解析后实际保留下来的身份线索

| 线索 | 来源 | 库的保留/输出形式 |
|---|---|---|
| Darwin 块存在性 | 数据块签名 `0xA0000006` | 块数组中的一个条目；`lnkinfo` 标签 "Darwin properties" |
| 头部 `HasDarwinID` 标志 | `data_flags` 位 `0x1000` | 独立标志位/调试文本；与块存在性仅做 verbose 一致性提示，互不回写 |
| UTF-16LE 应用标识符 | 520 字节字段（优先） | UTF-8/UTF-16 字符串（严格 UTF-16）；空字段→空串/`None` |
| ANSI（代码页）应用标识符 | 260 字节字段（回退） | 仅在 UTF-16 字段无 NUL 时才可能被采用，且受 2.4 复制缺陷影响；默认按 cp1252 解码 |
| 原始块字节 | 整块 | `liblnk_data_block_copy_data` 可原样导出，供外部自行分析 |
| 块/字段的畸形信号 | 扫描失败、尺寸不足 | 多数为静默置空；尺寸不足为硬失败；未配对代理在普通 getter 报错 |

这些线索能证明的，仅限于：**该 LNK 在被写入时，作者放置了一个自称为 Darwin 应用
标识符的字符串（以及一个宣称含 Darwin 块的标志位）**。

### 4.2 从"线索"到"实际组件 / 启动目标"缺失的关联

要把该字符串升级为"某产品/组件已安装、某目标可启动/已执行"，至少需要以下库内
**完全不存在**的关联环节：

1. **标识符 → MSI 产品/组件记录的映射。** Darwin AppID（常为组件键/产品描述符）
   需要 Windows Installer 的产品/组件数据库（注册表 `Products/`、`Components/`、
   `\\Installer\\` 等，或 MSI API `MsiGetProductInfo`、`MsiLocateComponent` 等）才能解析。
   库无任何此类查询。
2. **组件 → 本地文件路径（keypath）的解析。** 组件是否落盘、落在哪里，由组件表的
   KeyPath 决定，属于安装数据库与实时文件系统状态；库不接触。
3. **LNK 启动目标（link target / IDList / 相对路径等）与 Darwin 标识符之间的绑定验证。**
   库会分别解析外壳标识符列表、链接信息、相对路径等，但**不建立**它们与 Darwin 字符串
   之间"指向同一组件"的约束关系；两者只是同一文件里并列的独立字段。
4. **安装/执行的时间与事实证据。** 安装时间、组件存在性、可执行文件是否被运行，
   需要 MSI 状态、MFT/USN、Prefetch、事件日志等外部证据；LNK 内的 Darwin 字符串
   本身不含这些事实，库也不产出。
5. **字符串真实性/可信度校验。** 任何能写文件的人都能放置任意 Darwin 字符串与标志位，
   库不做签名或来源校验，因此该字符串连"作者宣称"之外的证明力都不具备。

**归因边界（问题一结论）：** liblnk 的成功输出只能归因到"**静态字符串被正确读取与
转码**"，不能归因到"**产品存在、组件安装、目标可启动或被执行**"。后者所需的全部
解析与状态关联都在库外。

---

## 5. 问题二：表示不一致或部分可读时，库的实际采用结果与归因边界

### 5.1 各异常/不一致情形的实际采用结果（源码 + 模拟）

| 情形 | 库的实际结果 | 归因含义 |
|---|---|---|
| 两字段一致且正常 | 采用 UTF-16 字段，输出该字符串 | 仅证明文件内有此字符串 |
| UTF-16 为空（首字节即 NUL），ANSI 有值 | **采用 UTF-16 空串**，ANSI 被忽略；普通输出为空/`None` | 不能据"输出为空"断言"无标识符"；ANSI 线索仍在原始字节里，需 `copy_data` 自行分析 |
| UTF-16 字段 520 字节无 NUL，ANSI 正常 | 进 ANSI 回退，但**误从 UTF-16 字段拷贝**（2.4 缺陷），按代码页解码得到乱码/截断 | 输出乱码是**库表示层缺陷**，不能回推为"作者写入了乱码产品名" |
| 两字段都无 NUL（均畸形） | 两字段长度都置 0，得到空 data_string | 块结构在、但无可用字符串；线索降级为"仅有块与原始字节" |
| 块载荷 < 784 字节 | 硬失败，整个 LNK 读取报错 | 这是**解析失败**，不是"无 Darwin 信息"，更不是"未安装" |
| UTF-16 含未配对代理 | 普通 getter 严格校验报错；调试转储对 Darwin 不放行代理 | "取不出字符串"≠"字符串不存在"；原始字节仍可经 `copy_data` 获取 |
| 块存在但 `HasDarwinID` 未置位（或反之） | 以实际块为准继续解析，仅 verbose 提示不一致 | 标志位不可单独作为证据，需以块字节为准 |
| ANSI 含高位字节、非 cp1252 语言 | 仅当 ANSI 回退被采用时按当前代码页解码；代码页不符会产生错误字符 | 解码结果依赖读取方设置的代码页，属表示层不确定性 |

### 5.2 静态文件证据 vs. 只有安装数据库才能证实的事实

**A. 仅凭 LNK 静态文件 + liblnk 输出即可成立的事实：**

- 文件中存在（或不存在）签名为 `0xA0000006` 的数据块，及其原始字节；
- 头部 `HasDarwinID`（`0x1000`）的置位情况；
- 两个定长字段的原始字节、NUL 终止位置、是否填满/截断；
- 在库的选择与编码规则下，**实际被采用并输出的那个字符串字面值**（含"为空"这一结果本身）；
- 解析层面的畸形信号（无终止符、尺寸不足、未配对代理、标志与块不一致）。

这些都只描述**文件被写入那一刻的字节内容**，不依赖目标机器状态。

**B. 静态文件无法成立、必须由安装数据库/实时系统状态才能证实的事实：**

- 该 Darwin 标识符对应的产品/组件是否在本机**安装过**或当前仍安装；
- 组件 KeyPath 指向的文件是否**真实落盘**、版本与内容如何；
- 通告快捷方式被点击后，Windows Installer 是否触发过按需安装/修复；
- LNK 的启动目标是否**可启动、是否曾被执行**（执行事实需 Prefetch/事件日志/MFT 等）；
- 安装/执行的时间线、用户、结果（成功或失败）。

### 5.3 一条必须显式声明的解释纪律

> **解析成功 ≠ 安装成功，更 ≠ 执行成功。**

- liblnk 返回 `1` 并给出字符串，语义仅为"按格式规则从字节恢复出一段文本"；
- 即便该文本形态上很像产品码/组件键，也只是**作者写入的一段自我描述**，
  库没有、也无法核验它与真实安装状态的对应关系；
- 当输出为空、乱码或报错时（5.1），含义是"**库在其表示规则下未能给出可用字符串**"，
  既不能推断"没有安装"，也不能推断"没有标识符"——应回到 `copy_data` 的原始字节，
  并把安装相关问题交给 MSI/系统侧证据回答。

---

## 6. 验证方式与可复核入口

- 行为模拟脚本（按 `liblnk_strings_data_block_read` 的扫描/选择/回退逻辑逐分支复刻，
  含正常、Unicode 留空、字段无 NUL、双空、截断、未配对代理、cp1252 等用例）：
  `/tmp/lnk-darwin-sim/sim2.py`，以 `python3 -I` 运行，与第 2、5 节表格结论一致。
- 关键源码入口（便于复核）：
  - 结构定义：`liblnk/lnk_data_blocks.h:34-53`
  - 块分发：`liblnk/liblnk_file.c:1942-1971`
  - 扫描/选择/回退缺陷：`liblnk/liblnk_strings_data_block.c:114-140、172-200、239-306`
    （缺陷行 `:293`）
  - 编码转换与代理标志：`liblnk/liblnk_data_string.c:747、917、1001、1094、1173、1266`
  - Darwin 拒绝 path 接口：`liblnk/liblnk_strings_data_block.c:702-703、781-782、860-861、939-940`
  - 公共 API：`include/liblnk.h.in:1010-1152`
  - 工具输出：`lnktools/info_handle.c:2417-2550`
  - Python 绑定：`pylnk/pylnk_data_block.c:216-218`、`pylnk/pylnk_strings_data_block.c`
  - 格式文档：`documentation/Windows Shortcut File (LNK) format.asciidoc:720-736`

## 7. 结论

1. liblnk 把 Darwin 附加信息当作**通用字符串块**读取：保留块签名、标志位、一个
   优先取自 UTF-16 字段（失败才回退 ANSI）的不透明字符串，以及可原样导出的原始字节。
2. 这套机制保留的是**写入时的身份线索**，而不含任何到 MSI 产品/组件、本地文件路径、
   启动目标或执行事实的解析关联；库内也不存在任何安装器相关代码。
3. 当两字段表示不一致或仅部分可读时，库有确定但偏保守/带缺陷的采用规则
   （Unicode 空串压制 ANSI、ANSI 回退误复制 UTF-16 字节、Darwin 不放行未配对代理、
   尺寸不足硬失败）。这些都属于**表示层**行为，影响"能输出什么字符串"，
   不改变"无法据此证明安装或执行"的根本边界。
4. 任何"已安装/已执行"的结论，都必须由 LNK 之外的安装数据库与系统状态证据单独支撑；
   报告中应把第 5.2 节的 A、B 两类事实分别列示，避免把解析成功解释为安装或执行成功。
