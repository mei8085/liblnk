# liblnk：已知文件夹标识（锚点）与快捷方式目标项列表（子项证据）的解析与读取链路分析

范围：本报告只覆盖工作区中的 liblnk 源码、工具、测试与格式文档，不依赖外部二进制。
结论先行：**liblnk 只完成了“把标识和偏移从数据块里抠出来”这一层；它既没有把已知文件夹标识与快捷方式目标项列表按 `first_child_segment_offset` 拼接，也没有把文件夹标识解析成绝对目录。因此，“文件夹名”在任何公开路径上都不应被当成完整目标路径。**

---

## 1. 两类来源与它们的存储位置

这两类数据在 LNK 文件中属于不同的结构，并不在同一个数据块里：

| 来源 | 所在结构 | 标识/内容 | 读取函数 |
|---|---|---|---|
| 锚点（文件夹标识） | 额外数据块 `0xa000000b`（known folder，28 字节）或 `0xa0000005`（special folder，16 字节） | 16 字节 GUID / 4 字节 CSIDL + `first_child_segment_offset` | `liblnk_known_folder_location_read_data()` / `liblnk_special_folder_location_read_data()` |
| 子项证据（目标项列表） | LNK 头部之后的 link target identifier（`HasTargetIDList`，`0x00000001`） | 2 字节列表长度 + shell item（identifier）列表 | `liblnk_link_target_identifier_read()` |

数据结构定义：

- `liblnk/lnk_data_blocks.h:118-137`：`lnk_data_block_special_folder_location_t` = `signature[4]` + `folder_identifier[4]` + `first_child_segment_offset[4]`
- `liblnk/lnk_data_blocks.h:139-159`：`lnk_data_block_known_folder_location_t` = `signature[4]` + `folder_identifier[16]` + `first_child_segment_offset[4]`
- `liblnk/liblnk_known_folder_location.h:37-46`：解析后结构 `{ uint8_t folder_identifier[16]; uint32_t first_child_segment_offset; }`
- `liblnk/liblnk_special_folder_location.h:37-46`：解析后结构 `{ uint32_t folder_identifier; uint32_t first_child_segment_offset; }`
- `liblnk/liblnk_link_target_identifier.h:38-47`：`{ uint8_t *data; size_t data_size; }`

格式文档对“锚点 + 子项位置”的语义定义是最关键的依据：

- `documentation/Windows Shortcut File (LNK) format.asciidoc:701-718`（special）：`first_child_segment_offset` “refers to the location of the (shell) item identifier of the first child segment of the (shell) item identifiers list specified by the known folder identifier… bytes relative from the start of the (shell) item identifiers list.”
- `documentation/Windows Shortcut File (LNK) format.asciidoc:810-828`（known）：同一段文字，`first_child_segment_offset` 相对“list specified by the known folder identifier”的列表起点。
- `documentation/Windows Shortcut File (LNK) format.asciidoc:224-234`（link target identifier）：`0 | 2 | The size of the link target identifier shell item identifiers list`，随后才是列表本身。
- `documentation/Windows Shortcut File (LNK) format.asciidoc:831-847`（`0xa000000c`）：Vista 之后另有一个 shell item identifiers list 数据块。

即：**两个数据块各带“标识 + 首子项偏移”，偏移的基准是“该标识所指定的那个 shell item identifiers list”。** 这就是“锚点与子项位置能够组成同一路径解释”的全部依据——它是**格式文档约定的语义配对**，而不是 liblnk 在代码里做的机械关联。

---

## 2. 公开读取链路（逐层）

### 2.1 库内部解析链

```
liblnk_file_open / open_file_io_handle
  └ liblnk_internal_file_open_read                liblnk/liblnk_file.c:1014
      ├ 读 file header, file_offset = 76          liblnk/liblnk_file.c:1209
      ├ if HasTargetIDList(0x1):                  liblnk/liblnk_file.c:1219
      │   liblnk_link_target_identifier_read      liblnk/liblnk_link_target_identifier.c:146
      │     读 2 字节长度 → data_size             liblnk/liblnk_link_target_identifier.c:206-228
      │     读 data_size 字节到 ->data            liblnk/liblnk_link_target_identifier.c:243-274
      │     （data 不含 2 字节长度前缀）           liblnk/liblnk_link_target_identifier.c:347
      ├ location information / 各 data string
      └ if file_offset < file_size:
          liblnk_internal_file_read_extra_data_blocks  liblnk/liblnk_file.c:1676
            ├ 每条: liblnk_data_block_read_file_io_handle  liblnk/liblnk_data_block.c:372
            │   读 4 字节 size → data_size = size - 4      liblnk/liblnk_data_block.c:450-477
            ├ case 0xa0000005: initialize + read_data_block → special  liblnk/liblnk_file.c:1905-1940
            ├ case 0xa000000b: initialize + read_data_block → known    liblnk/liblnk_file.c:2004-2039
            └ 所有块（含上面两类）append 到 data_blocks_array           liblnk/liblnk_file.c:2122-2137
```

