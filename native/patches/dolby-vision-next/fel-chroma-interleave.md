# FEL 软件增强层无损 CbCr 交错（独立候选）

本候选以已交付的同帧 RPU/NLQ、EL 纹理复用、硬件输出观察及 WebDAV TLS 验证为基线，新增第 17 个源码补丁。已发布的旧 SDK 和正式 HAR 记录不改写。

只在精确匹配的 native-endian limited 10-bit planar YUV420 软件增强层、真实有效 NLQ、同样 chroma location/geometry、R16/RG16 无损映射及现有同帧 Lanczos/Hermite 配置下，将两个完整色度分量交错。luma 仍走原路径，所有 U/V 位保留；未知、格式不匹配、直接缓冲/硬件层、精度不等、scratch 忙或分配失败均使用原 planar 路径。失败后的借用 host buffer 隔离到原 GPU 销毁，禁止额外等待和提前释放。本方案不改变 RPU/NLQ 计算、峰值检测、滤波、同步、画质或 4K60。

宿主实际源提取测试覆盖格式、几何、不同 stride、奇数尺寸、位内容、callback/失败和 reset 生命周期；此前固定 libplacebo 软件 Vulkan 输出及同帧峰值/scene metadata 已有逐字节等同性证据，本次必须重新验证 17 补丁应用及上述接口。A 所属项目负责实际 ARM64 构建，B 独立消费核验新 manifest/完整 17 补丁、TLS 与 recovery/HW ABI、实际 packed marker；未得到新 SDK 时独立消费门禁不能通过。C 实机性能与实际质量验证另行批准，不用宿主证明设备速度。
