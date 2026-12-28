#include "webdav_https_trust_ffmpeg.h"
#include <cassert>
#include <iostream>
int main()
{
    using namespace vidall::network;
    assert(supportsVerifiedWebDavTls());
    const std::vector<uint8_t> abc{'a','b','c'};
    assert(exactPemSha256(abc,"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    assert(!exactPemSha256(abc,std::string(64,'0')));
    assert(singleCertificatePem("-----BEGIN CERTIFICATE-----\nQUJD\n-----END CERTIFICATE-----\n"));
    assert(!singleCertificatePem("-----BEGIN CERTIFICATE-----\nQUJD\n-----END CERTIFICATE-----\n-----BEGIN CERTIFICATE-----\nQUJD\n-----END CERTIFICATE-----\n"));
    assert(!singleCertificatePem("-----BEGIN PRIVATE KEY-----\nQUJD\n-----END PRIVATE KEY-----\n"));
    std::cout << "PASS actual FFmpeg9/GnuTLS options and exact SHA256 single-PEM gate\n";
}
