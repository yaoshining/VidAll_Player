#include "webdav_https_trust.h"
#include <cassert>
#include <iostream>
using namespace vidall::network;
int main()
{
    const std::string sha(64,'a'), der(64,'b'), origin="https://192.168.3.2:5006";
    const std::string uri=origin+"/Series/Test%20%E4%B8%AD.mkv";
    const std::string pem="/data/storage/el2/base/haps/entry/files/vidall-webdav-trust/"+sha+".pem";
    WebDavTrustOptions out;
    assert(makeWebDavTrustOptions("https://public.example/movie.mkv","","","","","","",out) && !out.enabled && out.fileOptions.empty());
    assert(makeWebDavTrustOptions(uri,origin,pem,sha,der,"UGREEN","Authorization: Basic fixture",out) && out.enabled);
    const std::string nested="verifyhost=UGREEN,vidall_peer_cert_sha256="+der+",max_redirects=0,protocol_whitelist=%13%https,tls,tcp,http_proxy=";
    assert(out.fileOptions.find("tls-verify=yes")!=std::string::npos);
    assert(out.fileOptions.find("tls-ca-file="+quotedOption(pem))!=std::string::npos);
    assert(out.fileOptions.find("stream-lavf-o="+quotedOption(nested))!=std::string::npos);
    assert(out.fileOptions.find("demuxer-lavf-format=matroska,access-references=no")!=std::string::npos);
    assert(out.fileOptions.find("load-unsafe-playlists=no")!=std::string::npos && out.fileOptions.find("autoload-files=no")!=std::string::npos);
    assert(out.fileOptions.find("tls-verify=no")==std::string::npos && out.fileOptions.find("Basic fixture")==std::string::npos);
    assert(directMatroskaHttps("https://10.1.2.3/a.MKV","https://10.1.2.3:443"));
    assert(!directMatroskaHttps("https://192.168.3.2:5007/a.mkv",origin));
    for (const auto* bad : {"http://192.168.3.2:5006/a.mkv","https://public.example/a.mkv",
         "https://192.168.3.2:5006@other.example/a.mkv","https://192.168.3.02:5006/a.mkv",
         "https://192.168.3.2:5006/a.m3u8","https://192.168.3.2:5006/a.mkv?url=https://x",
         "https://192.168.3.2:5006/a%2fb.mkv","https://192.168.3.2:5006/a%0Ab.mkv",
         "https://192.168.3.2:5006/a%ZZ.mkv"}) assert(!directMatroskaHttps(bad,origin));
    assert(!directMatroskaHttps("https://127.0.0.1/a.mkv","https://127.0.0.1"));
    assert(!makeWebDavTrustOptions(uri,origin,"/tmp/forged.pem",sha,der,"UGREEN","",out));
    assert(!makeWebDavTrustOptions(uri,origin,pem,sha,der,"UGREEN,verify=0","",out));
    assert(!makeWebDavTrustOptions(uri,origin,pem,sha,der,"UGREEN","Host: other.host",out));
    assert(!makeWebDavTrustOptions(uri,origin,pem,sha,der,"UGREEN","Authorization: a\r\nHost: b",out));
    assert(!makeWebDavTrustOptions(uri,origin,pem,sha,der,"UGREEN","Authorization: a,Host: b",out));
    assert(!makeWebDavTrustOptions(uri,origin,pem,sha,der,"","",out));
    assert(!makeWebDavTrustOptions(uri,origin,pem,sha,"","UGREEN","",out));
    assert(!makeWebDavTrustOptions(uri,origin,pem,sha,"BAD","UGREEN","",out));
    assert(validPemPath("/data/storage/el2/base/files/vidall-webdav-trust/"+sha+".pem",sha));
    assert(!validPemPath("/data/storage/el2/base/haps/../files/vidall-webdav-trust/"+sha+".pem",sha));
    assert(!safeTrustedPlaybackProperty("tls-verify")&&!safeTrustedPlaybackProperty("file-local-options/tls-verify")&&
           !safeTrustedPlaybackProperty("stream-lavf-o")&&!safeTrustedPlaybackProperty("external-files")&&!safeTrustedPlaybackProperty("af"));
    assert(safeTrustedPlaybackProperty("keepaspect")&&safeTrustedPlaybackProperty("sub-visibility")&&safeTrustedPlaybackProperty("hr-seek"));
    std::cout << "PASS exact direct origin, immutable PEM path, per-load option and control restrictions\n";
}
