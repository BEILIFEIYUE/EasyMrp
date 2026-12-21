# EasyMrp 启动/MRP 跳转性能调查交接

日期：2026-12-19
状态：性能优化目标暂停（blocked）；v0.1.24 为正式版；Rust 原生 inflate hook 尚未实现。

## 1. 一句话结论

设备慢启动/慢跳转的主因不是 JIT 编译、文件 CRC 或宿主 bridge 回调，而是每次启动/跳转时 `cfunction.ext`（guest ARM 扩展）内部的旧式 DEFLATE 解压循环在模拟 ARM 上逐位执行。已定位热点 PC `0x92FE4`、热函数入口 `0x92C6C`（`inflate_codes`）和源码 `vmrp-master/mythroad/mr_inflate.c`。继续提速需要实现宿主 Rust 原生 inflate hook（或能重编 cfunction.ext 的专用 SDK）；当前卡在安全取得 `inflate_codes` 所依赖的 guest 全局缓冲区地址/ABI。

## 2. 仓库、版本与发布状态

- 仓库根：`D:\R36S\EasyMrp`；项目：`D:\R36S\EasyMrp\easy-mrp`
- 当前源码 HEAD：`06228af Document v0.1.24 promotion to stable`
- 工作区干净；版本号：
  - `gizlet.toml` `version = "0.1.24"`
  - `src/main.c` `EASYMRP_VERSION "0.1.24"`
- 正式版（stable）：Gizlet Build **#26**，tag `v0.1.24-dev.26`
- 上个 stable / 回退标签：`v0.1.5-dev.5`（Build #5）
- 当前远程 Dev 通道：Build **#29** `v0.1.26-dev.29`（含 `nomisalign` 运行时实验代码；设备上 `jit_tier.txt=full`，故默认行为等同基线）
  - #27 `v0.1.25-dev.27` = 含 `nocycle` 实验（已证明更慢，源码已回退）
  - #28 `v0.1.26-dev.28` = 上传超时产生的 uploading/pending 重复记录，可忽略
- 本地 stable 包：`easy-mrp/dist/easymrp-0.1.24.gzl`（6,784,450 bytes，正确上传的包）
- 注意：`easy-mrp/build/aarch64/easy-mrp` 是最后一次 v0.1.26 实验构建（约 22:18），源码已 reset 回 v0.1.24，复用前必须重新运行 `python scripts/dev.py package aarch64-unknown-linux-gnu`。
- Git 历史关键提交（当前分支可达）：
  - `a7a0bbf` 起点/跳转 phase profiler（v0.1.15）
  - `6cd6ab4` 运行时 JIT tier（full/no_const/fast）
  - `2cdd1bb` 启用 release `opt-level=3` + `lto="fat"` + `codegen-units=1`（v0.1.17）
  - `2c3b12b` reset 到 2cdd1bb 并升 v0.1.24（回退后续 profiler 实验）
  - `62e5abb` 修复 PowerShell 写文件引入的 UTF-8 BOM
  - `06228af` 只在 AGENTS.md 记录 stable 状态
- 提交历史中的 JIT cache、运行中 alias 拦截、nocycle/nomisalign 等实验都已不在当前源码。

### 设备状态（上次会话已知）

- 设备：`192.168.1.7`，Gizlet 远程会话通过 Edge 使用 Gizlet 账号授权（会话有时效，可能需要重新授权）。
- 设备上最后安装的是 **v0.1.26 Build #29**（实验版）；`/home/mythroad/jit_tier.txt` 已恢复为 `full`。若要恢复正式基线体验，请安装 stable v0.1.24。
- 设备数据根还有测试遗留：`/home/mythroad/jit_tier.txt`、`/home/mythroad/.easymrp_profile.log`（旧诊断构建产生，稳定版不依赖它，可手动删）。
- 设备上仍可能有上次诊断构建的 `.easymrp_profile.log` 大文件，仅用于分析，可删除。