要点：**`internal_file->known_folder_location` / `special_folder_location` 是独立结构；仅仅因为它们也被 append 进 `data_blocks_array`，原始字节才又通过通用数据块接口对外可见。**

### 2.2 公开 API 能拿到什么

| 公开接口 | 位置 | 返回内容 | 是否含解析后的锚点/偏移 |
|---|---|---|---|
| `liblnk_file_get_link_target_identifier_data_size` | `include/liblnk.h.in:856`，实现 `liblnk/liblnk_file.c:6685` | 列表字节数（不含 2 字节长度前缀） | —（列表原始字节长度） |
| `liblnk_file_copy_link_target_identifier_data` | `include/liblnk.h.in:866`，实现 `liblnk/liblnk_file.c:6772` | 列表原始字节 | — |
| `liblnk_file_get_number_of_data_blocks` | `include/liblnk.h.in`（声明 `liblnk/liblnk_file.h:602`），实现 `liblnk/liblnk_file.c:7599` | 额外数据块数量 | 否 |
| `liblnk_file_get_data_block_by_index` | 声明 `liblnk/liblnk_file.h:608`，实现 `liblnk/liblnk_file.c:7671` | 通用 `liblnk_data_block_t` | 否 |
| `liblnk_data_block_get_signature` | `include/liblnk.h.in:1041` | 4 字节签名 | 否 |
| `liblnk_data_block_get_data_size` / `copy_data` | `include/liblnk.h.in:1050/1059`，实现 `liblnk/liblnk_data_block.c:645/696` | **去掉签名后的原始负载** | **只有原始字节，无类型化字段** |

`copy_data` 的语义值得精确说明（`liblnk/liblnk_data_block.c:696-767`）：
- `internal_data_block->data` 指向“size 之后的载荷”，`data[0:4]` 是签名；
- `get_data_size` 返回 `data_size - 4`，`copy_data` 从 `data[4]` 起拷贝 `data_size - 4` 字节（`liblnk/liblnk_data_block.c:752-755`）。

因此对这两个块，消费者通过**通用**数据块接口实际拿到的是：
- known folder：`guid[16] + first_child_segment_offset(uint32 LE)[4]`（共 20 字节，**签名已被剥掉**）；
- special folder：`csidl(uint32 LE)[4] + first_child_segment_offset(uint32 LE)[4]`（共 8 字节）。

**关键缺口：liblnk 没有任何公开 getter 直接返回 `folder_identifier` 或 `first_child_segment_offset`。** 全仓检索 `get_folder_identifier` / `get_first_child` 均无结果（`liblnk/liblnk_file.h`、`include/liblnk.h.in` 均无声明）。这两个字段只存在于内部结构体。

### 2.3 工具链（lnkinfo）

- link target identifier：`lnktools/info_handle.c:2177` 取原始字节，`libfwsi_item_list_copy_from_byte_stream`（`:2276`）重新解析，再由 `shell_items_list_fprint`（`lnktools/shell_items.c:1754`）逐项打印。
- 数据块：`lnktools/info_handle.c:2392-2451` 只按签名打印**标签文本**（`known folder location` 在 `:2441`，`shell item identifiers list` 在 `:2447`）；随后 `switch` 对这两个签名落到 `default`（`:2695-2701`），**只输出一个空行**，既不打印 GUID/CSIDL，也不打印 `first_child_segment_offset`，更不做任何拼接。

### 2.4 Python 绑定

- `pylnk/pylnk_data_block.c` 的类型分派（约 `:195-226`）只对 strings 块和 distributed link tracking 块返回专用类型；`0xa0000005` / `0xa000000b` 落到通用 `pylnk.data_block`，只暴露 `get_signature` 与 `get_data`（原始字节）。**没有任何“锚点/偏移”属性。**

