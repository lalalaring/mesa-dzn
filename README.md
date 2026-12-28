# Mesa dzn backup (WSL2 + Intel Arc / UE5 YYYL workarounds)

Mesa `dzn`（Dozen，Vulkan-on-D3D12）在 WSL2 + Intel Arc B390 上运行 UE5 游戏时的本地修复与实验记录备份。

## 基线

- 上游：Mesa main 快照（`VERSION` = `27.0.0-devel`）
- 原始压缩包 `mesa-main.tar.gz` 的 sha256：`b071fa86221f876e38346baa3cdc9a05c4f513923dd33d5914d137ed1ff9daef`
- 改动 4 个文件，合计 **+528 / -21** 行：

| 文件 | 增加 | 删除 |
|---|---:|---:|
| `src/microsoft/vulkan/dzn_cmd_buffer.c` | 82 | 8 |
| `src/microsoft/vulkan/dzn_device.c` | 19 | 0 |
| `src/microsoft/vulkan/dzn_pipeline.c` | 382 | 13 |
| `src/microsoft/vulkan/dzn_private.h` | 45 | 0 |

- 补丁：`patch/dzn-yyl-workarounds.patch`（相对上面的原始快照，`patch -p1` 或 `git apply`）
- 修改后的完整文件：`src/microsoft/vulkan/`
- 原始未修改文件：`base/src/microsoft/vulkan/`（同一快照，可用于三方合并）；`base/VERSION` 为快照版本号
- 配套 Vulkan 层（非 Mesa 补丁）：`vk_layer/`

## 改动内容

1. **Command allocator 池 / 跳过 Reset**（`dzn_cmd_buffer.c`）
   - `dzn_cmd_buffer_reset()` 跳过 `ID3D12CommandAllocator_Reset`（Intel WSL UMD 在 GMM DestroyPool/Reset 路径崩溃，C1）。
   - `dzn_cmd_buffer_create()/destroy()` 从池中取还 `ID3D12CommandAllocator`，`destroy()` 不直接 Release（推迟到 device destroy）。
2. **device 侧资源与生命周期**（`dzn_device.c` / `dzn_private.h`）
   - `cmdalloc_pool_lock`、`pso_defer_lock`、`pso_cache_lock`、`pipeline_library_lock` 及相应字段。
   - device 创建时初始化，销毁时 finish。
3. **PSO 延迟释放 + 缓存实验 + 计时**（`dzn_pipeline.c`）
   - `ID3D12PipelineState_Release` 延迟到 device destroy（`dzn_device_defer_pso_release()` / `dzn_device_pso_release_finish()`）。
   - `YYL_DZN_TIMING=1` 时输出 `[dzn-timing] gfx-create / compute-create / gfx-variant` 耗时。
   - 进程内 compute PSO 复用缓存（键 = pipeline_hash + flags + root sig）；实测 0 命中（UE 同进程内不会重复创建同一 PSO），无性能收益。
   - `ID3D12PipelineLibrary1` 跨进程 PSO 缓存实验（`YYL_DZN_PSO_LIBRARY=<file>` 开启，默认关闭）：`StorePipeline` / `Serialize` 成功，但 Intel WSL UMD 在 `LoadPipeline` 反序列化时 SIGSEGV，当前不可用。
   - 诊断：图形管线创建失败日志；`spirv_to_nir` 失败时把 SPIR-V 转储到 `/tmp/dzn_failed_stage.spv`。
4. **Vulkan 层**（`vk_layer/`，`VK_LAYER_YYYL_BYPASS`）
   - `YYL_LAYER_HIDE_BDA=1`：隐藏 `VK_KHR_buffer_device_address` / `VK_EXT_buffer_device_address`，避免 `vkBindBufferMemory2` 的 `VK_ERROR_OUT_OF_HOST_MEMORY`（dzn `CreatePlacedResource` 失败）。
   - `YYL_LAYER_RESET=1`：`vkCmdResetQueryPool` 空操作，避开 `CopyBufferRegion` 空指针。
   - `YYL_LAYER_MEM`：未使用（0）。

## 构建

```bash
meson setup /home/lalalaring/mesa-main-build /home/lalalaring/mesa-main \
  -Dvulkan-drivers=microsoft-experimental -Dplatforms=x11,wayland -Dllvm=disabled
ninja -C /home/lalalaring/mesa-main-build -j4
# ICD JSON: /home/lalalaring/mesa-main-build/src/microsoft/vulkan/dzn_devenv_icd.x86_64.json
```

## 运行环境（WSL2）

```bash
export VK_LAYER_PATH=/home/lalalaring/vk_layer
export VK_INSTANCE_LAYERS=VK_LAYER_YYYL_BYPASS
export YYL_LAYER_RESET=1
export YYL_LAYER_HIDE_BDA=1
export VK_DRIVER_FILES=/home/lalalaring/mesa-main-build/src/microsoft/vulkan/dzn_devenv_icd.x86_64.json
# 可选：YYL_DZN_TIMING=1
./YYYL.sh -log -SkipVulkanProfileCheck
```

## 已知限制与实验结论

- `vkDestroyDevice` 仍会在 Intel UMD 的 `dzn_device_cmdalloc_pool_finish`（GMM teardown）中崩溃；运行时已稳定，缓存/PSO 文件在崩溃前已保存。
- 游戏开启 `r.PSOPrecaching=1` 会在启动预缓存时创建一个使用 `SPV_EXT_shader_viewport_index_layer`（`Layer` 内建，SPIR-V capability 5254）的 vertex-only 图形管线；dzn 目前 `shaderOutputLayer` / `shaderOutputViewportIndex` 为 false，`spirv_to_nir` 返回 `VK_ERROR_UNKNOWN`（-13），UE 判为 fatal。因此保持 `r.PSOPrecaching=0`。
- `ID3D12PipelineLibrary1::LoadPipeline` 跨进程崩溃（Intel WSL UMD），D3D12 PSO 无法用 Pipeline Library 持久化。
- 可行的全局 PSO 缓存走 UE 自己的 `FPipelineFileCache`：
  - `r.Vulkan.EnablePSOFileCacheWhenPrecachingActive=1` + `Content/PipelineCaches/Linux/YYYL_SF_VULKAN_SM5.stable.upipelinecache`（录制 360 条，启动预编译约 3 秒，25 秒内 compute hitch 101→1、总 hitch 200→100）；
  - 或 `r.ShaderPipelineCache.SaveUserCache=1`，运行时自动生成 `Saved/YYYL_SF_VULKAN_SM5.upipelinecache` 并在下次启动加载（346 条，启动预编译约 3 秒，第二次启动 hitch 200→50）。
- 录制用 `-logpso` 生成 `Saved/CollectedPSOs/*.rec.upipelinecache`；同构建下可直接改名为 `stable.upipelinecache` 放入 `Content/PipelineCaches/Linux/`。
