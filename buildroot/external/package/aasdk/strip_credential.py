#!/usr/bin/env python3
"""Remove aasdk's embedded head-unit certificate and key from Cryptor.cpp, and the
CMakeLists.txt rules that install the cert/ copies (deleted by the package) to /etc/aasdk.

    strip_credential.py src/Messenger/Cryptor.cpp CMakeLists.txt


The two static strings Cryptor::cCertificate and Cryptor::cPrivateKey are redefined empty,
and Cryptor::init() reads both from one PEM file at run time instead: $AASDK_CREDENTIAL, or
/mnt/sd/aa/head_unit.pem. OpenSSL's PEM readers skip to the block they want, so one file
holding the certificate and the key serves both calls.

Fails loudly if the source no longer looks as expected, so an upstream change can't
silently leave the embedded material in the build.
"""
import re
import sys

path = sys.argv[1]
src = open(path, encoding="utf-8").read()

definitions = re.compile(
    r'const std::string Cryptor::cCertificate = ".*?-----END RSA PRIVATE KEY-----\\n";\n',
    re.S)
if len(definitions.findall(src)) != 1:
    sys.exit("strip_credential: embedded credential block not found exactly once")
src = definitions.sub(
    'const std::string Cryptor::cCertificate;\n'
    '    const std::string Cryptor::cPrivateKey;\n', src)

loader = '''
namespace {
  // gt-display: the head-unit credential is not compiled in; read it when TLS starts.
  std::string loadHeadUnitCredential() {
    const char *path = std::getenv("AASDK_CREDENTIAL");
    if (path == nullptr || *path == '\\0') {
      path = "/mnt/sd/aa/head_unit.pem";
    }
    std::ifstream in(path, std::ios::binary);
    std::stringstream pem;
    pem << in.rdbuf();
    return pem.str();
  }
}
'''
anchor = '#include <aasdk/Messenger/Cryptor.hpp>\n'
if src.count(anchor) != 1:
    sys.exit("strip_credential: include anchor not found")
src = src.replace(anchor, '#include <cstdlib>\n#include <fstream>\n#include <sstream>\n'
                  + anchor + loader, 1)

for old in ('readCertificate(cCertificate)', 'readPrivateKey(cPrivateKey)'):
    if src.count(old) != 1:
        sys.exit("strip_credential: call %s not found" % old)
src = src.replace('readCertificate(cCertificate)', 'readCertificate(loadHeadUnitCredential())')
src = src.replace('readPrivateKey(cPrivateKey)', 'readPrivateKey(loadHeadUnitCredential())')

if "PRIVATE KEY-----" in src or "BEGIN CERTIFICATE" in src:
    sys.exit("strip_credential: PEM material still present")
open(path, "w", encoding="utf-8").write(src)
print("strip_credential: embedded credential removed from", path)

cmake = sys.argv[2]
txt = open(cmake, encoding="utf-8").read()
install = re.compile(r'# Install SSL certificate and key files\n.*?\]\] COMPONENT runtime\)\n', re.S)
if len(install.findall(txt)) != 1:
    sys.exit("strip_credential: cert install rules not found exactly once in CMakeLists.txt")
txt = install.sub('# (gt-display: no head-unit certificate or key is installed)\n', txt)
if "cert/headunit" in txt:
    sys.exit("strip_credential: CMakeLists.txt still refers to cert/")
open(cmake, "w", encoding="utf-8").write(txt)
print("strip_credential: cert install rules removed from", cmake)