### 2.5 libfwsi 在何处被使用

- `liblnk/liblnk_known_folder_location.c:287-291`：仅在 `HAVE_DEBUG_OUTPUT && libcnotify_verbose` 下，用 `libfwsi_known_folder_identifier_get_name()` 打印一个**名称**。
- `liblnk/liblnk_link_target_identifier.c:275-345`：仅在调试输出下，用 `libfwsi_item_list_*` 解析列表以打印“trailing data”提示。
- 公开 API 路径完全不含 libfwsi；工具链单独链接 libfwsi（`lnktools/lnktools_libfwsi.h`）自行解析列表。

结论：**库的生产路径不把“锚点”与“列表”连起来，连“名称”都只在调试编译 + verbose 时才出现。**

---

## 3. 三个层次：保存了标识 / 完成路径解析 / 已证实目标位置

| 层次 | 内容 | liblnk 是否完成 | 证据 |
|---|---|---|---|
| L1 保存了标识（decode/store） | 从块中抠出 `folder_identifier` 与 `first_child_segment_offset`，存入内部结构 | **完成（仅内部）** | known `liblnk/liblnk_known_folder_location.c:248-264`；special `liblnk/liblnk_special_folder_location.c:245-251` |
| L2 完成路径解析（anchor + children → 一段路径） | 用偏移在该列表中找到首个子项，把“锚点 + 子项序列”拼成一个路径解释 | **未完成** | 无任何代码把 `first_child_segment_offset` 与 `link_target_identifier->data` 联合；偏移从不被使用（仅 `:262-264` 存储、`:293-296` 调试打印） |
| L3 已证实目标位置（绝对文件系统路径） | 把文件夹标识解析为具体机器/用户目录，拼接子项并确认存在 | **未完成** | 无 GUID→路径表；special 的 CSIDL 无任何解析；known 仅有调试期名称查询（`:287-291`），名称不是路径 |

三个层次的公开可见性：

- **L1 的“标识”对公开 API 只是原始字节**（经 `get_data_block_by_index` + `copy_data`），没有类型化字段，也没有语义标注。
- **L2 无对应接口**：偏移没有 getter；列表与偏移的对应关系没有校验、没有函数、工具也不输出。
- **L3 无对应接口**：不存在“目标路径”概念的数据结构或函数。

对 special folder 额外说明：其 `folder_identifier` 是 **32 位 CSIDL**（`liblnk/liblnk_special_folder_location.h:41`，`uint32_t`），而非 GUID。liblnk 既不把它映射成名称，也不映射成路径；连 L3 的“名称级”信息都没有。

---

## 4. 原始偏移与项目边界不一致时，究竟失去哪些结论

`first_child_segment_offset` 是一个**相对列表起点的 32 位字节偏移**（`byte_stream_copy_to_uint32_little_endian`，known `liblnk/liblnk_known_folder_location.c:262-264`；special `liblnk/liblnk_special_folder_location.c:249-251`）。而列表长度前缀只有 **2 字节**（`liblnk/liblnk_link_target_identifier.c:226-228`），即列表最多 65535 字节——**32 位偏移完全可能超出 16 位列表长度**。

liblnk 对偏移**不做任何边界校验**：越界、指向项中间、等于 0、列表缺失，都会被原样接受。其后果按“失去了什么 / 还剩下什么”分述。

### 4.1 偏移不落在任何 shell item 边界上（指向项中间或越界）

失去的结论：

1. **失去“首个子项”的定位**。偏移是锚点与列表之间唯一的机械联系；若它不落在某个 item 的起始边界，就没有 item 可挂接，锚点退化为一个孤立标签。
2. **失去“锚点前缀 / 目标子路径”的分割**。无法把列表切成 `[被文件夹标识代表的前缀] + [相对目标的子项后缀]`，于是不能断言“目标 = 已知文件夹 + items[i..]”。
3. **失去“该列表确由该标识指定”的佐证**。文档的配对语义只靠偏移来指向；偏移无效时，这条列表是否属于该锚点失去可核对依据。
4. **失去方向性判断**。无法区分子项是在“扩展该文件夹”，还是列表与该文件夹无关。

仍保留的东西：

- 块存在性、签名、大小；
- 原始 GUID/CSIDL 与原始偏移数值（经通用数据块接口仍可取到，见 §2.2）；
- 若 `HasTargetIDList` 成立，还有一份**与锚点无关的扁平 item 列表**（工具可逐项打印）；
- 调试编译下的锚点**名称**（仅为名称）。

