# LNK 启动字符串的读取、归属与公开访问分析

分析对象：本仓库中的 liblnk（Windows Shortcut/LNK 解析库）及其工具 `lnkinfo`、Python 绑定 `pylnk`。
分析范围：快捷方式中共同描述"启动上下文"的三类数据——命令行参数文本（command line arguments）、工作目录（working directory）、相对路径（relative path），并参照同结构的 description、icon location 两个数据字符串，以及 LinkInfo 中的本地/网络路径和环境变量块等其他文本来源。

核心结论先行：liblnk 把每个来源当作**独立的、带显式长度的原始字符串**逐段读取并独立暴露；字段之间没有任何拼接、引号解释、相对路径解析或环境变量展开。所谓"启动命令"是 Shell/目标进程在库之外组合出来的行为，不是文件中保存的事实，库不会替调用方制造这一事实。

---

## 0. 磁盘上的结构：标志位驱动的固定顺序数据字符串

### 0.1 文件头中的存在性标志

LNK 文件头（76 字节，结构见 `liblnk/lnk_file_header.h`）偏移 20 处有 4 字节 DataFlags。库在
`liblnk/liblnk_definitions.h.in:68-90` 定义了对应的位：

| 位值 | 库常量 | MS-SHLLINK 名称 | 控制的数据字符串 |
|---|---|---|---|
| 0x04 | `LIBLNK_DATA_FLAG_HAS_DESCRIPTION_STRING` | HasName | description |
| 0x08 | `LIBLNK_DATA_FLAG_HAS_RELATIVE_PATH_STRING` | HasRelativePath | relative path |
| 0x10 | `LIBLNK_DATA_FLAG_HAS_WORKING_DIRECTORY_STRING` | HasWorkingDir | working directory |
| 0x20 | `LIBLNK_DATA_FLAG_HAS_COMMAND_LINE_ARGUMENTS_STRING` | HasArguments | command line arguments |
| 0x40 | `LIBLNK_DATA_FLAG_HAS_ICON_LOCATION_STRING` | HasIconLocation | icon location |
| 0x80 | `LIBLNK_DATA_FLAG_IS_UNICODE` | IsUnicode | 全局编码选择（不对应某个字符串） |

原始标志可通过公开 API `liblnk_file_get_data_flags()` 原样取回
（`liblnk/liblnk_file.c:2363-2439`，直接 `*data_flags = file_information->data_flags`，不做改写）。

### 0.2 字符串段本身没有标签，归属完全由"标志 + 固定顺序"决定

格式文档 `documentation/Windows Shortcut File (LNK) format.asciidoc` 的 "Data strings" 一节明确：
五个数据字符串按 **description → relative path → working directory → command line arguments → icon location**
的固定顺序，紧接在 location information 之后排列。每个数据字符串只有两部分：

```
偏移 0，2 字节：字符数 count（小端 uint16）
偏移 2，count 个字符：字符串本体（ASCII 单/多字节，或 UTF-16LE，由 0x80 标志全局决定）
```

段内没有字段名、没有 NUL 终止符（长度由 count 给定，不靠 `\0` 判定结束）、没有长度之外的任何元数据。
测试夹具 `tests/data/data_string.1` 就是一个实例：开头 `1d 00`（29 个字符），随后是 58 字节
UTF-16LE 文本 `%windir%\system32\mspaint.exe`，共 60 字节，无终止 NUL。

因此磁盘上的字节归属规则是：

1. 读文件头得到 DataFlags；
2. 按 0.1 的顺序，**仅当对应标志位置位时**才在当前偏移处读取一个数据字符串；
3. 每读一段，偏移推进 `2 + data_size` 字节。

### 0.3 库的实际读取代码

读取主流程在 `liblnk/liblnk_file.c` 的 `liblnk_internal_file_open()` 中（文件头在偏移 0 读取后，
`file_offset = 76`，见 `liblnk_file.c:1209`），随后依次是 link target identifier、location information，
然后是五个数据字符串。每个字符串都是同一个模式，以命令行参数为例（`liblnk_file.c:1426-1465`）：

