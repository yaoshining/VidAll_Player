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
    assert(out.fileOptions.find("demuxer-lavf-format=matroska,demuxer-lavf-o=,access-references=no")!=std::string::npos);
    assert(out.fileOptions.find("load-unsafe-playlists=no")!=std::string::npos && out.fileOptions.find("autoload-files=no")!=std::string::npos);
    assert(out.fileOptions.find("tls-verify=no")==std::string::npos && out.fileOptions.find("Basic fixture")==std::string::npos);
    assert(directWebDavHttpsFormat("https://10.1.2.3/a.MKV","https://10.1.2.3:443") == WebDavDirectFormat::Matroska);
    assert(directWebDavHttpsFormat("https://192.168.3.2:5007/a.mkv",origin) == WebDavDirectFormat::None);
    for (const auto* bad : {"http://192.168.3.2:5006/a.mkv","https://public.example/a.mkv",
         "https://192.168.3.2:5006@other.example/a.mkv","https://192.168.3.02:5006/a.mkv",
         "https://192.168.3.2:5006/a.m3u8","https://192.168.3.2:5006/a.mkv?url=https://x",
         "https://192.168.3.2:5006/a%2fb.mkv","https://192.168.3.2:5006/a%0Ab.mkv",
         "https://192.168.3.2:5006/a%ZZ.mkv"}) assert(directWebDavHttpsFormat(bad,origin) == WebDavDirectFormat::None);
    assert(directWebDavHttpsFormat("https://127.0.0.1/a.mkv","https://127.0.0.1") == WebDavDirectFormat::None);
    for (const auto* ext : {".mp4", ".MOV", ".ts"}) {
        const std::string file = origin + "/Series/example" + ext;
        const auto format = std::string(ext) == ".ts" ? WebDavDirectFormat::MpegTs : WebDavDirectFormat::Mov;
        assert(directWebDavHttpsFormat(file,origin) == format);
        assert(makeWebDavTrustOptions(file,origin,pem,sha,der,"UGREEN","",out) && out.enabled && out.format==format);
        assert(out.fileOptions.find("demuxer-lavf-format="+std::string(directDemuxerName(format)))!=std::string::npos);
        assert(out.fileOptions.find("stream-lavf-o="+quotedOption(nested))!=std::string::npos);
        assert(out.fileOptions.find("access-references=no")!=std::string::npos);
        const std::string drefs = format==WebDavDirectFormat::Mov ? quotedOption("enable_drefs=0,use_absolute_path=0") : "";
        assert(out.fileOptions.find("demuxer-lavf-o="+drefs+",access-references=no")!=std::string::npos);
    }
    for(const auto* suffix:{"/file.mpd","/file.m3u8","/file.m2ts","/file.mkv.m3u","/.mov","/file.mp4?x=1","/file.ts#fragment","/file%2f.mp4"})
        assert(directWebDavHttpsFormat(origin+suffix,origin)==WebDavDirectFormat::None);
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
           !safeTrustedPlaybackProperty("stream-lavf-o")&&!safeTrustedPlaybackProperty("demuxer-lavf-o")&&!safeTrustedPlaybackProperty("external-files")&&!safeTrustedPlaybackProperty("af"));
    assert(safeTrustedPlaybackProperty("keepaspect")&&safeTrustedPlaybackProperty("sub-visibility")&&safeTrustedPlaybackProperty("hr-seek"));
    // Explicit exception has separate scoped option; never inherits leaf pin or ordinary load.
    for (const char* ext : {".mkv", ".mp4", ".MOV", ".ts"}) {
        const std::string media = origin + "/Series/example" + ext;
        assert(makeWebDavIgnoreOptions(media,"ignore_certificate",origin,"Authorization: Basic fixture",out));
        assert(out.enabled && out.ignoreCertificate);
        const std::string options = "vidall_https_ignore_origin="+origin+",tls_verify=0,max_redirects=0,protocol_whitelist=%13%https,tls,tcp,http_proxy=";
        assert(out.fileOptions.find("tls-verify=no")!=std::string::npos);
        assert(out.fileOptions.find("tls-ca-file=,tls-cert-file=,tls-key-file=")!=std::string::npos);
        assert(out.fileOptions.find("stream-lavf-o="+quotedOption(options))!=std::string::npos);
        assert(out.fileOptions.find("vidall_peer_cert_sha256")==std::string::npos);
        assert(out.fileOptions.find("access-references=no")!=std::string::npos);
        assert(out.fileOptions.find("external-files=,audio-files=,sub-files=")!=std::string::npos);
        assert(out.fileOptions.find("Basic fixture")==std::string::npos);
        if (out.format==WebDavDirectFormat::Mov)
            assert(out.fileOptions.find(quotedOption("enable_drefs=0,use_absolute_path=0"))!=std::string::npos);
    }
    assert(makeWebDavIgnoreOptions("https://10.1.2.3/a.mkv","ignore_certificate","https://10.1.2.3","",out));
    assert(out.fileOptions.find("vidall_https_ignore_origin=https://10.1.2.3:443")!=std::string::npos);
    for (const char* bad : {"http://192.168.3.2:5006/a.mkv","https://192.168.3.2:5007/a.mkv",
            "https://192.168.3.2:5006/a.mpd","https://192.168.3.2:5006/a.ts?x=1",
            "https://192.168.3.2:5006@other/a.mkv","https://192.168.3.2:5006/a%2f.mkv"})
        assert(!makeWebDavIgnoreOptions(bad,"ignore_certificate",origin,"",out) && !out.enabled);
    assert(!makeWebDavIgnoreOptions(uri,"",origin,"",out));
    assert(!makeWebDavIgnoreOptions(uri,"remember_leaf",origin,"",out));
    assert(!makeWebDavIgnoreOptions(uri,"ignore_certificate",origin,"Host: other.test",out));
    assert(!makeWebDavIgnoreOptions(uri,"ignore_certificate",origin,"Authorization: a\r\nHost: b",out));
    assert(makeWebDavTrustOptions(uri,origin,pem,sha,der,"UGREEN","",out) && !out.ignoreCertificate);
    assert(out.fileOptions.find("tls-verify=no")==std::string::npos);
    assert(makeWebDavTrustOptions("https://public.example/movie.mkv","","","","","","",out) && !out.enabled && out.fileOptions.empty());
    std::cout << "PASS exact direct origin, immutable PEM path, scoped exception and per-load control restrictions\n";
}