### 4.2 偏移 == 0

文档未给 0 作为哨兵值，而 location information 中其它偏移明确写着“or 0 if not available”（`documentation/...asciidoc:240-260`）。因此 0 在语义上**无法区分**“首子项就是第 1 项”与“偏移未设置”。失去：对前缀长度的任何结论。

### 4.3 列表缺失或存在多份列表

- 若 `HasTargetIDList` 未置位，`internal_file->link_target_identifier == NULL`（`liblnk/liblnk_file.c:1219-1260`），锚点没有任何可解释的子项证据——只剩标识本身。
- Vista+ 还有 `0xa000000c` 数据块也承载一份 shell item identifiers list（文档 `:831-847`）。但 **liblnk 不解析它**：`liblnk/liblnk_file.c:1833-2120` 的 `switch` 没有 `SHELL_ITEMS_IDENTIFIERS_LIST` 分支，落入 `default`（`liblnk/liblnk_file.c:2110-2120`）；工具也只是打印标签（`lnktools/info_handle.c:2447`）。因此当锚点本应指向该块时，liblnk **无法**确定偏移指向哪一份列表。失去：列表实例归属与随之而来的整条拼接结论。

### 4.4 块本身被截断或重复（可直接终止整个解析）

- 截断：若某 `0xa000000b` 的 size 字段给出的 payload `< 24`（或 `0xa0000005` 的 `< 12`），`read_data` 返回 -1（known `liblnk/liblnk_known_folder_location.c:226-236`；special `liblnk/liblnk_special_folder_location.c:223-233`），`liblnk/liblnk_file.c:1905-2039` 的失败分支 `goto on_error`，`read_extra_data_blocks` 返回 -1，最终 **`liblnk_internal_file_open_read` 失败、整个文件打不开**。失去的不只是锚点，而是**所有**其它块的结论。
- 重复：与 environment / distributed 块不同（它们有 `== NULL` 守卫，`liblnk/liblnk_file.c:1851/1886`），known 与 special 的 `initialize` 直接作用在已有指针上（`liblnk/liblnk_file.c:1913/2012`）。若文件中出现第二份 `0xa000000b` 或 `0xa0000005`，`liblnk_known_folder_location_initialize`/`special` 因“value already set”返回 -1（`liblnk/liblnk_known_folder_location.c:58-68`；`liblnk/liblnk_special_folder_location.c:58-68`）→ 同样**整个打开失败**。

### 4.5 偏移与“项边界”的解析基准不一致（测试层暴露的一个真实缺口）

生产路径传给解析器的 payload **不含 4 字节 size**（`liblnk/liblnk_data_block.c:477` 之后 `data` 从签名开始），因此结构体按 `[sig][guid][offset]`（偏移 0/4/20）或 `[sig][csidl][offset]`（0/4/8）读取是正确的。

但两个单测夹具把**含 4 字节 size 的整块**交给了 `liblnk_data_block_set_data`：
- known：28 字节含 size，`tests/lnk_test_known_folder_location.c:40-42` 与 `:328-332`；
- special：16 字节含 size，`tests/lnk_test_special_folder_location.c:40-41` 与 `:327-331`。

而 `liblnk_data_block_set_data` 原样拷贝、不做去头（`liblnk/liblnk_data_block.c:235-264`），解析器仍按“data 从签名开始”读。用夹具数据实算（`python3 -I` 解码）得到：

```
生产语义（data = [sig][guid][off]）：
  guid = a000000b-e290-374d-3f12-6545916439c4, offset = 2068209298
单测 set_data 语义（data = [size][sig][guid][off]）：
  guid = a000000b-e290-374d-3f12-6545916439c4, offset = 2068209298  ← 解析器把 size+sig+guid[0:12] 当 GUID、把 guid[12:16] 当偏移
special：[size][sig][csidl][off] 被读成 csidl=0xa0000005, offset=0xffffffff（两项都错位）
```

两个夹具**只断言 return == 1，从不断言解出的 GUID/CSIDL/偏移值**（`tests/lnk_test_known_folder_location.c`、`tests/lnk_test_special_folder_location.c` 全文无字段断言）。于是：**测试通过并不构成“偏移被正确提取”的证据**，反而说明“原始偏移与项/字段边界不一致”时，liblnk 会静默产出错值而无人察觉。这正是“边界不一致会丢掉哪些结论”的一个可复现实例：失去的是字段语义，保留的是“函数返回成功”。

