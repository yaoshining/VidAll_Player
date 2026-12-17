"""用本地临时共享测试真正的 NTLM/匿名读与无响应连接取消。不会连接 NAS。"""
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import threading

from impacket.ntlm import compute_lmhash, compute_nthash
from impacket.smbserver import SimpleSMBServer

mode, executable = sys.argv[1:]
if mode == 'cancel':
    with socket.create_server(('127.0.0.1', 0)) as listener:
        subprocess.run([executable, mode, str(listener.getsockname()[1])], check=True, timeout=10)
else:
    with tempfile.TemporaryDirectory() as tmp:
        (Path(tmp) / '中文 #+%.mkv').write_bytes((bytes(range(127)) * 16000)[:2000000])
        server = SimpleSMBServer(listenAddress='127.0.0.1', listenPort=0)
        server.setSMB2Support(True)
        server.addShare('share', tmp, readOnly='yes')
        if mode == 'auth':
            password = 'fixture:pass'
            server.addCredential('smb-test', 0, compute_lmhash(password), compute_nthash(password))
        threading.Thread(target=server.start, daemon=True).start()
        subprocess.run([executable, mode, str(server.getServer().server_address[1])], check=True, timeout=60)