```c
if( ( internal_file->file_information->data_flags
      & LIBLNK_DATA_FLAG_HAS_COMMAND_LINE_ARGUMENTS_STRING ) != 0 )
{
    liblnk_data_string_initialize( &( internal_file->command_line_arguments ), ... );
    liblnk_data_string_read_file_io_handle(
        internal_file->command_line_arguments,
        internal_file->io_handle, file_io_handle, file_offset,
        LIBUNA_UTF16_STREAM_ALLOW_UNPAIRED_SURROGATE, error );
    file_offset += 2 + internal_file->command_line_arguments->data_size;
}
```

相对路径（1344-1384）、工作目录（1385-1425）、icon location（1467-1507）结构完全相同；
description（1303-1343）也相同，只是读取时传入的编码标志为 0。

底层 `liblnk_data_string_read_file_io_handle()`（`liblnk/liblnk_data_string.c:392-607`）做的事：

1. 在当前偏移读 2 字节小端 count（472-474 行）；
2. 若 `is_unicode`（由 0x80 标志在 `liblnk_file.c:1211-1218` 设定），字节数 = count×2，否则 = count（490-493 行）；
3. 做边界检查（不超过剩余数据、不超过 `MEMORY_MAXIMUM_ALLOCATION_SIZE`），按该字节数原样分配并拷贝字节（505-535 行）；
4. 不扫描内容、不解释任何字符语义。引号、空格、`%VAR%`、反斜杠在这一层都只是普通字节。

内存中每个字段是 `liblnk_internal_file_t` 里各自独立的 `liblnk_data_string_t *` 指针
（`liblnk/liblnk_file.h:84-102`）：`description`、`relative_path`、`working_directory`、
`command_line_arguments`、`icon_location` 五者平级、互不引用。

---

## 1. 可选字符串的存在性与内容如何决定后续字段归属；展示文本能否重建启动信息

### 1.1 存在性（标志位）决定"读不读"，内容（count）决定"占多少字节"

这是两层不同的判定，缺一不可：

- **存在性由标志位决定**。某标志位为 0 时，库根本不会在该位置初始化对应对象，内部指针保持 NULL，
  流中也不占用任何字节。此时下一个置位标志对应的字符串直接占据当前偏移。换言之，磁盘上没有
  "空槽位"，缺失的字段在字节流中是**零长度缺席**，而不是一个空段。
- **段长度由段首 count 决定**。一旦标志置位，读取多少字节完全由该段自己的 2 字节 count 决定
  （Unicode 时 ×2）。库用 `file_offset += 2 + data_size` 逐段推进（如 `liblnk_file.c:1465`）。
  因此后续字段的偏移 = 前面所有"实际存在的段"的长度之和；任何一个 count 解析错误都会使后续全部
  字段错位，库对此的反应是边界检查失败即返回 `-1` 错误并终止打开，而不是猜测性地重新对齐
  （`liblnk_data_string.c:494-504` 等处）。

### 1.2 三种状态必须区分：缺席、存在但为空、存在且有内容

代码里这三者语义不同，不能混为一谈：

1. **缺席（标志位 0）**：内部指针为 NULL。公开 getter 走到 `if( internal_file->xxx != NULL )`
   分支时条件为假，`result` 保持初始值 **0**，直接返回 0。公共头文件
   `include/liblnk.h.in` 对每个 getter 的契约都是 "Returns 1 if successful,
   0 if value is not available or -1 on error"（如 697-741 行的命令行参数四个函数）。
2. **存在但为空串（标志位 1，count = 0）**：对象被分配，但 `data == NULL`、`data_size == 0`
   （读取函数中 `if( data_string->data_size > 0 )` 不成立，见 `liblnk_data_string.c:485`）。
   此时 getter 进入对象非空分支，调用 `liblnk_data_string_get_*`，而后者首先检查
   `data_string->data == NULL` 并返回 **-1**，附带 "invalid data string - missing data." 错误
   （`liblnk_data_string.c:633-642` 等 8 处同款检查）。即空串在 C API 层表现为错误而非成功返回空串。
3. **存在且有内容（count > 0）**：getter 返回 1，并通过 size+data 两次调用交出字符串。

### 1.3 展示文本不足以重建保存的启动信息

