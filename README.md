# Mesa dzn backup (WSL2 + Intel Arc / UE5 workarounds)

Mesa `dzn`（Dozen，Vulkan-on-D3D12）在 WSL2 + Intel Arc B390 上运行 UE5 游戏时的本地修复、性能实验与 x86sim 补丁移植备份。

## 基线

- 上游：Mesa main 快照，`VERSION` = `27.0.0-devel`
- 原始压缩包 `mesa-main.tar.gz` 的 sha256：`b071fa86221f876e38346baa3cdc9a05c4f513923dd33d5914d137ed1ff9daef`
- 改动 **5 个文件，+693 / -29 行**：

| 文件 | 增加 | 删除 |
|---|---:|---:|
| `src/microsoft/vulkan/dzn_cmd_buffer.c` | 82 | 8 |
| `src/microsoft/vulkan/dzn_device.c` | 90 | 1 |
| `src/microsoft/vulkan/dzn_pipeline.c` | 472 | 19 |
| `src/microsoft/vulkan/dzn_private.h` | 48 | 0 |
| `src/microsoft/vulkan/dzn_descriptor_set.c` | 1 | 1 |

- 补丁：`patch/dzn-yyl-workarounds.patch`（相对上面的原始快照，`patch -p1` 或 `git apply`）
- 修改后的完整文件：`src/microsoft/vulkan/`
- 原始未修改文件：`base/src/microsoft/vulkan/`（同一快照，可用于三方合并）；`base/VERSION` 为快照版本号
- 配套 Vulkan 层（非 Mesa 补丁）：`vk_layer/`

## 改动内容

1. **WSL / Intel UMD 绕过**（`dzn_cmd_buffer.c`、`dzn_device.c`、`dzn_pipeline.c`、`dzn_private.h`）
   - `dzn_cmd_buffer_reset()` 跳过 `ID3D12CommandAllocator_Reset`（GMM Reset 路径崩溃，C1）。
   - command allocator 池：创建时取、destroy 时归还，不直接 Release；`ID3D12PipelineState` 的 Release 也延迟到 device destroy（`dzn_device_defer_pso_release` / `dzn_device_pso_release_finish`）。
   - `YYL_DZN_TIMING=1` 输出 `[dzn-timing] gfx-create / compute-create / gfx-variant` 耗时，以及 `[dzn-queue] waits/exec/rest/total` 提交耗时。
   - 诊断：图形管线创建失败日志；`spirv_to_nir` 失败时把失败的 SPIR-V 转储到 `/tmp/dzn_failed_stage.spv`。
   - 进程内 compute PSO 复用缓存（键 = pipeline_hash + flags + root sig）；实测 0 命中（UE 同进程内不重复创建），保留但无收益。

2. **移植 x86sim/mesa 的 D3D12 PSO 磁盘缓存**（来自 x86sim/mesa 分支，作者 designgears）
   - `0f25e27` "dzn: keep the driver's compiled pipeline states on disk"：新增 `dzn_pipeline_create_pso()`。用 BLAKE3 对 pipeline stream 的每个 subobject 内容做 key（shader bytecode、input elements + semantic names、view instance locations、root signature 序列化 hash 等；未知/重复 subobject 不缓存）。miss 时 `CreatePipelineState` 后用 `ID3D12PipelineState::GetCachedBlob()` 取驱动 blob 写入 Mesa `disk_cache`（命名空间 `dzn`，cache id = pipeline_cache_uuid + device_uuid）；hit 时追加 `CACHED_PSO` subobject 直接加载驱动 blob；blob 被 D3D12 拒绝则删除并重编。
   - `1259933`：NVIDIA WSL 驱动在 `GetCachedBlob` 上 double free，因此 NV 卡默认关闭；`DZN_PSO_CACHE=0/1` 覆盖，`DZN_PSO_CACHE_LOG=1` 打印 hit/compile/refused。
   - `5c0e2b2`：开启 PSO 缓存时调用 `ID3D12Device6::SetBackgroundProcessingMode(DISABLE_BACKGROUND_WORK, COMMIT_RESULTS)`，关闭 Intel 驱动“先快速编译、4 线程后台再优化”的行为，使缓存下来的就是优化版 blob。
   - 旧的自建 `ID3D12PipelineLibrary` 持久化实验（`LoadPipeline` 在 Intel UMD 反序列化时崩溃）已删除，由上面的磁盘缓存替代。

3. **Vulkan 层**（`vk_layer/`，`VK_LAYER_YYYL_BYPASS`）
   - `YYL_LAYER_HIDE_BDA=1`：隐藏 `VK_KHR_buffer_device_address` / `VK_EXT_buffer_device_address`，避免 `vkBindBufferMemory2` 的 `VK_ERROR_OUT_OF_HOST_MEMORY`。
   - `YYL_LAYER_RESET=1`：`vkCmdResetQueryPool` 空操作，避开 `CopyBufferRegion` 空指针。
   - `YYL_LAYER_MEM`：未使用（0）。

