# Player 私有 SMB 流

`mpv_stream_cb_add_ro` 仅收到 `vidallsmb://<加载票据>`。登录信息、服务器地址和原始文件名只走 Player 原生桥；库错误原文不转发。HTTP(S)、本地文件及 VidAll 的 `libsmb2.so` HTTP 代理不经过此回调。

`libsmb2-7.0.0.tar.gz` 是 [上游提交 `62a861a`](https://github.com/sahlberg/libsmb2/tree/62a861a043fadb69ee375464efb17e94099f8f76) 的 `git archive --format=tar.gz --prefix=libsmb2/`，源归档 SHA-256 由 CMake 校验。原始许可证随 HAR 一起打包。`build-libsmb2.cmake` 使用 DevEco 对应 SDK 构建可独立替换的 `libvidall_player_smb2.so`；关闭 Kerberos、QUIC 和 RDMA，保留 TCP/NTLM。导出只包含 `vidall_smb2_*`，与 VidAll 代理的 `libsmb2.so` 不互相绑定。常规方式重建：`devecocli build --product default --modules vidall_player@deveco26 --build-mode debug`（本机仅预验证，交付由分支 iMac CI 完成）。

连接和读操作有 8 秒上限，取消检查间隔 25 毫秒。正常关闭最多等待 150 毫秒，取消直接销毁连接。seek 在内存中调整位置，不创建新连接。读取窗口上限 512 KiB 并服从服务器协商的读取上限；它不能代替 NAS、网络和设备上的吞吐实测。DNS worker 只持有待解析主机/端口，最多 4 个；撤销不会等待 libc DNS 返回。当前针对实际文件，不承诺 SMB1、Kerberos、DFS、SMB 播放列表或基于目录的自动外挂扫描。

宿主回归：`VIDALL_SMB_SANITIZERS=1 bash native/tests/smb-stream/run.sh`。`native/tests/smb-stream/loopback.py` 是额外的真实网络验证，只在本机临时端口启动测试共享（Impacket 0.13.0）；用宿主 C++17 编译器将 `loopback.test.cpp` 和 `mpv_smb_stream.cpp` 链接到同版本的宿主 libsmb2，然后依次运行 `loopback.py guest|auth|cancel <可执行文件>`。