## 3. 当前源码仍有的 profiling / tier 设施

v0.1.24 基于 `2cdd1bb`，所以**仍包含**：

- `src/main.c` / `src/vmrp.c`：轻量 phase profiler（`easy_profile_begin/mark`），每次 launch/jump 追加到 `<data_root>/.easymrp_profile.log`。标记包括：
  `resource_check_start/end`, `program_data_begin_end`, `start_vmrp_begin`, `vm_create_start/end`, `load_ext_start/end`, `ext_init_start/end`, `dsm_init_start/end`, `start_dsm_start/end`, `first_draw`, `launch_success`, `notice_render_start/end`, `jump_first_draw`。
- `rust/core/src/lib.rs::jit_optimizations()`：读取 env `EASYMRP_JIT_TIER` 或当前项目工作目录下 `jit_tier.txt`，`full`=ALL_SAFE_OPTIMIZATIONS（默认），`no_const` 去掉 CONST_PROP，`fast`/`no_ir` 去掉 CONST_PROP+GET_SET_ELIMINATION。`jit_tier.txt` 不存在时为 full。
- **不包含**后来加的 JIT 内部 stats、PC 热采样、host callback 计时（它们在后续提交中，已被 reset 掉）。
- 早期 `config.enable_cycle_counting = true`、`detect_misaligned_access_via_page_table = 8|16|32|64` 是固定值（nocycle/nomisalign 已回退，不在源码）。
- 曾试验失败的 tier 文件目前不应留在设备（已恢复 full）。

## 4. 实测数据（R36S，约 2026-12-18）

设备上曾构建过带 Rust JIT 统计的 v0.1.18–v0.1.23（这些代码不在当前源码），日志结果如下。数字是设备时间，绝对波动约 ±50–100 ms；趋势明确。

### 4.1 启动阶段（v0.1.15 phase profiler, full）

| 阶段 | 华山论剑 | 异形！丧尸危城 |
|---|---:|---:|
| resource_check | 190 ms | 188 ms |
| program_data_begin | 3 ms | 4 ms |
| vm_create | 3 ms | 20 ms |
| load_ext（cfunction.ext 拷贝到 0x80000） | 2 ms | 4 ms |
| ext_init（mr_c_function_load guest JIT 初始化） | 6 ms | 6 ms |
| dsm_init | 55 ms | 56 ms |
| start_dsm → first_draw | **2939 ms** | **3077 ms** |
| 启动到首帧总计 | 3203 ms | 3600 ms |

结论：`cfunction.ext` load+init 只有约 **8–10 ms**，重写整个 ext 无意义；`start_dsm` 占 ~82–86%。

### 4.2 JIT 内部统计（v0.1.18，full，LTO）

- 华山 ext_init：30 blocks / 221 insts；ir_ms=1.2，emit_ms=4.2
- dsm_init：累计75 blocks / 2933 insts；ir_ms=8.9，emit_ms=49.4
- 华山 start_dsm→first_draw 新增：约 4951 blocks / 56427 insts，IR 增量约 134 ms，emit 增量约 781 ms → JIT 编译约 **915 ms（31.5% wall）**，其余约 **1989 ms 不是编译**。
- 异形 start_dsm（2973 ms）新增编译约 **1084 ms（36.5%）**，其余约 **1889 ms**。
- clears=0。

### 4.3 JIT 运行时间 vs 宿主回调（v0.1.20）

- 华山 start_dsm→first_draw wall 2929 ms：
  - `jit_run_ms` 增量约 **2894 ms（98.8%）**
  - 其中 JIT 编译约 921 ms
  - 宿主 `call_svc` bridge 回调约 **12.7 ms**（531 次）
  - 剩余约 **1960 ms（67%）** 在执行生成的 guest JIT 代码/运行时调用。
