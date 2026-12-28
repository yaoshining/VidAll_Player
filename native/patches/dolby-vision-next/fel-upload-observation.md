# 候选诊断：按阶段观测软件增强层上传调用（显式开启）

此诊断补丁位于 MEL 无用上传保护之后，不改变现有上传、映射、纹理销毁、回调所有权及 direct-buffer 等待调用。BL 上传传入空诊断指针，只统计软件 EL。不会新增 GPU 同步，也不改变着色器、峰值检测、采样、纹理池或公共 ABI。

`VIDALL_PERF_V3 stage=software-el-upload` 复用显式 `vidall-perf-observation` 开关，沿用原有检查点、reset、destroy 输出 VO 生命周期累计值，并在队列销毁后汇总最终状态。不要将累计快照或嵌套 CPU 区间直接相加。

- logical/stride 字节数表示尝试读取的源数据跨度，不是实际总线流量。
- EL frame wall 外层耗时包含 plane upload 调用和已有 direct-buffer 轮询；`queue_update` 还包含其他映射和淘汰工作。
- 纹理句柄变化是实际 API 对象身份的观察，不等于已测量的驱动分配或复用。destroy 耗时是现有 API 调用区间，不是 GPU 最终释放时间。
- 回调计数表示请求异步回调，不表示回调已完成。现有 `pl_upload_plane` API 无 GPU timer 参数，故明确声明 GPU 上传完成时间不可观测；进一步分配器及完成观测须独立取证。

默认关闭，不逐平面记录日志，不输出媒体标识或地址。