`lnkinfo` 的展示层（`lnktools/info_handle.c`）对每个字段先调 size getter，只有
`result != 0 && value_string_size > 0` 时才打印标签行（以相对路径为例，
`info_handle.c:1675-1754`；调度在 3213-3264）。因此：

- 缺席的字段**整行不打印**，连标签都没有；
- 空串字段同样不打印（size 取不到或为 0）；
- 标志位清单只在 "Contains a ... string" 段单独呈现（`info_handle.c:780-864`）。

由此，单纯依靠展示文本（如重定向保存的 lnkinfo 输出）无法无损重建 LNK 中保存的启动信息，原因有四：

1. **无法区分"缺席"与"空串"**：两种状态在展示层都表现为没有该行。
2. **丢失长度与编码事实**：展示的是转码后的系统字符串，原始 count、ASCII/UTF-16 编码选择（0x80 标志）、
   ASCII 代码页均不可见。
3. **打印层会转义字符**：`lnktools/path_string.c` 把控制字符转成 `\xNN`、把非 Unicode 码位/代理项
   转成 `\UNNNNNNNN`、把反斜杠转义为 `\\`（160-251 行）。这是面向终端的安全显示，转义后的文本
   与文件中的原始字节不再一一对应，不能直接当作原始字符串写回。
4. **Python 绑定进一步折叠状态**：`pylnk/pylnk_file.c` 中 `result == 0` 或 size 为 0 都返回
   `Py_None`（如 3153-3160），文档字符串也只承诺 "Unicode string or None"（236-256 行）。
   即 Python 层把"缺席"和"空串"合并为同一个 `None`。

可以重建的是**语义内容**而非**磁盘事实**：用 C API 的 UTF-16 getter（`..._get_utf16_*`）可以取回
包含未配对代理项的 UCS-2 序列；配合 `liblnk_file_get_data_flags()` 可知每个字段是否存在。但
"存在但为空"与"缺席"的差异、原始 ASCII 代码页下的字节形态，仍需依赖库的三态返回值而非展示文本来判定。
库本身不提供写回/序列化接口（`LIBLNK_OPEN_WRITE` 在头文件中标注 "Reserved: not supported yet"，
`liblnk_definitions.h.in:61-64`），所以任何"重建可执行命令"的动作都发生在调用方，不在库内。

---

## 2. 引号与路径解释的边界：原始文本、调用方解释、目标进程行为

### 2.1 库实际承担的边界：止于"按长度取字节 + 编码转换"

liblnk 对这些字符串承担的全部职责是：

- 按标志位和固定顺序定位段、按 count 取走确定数量的字节并原样保存
  （`liblnk_data_string.c:392-607`，内容不做任何修改）；
- 在 getter 中做编码转换：UTF-16LE ↔ UTF-8/UCS-2，或按调用方设定的 ASCII 代码页
  （`liblnk_file_set_ascii_codepage`，fuzz 目标中枚举了 874/932/936/…/1258 等代码页，
  见 `ossfuzz/file_fuzzer.cc:76-93`）转换单字节流；
- 对路径类 getter 允许未配对 UTF-16 代理项通过：读取时传
  `LIBUNA_UTF16_STREAM_ALLOW_UNPAIRED_SURROGATE`（`liblnk_file.c:1371, 1412, 1453, 1494`），
  路径版 getter 也带同一标志（`liblnk_data_string.c:1001, 1094, 1173, 1266`），并在文档注释中说明
  使用 RFC 2279 六字节 UTF-8 / UCS-2 保留 Unicode 之外的码位（949-953、1121-1125 行）。格式文档同样
  注明工作目录、命令行参数、图标位置"不是严格 UTF-16，允许未配对代理项"（format.asciidoc 第 217-220 行 NOTE）。

### 2.2 库明确不做的事（边界之外）

对仓库代码的检索可以确认以下逻辑在 liblnk 中**不存在**：

1. **不解释引号**。`liblnk_data_string.c` 与 `liblnk_file.c` 中没有任何针对 `"`（0x22）的特殊处理、
   剥离或配对检查。参数字符串里的引号与其他字符一样按字节保存、按编码转出。类似
   `CommandLineToArgvW` 的参数拆分不在库内。