- 异形 start_dsm wall 2985 ms：jit_run +2978 ms；编译 ~1087 ms；host 20 ms；执行 guest ~1871 ms。
- 实际 netpay 慢跳转（例如总 wall **8605 ms**）：
  - jit_run +8562 ms（约 99%）
  - 新增 JIT 编译约 **211 ms（~2.5%）**
  - 宿主回调约 **18.3 ms**（492 次）
  - **执行 JIT guest 代码约 8333 ms（~97%）**
- 另外几次 ~1.9 s 实际跳转：编译约 41–64 ms，宿主 ~13 ms，其余也是执行 guest 代码。
- 结论：慢跳转不是编译、不是 host 文件/图形回调，而是解压代码在 JIT 下运行。

### 4.4 热点 PC（v0.1.21/v0.1.23，jit.run 返回时采样）

- 慢跳转最长一次约 8.56 s：hot_pcs 中 `0x92FE4` **13854 次**，其它 PC 最多 ~82 次 → ~98%。
- 华山启动 start_dsm：`0x92FE4` 2261 次（总采样约 3195）
- 异形启动 start_dsm：`0x92FE4` 2510 次
- 两次 ~1.9 s 实际跳转：`0x92FE4` 各 1549 次

`0x92FE4` 在 cfunction.ext 内偏移 `0x12FE4`，反汇编是滑动窗口字节拷贝/位流解压循环；源码 `vmrp-master/mythroad/mr_inflate.c` 的 `inflate_codes`。

### 4.5 失败/无效实验（不要重复）

| 实验 | 结果 |
|---|---|
| JIT 持久化快照缓存（`mythroad/jit_mrp`） | 无净收益，多次修复后仍放弃；当前源码已无 |
| IR 优化档 `fast`（去 CONST_PROP+GET_SET_ELIMINATION） | 稍慢：首帧 3286/3705 vs full 3203/3600；实际跳转 ~1967/8606 vs ~1870/8566 |
| LTO `fat`+codegen-units=1 | 编译后二进制 8.2→5.15MB；首帧改善仅 ~24ms/105ms，实际跳转无明显改善；保留为基线 |
| `nocycle` 关闭 cycle counting | 明显更慢：首帧 4023/4072、跳转约 3.0s/12.65s；已回退 |
| `nomisalign` 关闭 misaligned page-table 检测 | 首帧 3161/3471（比基线仅 ~20ms）、跳转 1955/1984/8511（有更慢）；无收益且有兼容风险；已回退 |
| `mr_table+0x234` 读取 `mr_unzip` 指针 | ext 初始化后、dsm_init 后、start_dsm 后三个时点均为 **0**；不能动态取入口 |
| 重写整个 cfunction.ext | load+init 仅 8–10ms，不解决问题；且需专有 SDK 编译 |

## 5. 静态定位进展（供下一轮继续）

### 5.1 热函数及调用链（ARM 模式反汇编 + 源码交叉）

- `0x92C6C`：热函数入口，函数边界到下一个序言 `0x93068`，大小 `0x3FC`。Zig 以 ARM 模式编译 `mr_inflate.c` 得到的 `inflate_codes` 大小 `0x460`，最接近 → 判定 `0x92C6C = inflate_codes`。
- `0x92C6C` 的直接 `bl` 调用者：
  - `0x92C14`（属于 `0x928F8` 开始的函数；该函数大小 `0x374`）
  - `0x93548`（属于 `0x93068` 开始的函数）
  → 推测这两者是 `inflate_fixed` / `inflate_dynamic` 分支。