## 构建

```bash
meson setup /home/lalalaring/mesa-main-build /home/lalalaring/mesa-main \
  -Dvulkan-drivers=microsoft-experimental -Dplatforms=x11,wayland -Dllvm=disabled
ninja -C /home/lalalaring/mesa-main-build -j4
# ICD: /home/lalalaring/mesa-main-build/src/microsoft/vulkan/dzn_devenv_icd.x86_64.json
```

## 运行环境（WSL2）

```bash
export VK_LAYER_PATH=/home/lalalaring/vk_layer
export VK_INSTANCE_LAYERS=VK_LAYER_YYYL_BYPASS
export YYL_LAYER_RESET=1
export YYL_LAYER_HIDE_BDA=1
export YYL_LAYER_MEM=0
export VK_DRIVER_FILES=/home/lalalaring/mesa-main-build/src/microsoft/vulkan/dzn_devenv_icd.x86_64.json
# 可选：DZN_PSO_CACHE=0/1（默认 Intel 启用）、DZN_PSO_CACHE_LOG=1、YYL_DZN_TIMING=1
./YYYL.sh -log -SkipVulkanProfileCheck
```

Engine.ini 必须包含（`/home/lalalaring/Linux/YYYL/Saved/Config/Linux/Engine.ini`，引擎每次运行后会清空该文件）：

```ini
[SystemSettings]
r.Vulkan.EnablePSOFileCacheWhenPrecachingActive=1
r.WarnOfBadDrivers=0
```

可选（把 vkQueueSubmit 次数从 138–258/s 降到 ~34/s，已验证）：
`r.Vulkan.RHIThread=1` + `r.Vulkan.UseMinimalSubmits=1`（`UseMinimalSubmits()` 需要单队列族 + 单 RHI 线程 + 无 submission/interrupt 线程）。`r.PSOPrecaching` 保持 0：开 1 会在启动时预缓存使用 `SPV_EXT_shader_viewport_index_layer`（`Layer` 内建、capability 5254）的 vertex-only 管线，dzn 的 `shaderOutputLayer`/`shaderOutputViewportIndex` 为 false，最终 `VK_ERROR_UNKNOWN`（-13）退出。

## 实测结论（Intel Arc B390 / WSL2）

- **PSO 磁盘缓存**：首次（空缓存）353 次编译、20.5 s 编译总耗时（线程和），179 次命中；热启动 541 次命中、1 次编译（0.1 s），0 refused。UE 的 360 条 upipelinecache 启动预编译实际耗时从 5.31 s（冷）降到 2.40 s（热）。
- **最小提交**：`r.Vulkan.RHIThread=1` + `r.Vulkan.UseMinimalSubmits=1` 下 vkQueueSubmit 约 34 次/秒（此前 138–258 次/秒），平均 2.64 command buffers/次。
- **长跑真实 FPS**（热 PSO 缓存 + 最小提交，150 s 运行，帧号有效区间 119.5 s）：平均 **6.33 fps**，10 秒窗口按时间加权平均约 5.9–6.5 fps，中位窗口 **5.91 fps**，窗口范围 3.6–10.6 fps；无 PSO hitch 日志。
- **退出**：SIGTERM 后仍在 Intel UMD teardown（`dzn_device_cmdalloc_pool_finish` / GMM）崩溃，属已知现象；PSO 缓存/录制文件在此之前已落盘。

## 已知限制

- `vkDestroyDevice` 仍会在 `dzn_device_cmdalloc_pool_finish` 崩溃（发生在缓存保存之后）。
- `r.PSOPrecaching=1` 在当前 dzn 下会因 `SPV_EXT_shader_viewport_index_layer`/`Layer` 启动崩溃，保持 `r.PSOPrecaching=0`。
- `DZN_PSO_CACHE` 默认在 NVIDIA 上关闭（`GetCachedBlob` double free）；Intel 上默认开启。PSO 缓存按 Mesa pipeline cache UUID + 设备 UUID 分命名空间，**每次重建 dzn 后需要先跑一次预热**才能变热。
- 缓存文件位于 `~/.cache/mesa_shader_cache`（Mesa `disk_cache`，命名空间 `dzn`）。

## 参考

- x86sim/mesa: https://github.com/x86sim/mesa （分支 `x86sim`，补丁作者 designgears）
  - `0f25e27` dzn: keep the driver's compiled pipeline states on disk
  - `1259933` dzn: no pipeline-state disk cache on NVIDIA unless asked for
  - `5c0e2b2` dzn: no background compiles by the D3D12 driver