---

## 5. “缺少对应项目的文件夹名”为何不能当作完整目标路径

- known folder 的名称来自 `libfwsi_known_folder_identifier_get_name()`（`liblnk/liblnk_known_folder_location.c:290`），它返回的是**该 GUID 的显示名**，不是路径，且只在**调试编译 + verbose** 时打印。
- special folder 的 `folder_identifier` 是 CSIDL，liblnk **连名称都不给**。
- 即使拿到名称，它只命名“锚点文件夹”这一层；完整目标需要把 `first_child_segment_offset` 之后的子项接上去（L2），再解析为具体绝对目录（L3）。liblnk 两层都没做（§3）。
- 当“对应项目”缺失或不一致时（列表缺失、`0xa000000c` 未解析、偏移越界/未对齐、偏移为 0），锚点与任何子项都无法绑定，此时**文件夹名只是标识名，不能升格为完整目标路径**；`lnkinfo` 的输出也不提供这种升格（§2.3 对两个签名只打印标签）。

因此可对外表述的严格结论是：

> liblnk 能证明“文件里存在一个已知文件夹标识（GUID/CSIDL）和一个首子项字节偏移”，能证明“存在一份与锚点无绑定关系的 shell item 列表”；它**不能**证明“这两者按该偏移组成同一条路径”，更不能证明“该路径指向某个具体文件系统位置”。只有在外部消费者自行用 `copy_data` 取出 `guid/offset`、用 `copy_link_target_identifier_data` 取出列表、并**自行**用 libfwsi 校验偏移恰好落在某个 item 边界之后，才可能达成 L2；L3 仍需要额外的主机侧 GUID→目录映射。

---

## 6. 与锚点相关的数据标志缺口

`documentation/...asciidoc:183-207` 中与已知文件夹相关的标志为 `NoPidlAlias (0x00008000)`、`DisableKnownFolderTracking (0x00200000)`、`DisableKnownFolderAlias (0x00400000)`。但 `LIBLNK_DATA_FLAGS` 枚举（`liblnk/liblnk_definitions.h.in:70-89`）**只定义了 `NO_PIDL_ALIAS`**，`0x00200000/0x00400000` 仅在 `liblnk/liblnk_debug.c:144-157` 以裸地址打印字符串，未进入枚举、也未参与任何判定。后果：**无法依据数据标志判断该 known folder 块是否权威/是否应被忽略**；`0xa000000b` 的读取也不受任何 flag 门控（`liblnk/liblnk_file.c:2004-2039` 无条件解析）。这使得“锚点是否适用于本文件的列表”缺少第二重证据。

---

## 7. 结论清单

1. **配对依据是文档语义，不是代码约束**：`first_child_segment_offset` 被文档定义为“指向该文件夹标识所指定列表的首子项（相对列表起点）”，两个块各带 `{标识, 偏移}`；liblnk 只是把两者分别解析、分别保存，从不联合。
2. **L1 完成、L2 未完成、L3 未完成**：标识与偏移被抠出（内部）；拼接与绝对路径均无实现，也无公开 getter。
3. **公开面只能拿到原始字节**：列表经 `get/copy_link_target_identifier_data`；锚点经 `get_data_block_by_index` + `copy_data` 得到 `guid+offset`（20B）或 `csidl+offset`（8B）；两个字段都没有类型化 API、工具不打印、Python 无属性。
4. **偏移与项边界不一致时**：失去首子项定位、前缀/后缀分割、列表归属佐证、方向性与绝对路径；保留块存在性、原始 GUID/CSIDL、原始偏移、以及与锚点无绑定的扁平 item 列表。偏移越界、指向项中间、等于 0、列表缺失、多列表（`0xa000000c` 未解析）都会触发这些损失。
5. **边界异常会被放大为整文件失败**：块 payload 过短或块重复都会让 `liblnk_file_open` 整体失败（`liblnk/liblnk_file.c:1905-2039`、`:1913/2012`），从而丢掉全部其它结论。
6. **测试不提供边界证据**：两个夹具传入含 size 的整块，与解析器“从签名开始”的契约错位 4 字节，且不断言字段值（§4.5）。
7. **名称 ≠ 完整目标路径**：known folder 名称仅调试期可得，special folder 连名称都没有；缺对应子项时，文件夹名只能作为标识名。