- `0x928F8` 被 `0xA0D30` 调用；`0xA0D30` 属于 `0xA0CF8` 开始的函数（大小 `0xF8`，小函数，疑似 `inflate_block`/辅助）。
- `0xA0CF8` 被 `0xA3F08` 调用；`0xA3F08` 属于 `0xA3EE0` 开始的函数（大小 `0x298`）。
- 但 `0xA3EE0` 有 **3 个真实调用者**：`0x81334`, `0x89870`, `0x8D970`。源码里 `mr_inflate()` 只被 `mr_unzip.c` 调用一次，因此 `0xA3EE0` **不是 `mr_inflate`**（其大小 0x298 也远小于 Zig 编译出的 `mr_inflate` 0xCAC）。它更像通用 inflate/Huffman辅助，不能盲 hook。
- Zig ARM 工具：
  ```
  zig cc -target arm-linux-gnueabi -mcpu=arm1136j_s -marm -O3 -fno-builtin -c mr_inflate.c -I. -Iinclude -o ../../.tools/mr_inflate_arm.o
  ```
  已生成 `.tools/mr_inflate_arm.o`（不计入仓库）；符号：
  - `mr_inflate` size 0xCAC
  - `huft_build` 0x7A4
  - `inflate_codes` 0x460

### 5.2 源码位置

- `vmrp-master/mythroad/mr_inflate.c`：旧 zlib 风格 inflate；`inflate_codes` 在约 417 行；使用全局 `mr_gzInBuf` / `mr_gzOutBuf` / `LG_gzinptr` / `LG_gzoutcnt` / `slide` 窗口 / `huft` 表。
- `vmrp-master/mythroad/mr_unzip.c`：`mr_unzip()` → `mr_inflate()`，外层 gzip/zip header/CRC。
- `vmrp-master/mythroad/include/mr_gzip.h`：全局变量声明与宏。
- `vmrp-master/mythroad/mythroad.c`：`_mr_c_function_table[141] = asm_mr_unzip`（约414行），`_mr_readFile` 调用 `mr_unzip()`。
- `vmrp-master/mythroad/Makefile`：`arm-none-eabi-gcc ... -s -O3 ... -marm -march=armv5te`；README 说真实构建需斯凯 SDK 生成 vmrp.mrp 再提取 cfunction.ext。本机没有 arm-none-eabi-gcc，不能简单重编 cfunction.ext。
- 当前 `cfunction.ext` 大小 332,116 字节，MRPG 格式；`src/vmrp.c::loadCode()` 直接读文件复制到 guest `CODE_ADDRESS=0x80000`。`src/bridge.c::bridge_ext_init()` 写 mr_table 指针、设 R0=1 并执行 `CODE_ADDRESS+8` 的 `mr_c_function_load()`。

### 5.3 hook 可行性

- `arm_runtime_add_code_hook(runtime, begin, end, callback, user_data)` 会把页面标记为 hook page 并 invalidate；
- `memory_read_code()` 对 hook 地址返回 `SVC 0xEF00_0000 | addr` 的合成指令；
- JIT 执行到地址时进入 `call_svc()`，同步调用 C 回调（参见 `rust/core/src/lib.rs` 的 `call_svc` / `op_add_code_hook` / `memory_read_code`）。
- 因此 `0x92C6C` 可被拦截。但是 hook 地址原指令会被 SVC 替代，**不能只是观察后继续**：需要在回调里精确模拟入口 ARM 指令：
  `push {r0, r1, r2, r3, r4, r5, r6, r7, r8, sl, fp, lr}`（寄存器保存顺序与栈布局需按 ARM 手册/反汇编确认；推测 SP-=0x30、写 12 个 32-bit 字），然后设置 PC=`0x92C70`，并正确处理 Thumb 位/SVC 清除时序。
- 只有这个动态探针被实机验证能正常继续原解压后，才可读取以下 guest 状态并设计真正的 Rust 原生替换：
  - 函数参数 `r0..r3` = `tl`, `td`, `bl`, `bd`
  - `mr_gzInBuf`, `mr_gzOutBuf`, `LG_gzinptr`, `LG_gzoutcnt`（可能在 ext 的 r9 小数据/GOT 相关地址）
  - bit buffer `b`/`k` 等局部全局状态；`huft` 结构布局（`mr_inflate.c` 中 4-byte/指针大小需按 ARM 32-bit ABI）
