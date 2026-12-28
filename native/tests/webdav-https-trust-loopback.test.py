#!/usr/bin/env python3
"""真实 FFmpeg TLS 环回正反例；只生成临时证书及静音，不使用用户媒体/证书。"""
import argparse
import http.server
from pathlib import Path
import ssl
import subprocess
import tempfile
import threading
import wave

parser=argparse.ArgumentParser()
parser.add_argument("--ffprobe",required=True,type=Path)
args=parser.parse_args()
ffprobe=args.ffprobe.resolve(strict=True)
with tempfile.TemporaryDirectory(prefix="webdav-tls-") as tmp:
    root=Path(tmp)
    config=root/"openssl.cnf"
    config.write_text("[req]\ndistinguished_name=dn\n[dn]\n")
    for name, common in (("approved","UGREEN"),("other","UGREEN")):
        subprocess.run(["openssl","req","-x509","-newkey","rsa:2048","-nodes","-days","1",
                        "-subj","/CN="+common,"-config",str(config),
                        "-keyout",str(root/(name+".key")),"-out",str(root/(name+".pem"))],
                        check=True,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
    audio=root/"test.wav"
    with wave.open(str(audio),"wb") as f:
        f.setnchannels(1);f.setsampwidth(2);f.setframerate(48000);f.writeframes(bytes(960))
    events={"approved":0,"other":0}
    redirect_target=""
    def make_server(name):
        class Handler(http.server.SimpleHTTPRequestHandler):
            def __init__(self,*a,**kw): super().__init__(*a,directory=str(root),**kw)
            def do_GET(self):
                events[name]+=1
                if self.path=="/redirect":
                    self.send_response(302);self.send_header("Location",redirect_target+"/test.wav");self.end_headers();return
                super().do_GET()
            def log_message(self,*a):pass
        server=http.server.ThreadingHTTPServer(("127.0.0.1",0),Handler)
        ctx=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(root/(name+".pem"),root/(name+".key"))
        server.socket=ctx.wrap_socket(server.socket,server_side=True)
        threading.Thread(target=server.serve_forever,daemon=True).start()
        return server,"https://127.0.0.1:"+str(server.server_port)
    approved,source=make_server("approved")
    other,target=make_server("other")
    redirect_target=source
    def check(label,expected,options,url):
        p=subprocess.run([str(ffprobe),"-v","error","-show_entries","format=duration","-of","csv=p=0",*options,url],
                         text=True,capture_output=True,timeout=15)
        assert (p.returncode==0)==expected,(label,p.stderr)
        print(label,"PASS")
    ca=["-tls_verify","1","-ca_file",str(root/"approved.pem")]
    pinned=ca+["-verifyhost","UGREEN","-max_redirects","0","-protocol_whitelist","https,tls,tcp","-http_proxy",""]
    try:
        check("strict rejects self-signed",False,["-tls_verify","1"],source+"/test.wav")
        check("trusted CA but IP hostname mismatch",False,ca,source+"/test.wav")
        check("approved CA and peer name",True,pinned,source+"/test.wav")
        check("same CN, different certificate rejected",False,pinned,target+"/test.wav")
        # 目标使用同一已信任证书，若重定向限制失效将真实成功；不能以错误证书掩盖限制缺陷。
        check("trusted redirect target works directly",True,pinned,redirect_target+"/test.wav")
        before=events["approved"]
        check("same-origin redirect rejected before second request",False,pinned,source+"/redirect")
        assert events["approved"]==before+1
        check("strict next load remains strict",False,["-tls_verify","1"],source+"/test.wav")
    finally:
        for server in (approved,other):server.shutdown();server.server_close()