2. **不拼接任何来源的文本**。五个数据字符串、LinkInfo 的 local/network path、环境变量块各自有独立的
   内部对象和独立 getter；全库没有把 relative path 与某基路径连接、把 arguments 追加到目标路径之后的
   代码（无 strcat/concatenate 类调用，字段间无引用）。
3. **不解析相对路径**。relative path 原样返回，不与 LinkInfo 本地路径、卷信息或 LNK 文件自身位置做
   相对→绝对解析。
4. **不展开环境变量**。`%windir%`、`%SystemRoot%` 这类文本保持字面量（测试夹具
   `data_string.1` 里的 `%windir%\system32\mspaint.exe` 即是明证）；环境变量位置块
   （EnvironmentVariableLocationDataBlock）也是作为独立 data block 单独暴露
   （`liblnk_file_get_utf8_environment_variables_location*`，`liblnk_file.c:6366` 起），
   不与其他字段替换或合并。
5. **不规范化路径、不做文件系统访问**。库不检查路径是否存在、不区分 `/` 与 `\`、不处理 `.`/`..`，
   也不调用任何 CreateProcess 类接口。
6. **不判定可执行性**。命令行参数文本不被标记为"程序名 + 参数"，库不知道也不关心其中空格如何分词。

### 2.3 三层责任划分

| 层次 | 主体 | 对这些文本做什么 | 证据 |
|---|---|---|---|
| 原始文本层 | LNK 文件 / liblnk | 保存并逐字段、按长度原样取回；仅做编码转换；保留未配对代理项 | `liblnk_data_string.c`、`liblnk_file.c:1303-1507` |
| 调用方解释层 | 使用 liblnk 的程序（含 lnkinfo/pylnk） | 决定如何**展示**（转义控制字符/代理项）、如何在自己的逻辑里给参数分词、解析相对路径、展开变量；这些选择不回写库内对象 | `lnktools/path_string.c:132-281`；pylnk 仅包装 getter |
| 目标进程行为层 | Windows Shell（打开快捷方式时）/ 最终被启动的进程 | 由 Shell 依据 LNK 各字段组装进程启动信息：目标路径、参数串、工作目录、显示窗口等；进程 CRT/`GetCommandLineW` 再解释引号与分词 | 库中无对应代码；属 MS-SHLLINK/Windows 运行时语义 |

关键区分：引号的含义（分组、转义、字面引号）是在**第三层由命令行消费者**解释的；相对路径相对于什么
基准解析、`%VAR%` 由谁展开，也是 Shell 的行为。liblnk 的输出停在第一层——它告诉你"文件里这一段
保存的就是这些字符"，至于这些字符在启动时被如何解释，库不预设、不推断、不模拟。

### 2.4 不同来源的文本不会被拼成"文件未保存过的执行事实"

LNK 中与"启动"相关的文本来源是多源且彼此平级的：

- 数据字符串区：description、relative path、working directory、command line arguments、icon location；
- LinkInfo（LocationInformation）：volume label、**local path**、**network path**
  （`liblnk_location_information.c`，按 offset 表读取，独立 getter，见
  `liblnk_file.c:3787-4527` 一组函数）；
- Extra data blocks：环境变量位置块、Darwin 块、图标位置块、已知文件夹块等
  （按签名分块，`liblnk_file.c:1508-1528` 之后读取；字符串型块复用
  `liblnk_strings_data_block.c` + `liblnk_data_string`）；
- Link target identifier：shell item ID 列表（另一套 libfwsi 结构）。

库对这些来源坚持的原则是：**一源一对象、一对象一组 getter，合流只发生在调用方自己的代码里**。

- 每个来源的存在性有独立判据：数据字符串看 DataFlags 位；LinkInfo 看 HasLinkInfo(0x02) 及其内部
  location flags/string flags；extra blocks 看块签名而非数据字符串标志。库甚至会对"块存在但标志未置位"
  的情况发出提示而非静默合并（`liblnk_file.c:1842-1845` 的 "data block found but data flag was not set"）。
- 没有任何 API 返回"完整命令行"或"最终目标路径"。`get_utf8_command_line_arguments` 只返回参数字段
  本身；local path、network path、environment variables location、relative path 各有各的入口。
- 因此，像 `"C:\Program Files\app\a.exe" --flag /x` 这样一条"可执行命令行"、或
  "工作目录 + 相对路径解析出的绝对路径"这样的结论，**不可能由库的输出直接读出**——文件从未以那种
  拼接形式保存过它。任何这样的字符串都是调用方（或 Shell）把多个独立字段按自身规则再解释的产物，
  报告或取证时必须标明其派生性质，不能表述为"LNK 文件中保存的命令"。

### 2.5 库为"保留原始含义"提供的保障机制

1. **长度前缀而非哨兵终止**：count 决定边界，字符串内部可以包含 NUL、空格、引号等任意字节而不被截断，
   读取时按 count 精确拷贝（`liblnk_data_string.c:519-535`）。
2. **边界校验优先**：count 超过剩余缓冲或分配上限即报错（239-276、494-504 行），畸形文件不会被
   "宽容地"解析成错位字段，避免把 A 字段的字节误归给 B 字段。
3. **代理项保真**：路径类访问允许未配对代理项原样通过，不因严格 UTF-16 校验而丢字符；描述类 getter
   走严格转换（description 读取标志为 0，`liblnk_file.c:1330`），两类语义在 API 命名上即区分
   （`get_utf8_string` 与 `get_utf8_path_string`）。
4. **三态返回值**：1 成功 / 0 缺席 / -1 错误，使调用方能区分"文件没保存这个字段"与"字段存在但
   内容异常/为空"，而不是用一个空字符串掩盖差异（Python 绑定在自身层把前两者折叠为 None，属于
   绑定的设计选择，不改变 C 层事实）。
5. **原始标志可查**：`liblnk_file_get_data_flags()` 原样返回 DataFlags，字段归属的判定依据对调用方
   完全透明、可复核。

---

## 附：关键代码位置索引

| 主题 | 文件与行号 |
|---|---|
| DataFlags 位定义 | `liblnk/liblnk_definitions.h.in:68-90` |
| 磁盘文件头布局 | `liblnk/lnk_file_header.h:28-105` |
| 五个字符串的标志判定与顺序读取 | `liblnk/liblnk_file.c:1303-1507` |
| 每段偏移推进 `2 + data_size` | `liblnk/liblnk_file.c:1342, 1383, 1424, 1465, 1506` |
| 数据字符串底层读取（count→字节） | `liblnk/liblnk_data_string.c:392-607` |
| 内存态独立字段指针 | `liblnk/liblnk_file.h:84-102` |
| 严格字符串 getter（description 用） | `liblnk/liblnk_data_string.c:613-947` |
| 路径型 getter（允许未配对代理项） | `liblnk/liblnk_data_string.c:954-1291` |
| 公开 API 契约（0=不可用，1=成功，-1=错） | `include/liblnk.h.in:605-741` |
| 命令行参数 getter 示例 | `liblnk/liblnk_file.c:5630-5996` |
| DataFlags 原样取回 | `liblnk/liblnk_file.c:2363-2439` |
| LinkInfo 本地/网络路径（独立来源） | `liblnk/liblnk_location_information.c:2300` 起；`liblnk_file.c:3787-4527` |
| 环境变量块独立暴露 | `liblnk/liblnk_file.c:6366-6684`；`liblnk/liblnk_strings_data_block.c` |
| lnkinfo 缺席即不打印 | `lnktools/info_handle.c:1675-1754, 3213-3264` |
| 展示层字符转义（不回写） | `lnktools/path_string.c:132-281` |
| Python 绑定把缺席/空串折叠为 None | `pylnk/pylnk_file.c:3109-3160`（其余三个字段同构） |
| 格式文档：数据字符串顺序与 count 结构 | `documentation/Windows Shortcut File (LNK) format.asciidoc` "Data strings" 节 |
| 格式文档：未配对代理项 NOTE | 同文件第 217-220 行 |
| 无写回支持（只读库） | `liblnk/liblnk_definitions.h.in:61-64` |