- 不要未经验证直接 hook `0xA3EE0` 或多调用者函数。

## 6. 下一步建议（按顺序）

1. **先清理/重建基线**：`git status` 应为 clean；`python scripts/dev.py test`、`python scripts/dev.py package aarch64-unknown-linux-gnu` 生成真正 v0.1.24 的 binary/package（当前 `build/aarch64/easy-mrp` 是 v0.1.26 实验产物）。
2. **实现动态入口探针**（可用临时构建，不改 stable）：
   - 在 C bridge 中，等 `bridge_ext_init` / dsm init 完成后，调用 `arm_runtime_add_code_hook(runtime, 0x92C6C, 0x92C6C+3, probe_cb, ...)`；
   - probe_cb 读取 `ARM_RUNTIME_R0..R3/LR/SP` 及 `r9`（SB），写入诊断文件/日志，然后按 ARM push 序言手工把寄存器保存到 guest 栈，更新 SP、PC=`0x92C70`；
   - 验证 MRP 启动仍成功、解压输出正确（资源能读到），再继续。
   - 若无法安全模拟 push，可改写一个更小的单入口 hook：在 `inflate_codes` 内替换整段为宿主 Rust；此时仍需先确认全局地址，或直接从 guest 内存读参数（r0..r3 已知）。
3. **拿到状态布局后**：在 Rust 侧（`rust/core` 或 C bridge）用可靠的 deflate 实现（zlib/tinfl/miniz 等）替换 `inflate_codes`/`mr_inflate`；注意 guest 输出缓冲/窗口仅 32K，gzip/zip header 由外层 `mr_unzip` 处理；需要保持 CRC/长度/返回值语义一致。
4. **先跑设备验证**：用现有 `.easymrp_profile.log`（phase profiler 仍保留稳定版）或临时 profiler 测启动到首帧、实际 `netpay.mrp` 跳转时间，比较 v0.1.24 基线（约 3179/3495 ms 首帧，实际 netpay 约 1.87–1.95 s / 8.54 s）。
5. **无收益/风险高就回退**：统一用 git reset 到 stable commit `06228af`；所有实验改动不要混入 stable。不要重新启用 JIT cache 或运行中 alias guard（均已证明有害）。

## 7. 运行/验证参考命令

```powershell
Push-Location easy-mrp
python scripts/dev.py test
python scripts/dev.py package aarch64-unknown-linux-gnu
Pop-Location
# Gizlet publish CLI (pinned skill):
$p = '.tools\gizlet-skill\skill-f41f812c2a595bb29c8a15e58f8b48de0805a611\skills\gizlet-dev\scripts\gizlet-publish.py'
python $p status --project 'easy-mrp'
python $p stable --project 'easy-mrp' --build 26
```

- Windows preview: `python scripts/dev.py build`（无 Rust core，UI only）。
- 设备 `192.168.1.7` 通过 Gizlet LAN remote UI；Gizlet 账号 session 在 Edge 中，可能需要重新授权。设备上装 stable 需要先退出 EasyMrp。
- 当前 stable 包 `easymrp-0.1.24.gzl` 是唯一可信发布产物；不要用旧 build 目录的二进制做对比。

## 8. 关键“不要做”

- 不要再次实现/依赖持久化 JIT snapshot（`mythroad/jit_mrp`），已证明无净收益并产生回归。
- 不要拦截 `.easymrp_launch.mrp` 的 `my_open`/`my_getLen` 返回 0（v0.1.12 回归，已回退）。
- 不要把 `enable_cycle_counting=false` 或 `detect_misaligned...=0` 作为默认性能修复（A/B 实测无收益/更慢）。
- 不要无条件用 `arm_runtime_add_code_hook` 覆盖 `0x92C6C` 而不模拟原函数入口；否则 JIT 跳过真实解压逻辑，所有 MRP 资源读取会破坏。
