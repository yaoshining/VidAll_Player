#include "webdav_https_trust_ffmpeg.h"
#include <cassert>
#include <iostream>
int main(int argc, char** argv)
{
    using namespace vidall::network;
    const bool requirePatched = !(argc == 2 && std::string_view(argv[1]) == "--unpatched");
    assert(supportsVerifiedWebDavTls() == requirePatched);
    assert(supportsScopedWebDavIgnore() == requirePatched);
    assert(!supportsWebDavDemuxer(WebDavDirectFormat::None));
    assert(supportsWebDavDemuxer(WebDavDirectFormat::Matroska));
    assert(supportsWebDavDemuxer(WebDavDirectFormat::Mov));
    assert(supportsWebDavDemuxer(WebDavDirectFormat::MpegTs));
    const std::vector<uint8_t> abc{'a','b','c'};
    assert(exactPemSha256(abc,"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    assert(!exactPemSha256(abc,std::string(64,'0')));
    assert(singleCertificatePem("-----BEGIN CERTIFICATE-----\nQUJD\n-----END CERTIFICATE-----\n"));
    assert(!singleCertificatePem("-----BEGIN CERTIFICATE-----\nQUJD\n-----END CERTIFICATE-----\n-----BEGIN CERTIFICATE-----\nQUJD\n-----END CERTIFICATE-----\n"));
    assert(!singleCertificatePem("-----BEGIN PRIVATE KEY-----\nQUJD\n-----END PRIVATE KEY-----\n"));
    const std::string fixture="-----BEGIN CERTIFICATE-----\nQUJD\n-----END CERTIFICATE-----\n";
    const std::vector<uint8_t> pem(fixture.begin(),fixture.end());
    constexpr const char* pHash="5211a92ce8cb9f759f2b102dda3bfb7227cae8b90fba1f7893b617a394e25bd1";
    constexpr const char* dHash="b5d4045c3f466fa91fe2cc6abe79232a1a57cdf104f7a26e716e0a1e2789df78";
    assert(matchesApprovedPem(pem,pHash,dHash));
    assert(!matchesApprovedPem(pem,pHash,std::string(64,'0')));
    assert(!matchesApprovedPem(pem,std::string(64,'0'),dHash));
    std::cout << "PASS actual FFmpeg/GnuTLS optional leaf-pin capability and exact PEM/DER SHA256 gates\n";
}
