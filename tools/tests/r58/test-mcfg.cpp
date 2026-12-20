// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "PlrMcfgReadOnly.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#ifdef __APPLE__
#include <CommonCrypto/CommonDigest.h>
#else
#include <openssl/sha.h>
#endif

using namespace plrmcfg;
using Bytes = std::vector<uint8_t>;
static unsigned tests;
#define CHECK(expr) do { ++tests; if (!(expr)) { std::fprintf(stderr, "MCFG check failed on line %d\n", __LINE__); std::exit(1); } } while (0)

static bool hash(const uint8_t *p, size_t n, uint8_t *d) {
#ifdef __APPLE__
    return n <= UINT32_MAX && CC_SHA256(p, static_cast<CC_LONG>(n), d) == d;
#else
    return SHA256(p, n, d) == d;
#endif
}
static std::string path(unsigned i) { return std::string(kRoot) + kFiles[i].relative; }
static Bytes rrq(const std::string &file, const std::vector<std::string> &options = {},
                 const std::string &mode = "octet") {
    Bytes result{0, 1};
    auto add = [&](const std::string &s) {
        result.insert(result.end(), s.begin(), s.end());
        result.push_back(0);
    };
    add(file);
    add(mode);
    for (const auto &s : options) add(s);
    return result;
}
static Plan accepted(const Bytes &request) {
    Plan plan{};
    CHECK(parse(request.data(), request.size(), plan) == Status::Ok);
    return plan;
}
static void denied(const Bytes &request) {
    Plan plan{1, 2, 3, 4, 5, 6};
    CHECK(parse(request.data(), request.size(), plan) != Status::Ok);
    CHECK(!(plan.bytes | plan.offset | plan.file | plan.block | plan.options | plan.timeoutMs));
}
static void checkPolicy() {
    Plan plan{};
    const auto normal = rrq(path(0));
    CHECK(parse(nullptr, 20, plan) == Status::Malformed);
    CHECK(parse(normal.data(), SIZE_MAX, plan) == Status::Malformed);
    for (unsigned i = 0; i < kCount; ++i) {
        Bytes q = rrq(path(i));
        plan = accepted(q);
        CHECK(plan.file == i && !plan.offset && plan.bytes == kFiles[i].bytes && plan.block == 512);
        for (size_t n = 0; n < q.size(); ++n) CHECK(parse(q.data(), n, plan) != Status::Ok);
        for (size_t j = 2; j < path(i).size() + 2; ++j) {
            auto b = q;
            b[j] ^= 0x80;
            denied(b);
        }
        q[1] = 2;
        denied(q);
        q[0] = 1; q[1] = 0;
        denied(q);
        q[0] = 1; q[1] = 1;
        denied(q);
        q = rrq(path(i));
        q.push_back(0);
        denied(q);
    }
    for (const char *name : {"", ".", "..", "../mcfg_hw/mbn_hw.txt", "mbn_sw.txt/..", "/mbn_sw.txt",
                              "mbn_sw.txt.", "MBN_SW.TXT", "%2e%2e/mbn_sw.txt", "mbn_sw.txt?query",
                              "mbn_sw.txt ", "mbn_sw.dig", "oem_sw_lab.txt", "sw_configs_info",
                              "generic/China/CMCC/Commercial/Volte_OpenMkt/mcfg_sw.mbn"}) {
        denied(rrq(std::string(kRoot) + name));
    }
    for (const char *name : {"/readwrite/mcfg.tmp", "/readonly/firmware/image/modem.mdt",
                              "/readonly/vendor/firmware_mnt/image/modem_pr/mcfg/configs/mcfg_sw/mbn_sw.txt",
                              "/readonly/firmware/image/modem_pr/mcfg/configs/mcfg_hw/mbn_hw.txt",
                              "/readonly/firmware/image/modem_pr/mcfg/configs/mcfg_sw\\mbn_sw.txt",
                              "/lib/firmware/modem.mdt"}) denied(rrq(name));
    denied(rrq(path(0) + std::string("\0tail", 5)));
    denied(rrq(std::string(511, 'a')));
    denied(rrq(path(0), {}, "netascii"));
    denied(rrq(path(0), {}, ""));
    const auto good = accepted(rrq(path(2), {"blksize", "7680", "timeoutms", "1000", "wsize", "10",
                                             "tsize", "0", "rsize", "52", "seek", "1"}, "OCTET"));
    CHECK(good.block == 4000 && good.timeoutMs == 1000 && good.options == 63 &&
          good.bytes == 52 && good.offset == 1);
    CHECK(accepted(rrq(path(0), {"seek", "25230"})).bytes == 1);
    CHECK(accepted(rrq(path(0), {"rsize", "25231", "blksize", "8"})).block == 8);
    for (const auto &opts : std::vector<std::vector<std::string>>{
        {"seek", "25231"}, {"seek", "25230", "rsize", "2"}, {"rsize", "0"}, {"rsize", "25232"},
        {"seek", "1", "SEEK", "1"}, {"seek", "-1"}, {"seek", "0x10"}, {"seek", "4294967296"},
        {"seek", "4294967295"}, {"blksize", "7"}, {"blksize", "65465"}, {"wsize", "0"},
        {"tsize", "1"}, {"timeoutms", "60001"}, {"timeoutms", "0"}, {"unknown", "0"},
        {"rsize", ""}, {"seek"}, {"", "1"}}) denied(rrq(path(0), opts));
    Field span{};
    CHECK(checkedSpan(good, nullptr, 0, hash, span) == Status::Integrity && !span.p);
}
static void checkReal() {
    for (unsigned i = 0; i < kCount; ++i) {
        Bytes file(kFiles[i].bytes);
        CHECK(std::fread(file.data(), 1, file.size(), stdin) == file.size());
        Plan plan = accepted(rrq(path(i)));
        Field span{};
        CHECK(checkedSpan(plan, file.data(), file.size(), hash, span) == Status::Ok);
        CHECK(span.n == file.size() && span.p == file.data());
        plan = accepted(rrq(path(i), {"seek", std::to_string(file.size() - 1), "rsize", "1"}));
        CHECK(checkedSpan(plan, file.data(), file.size(), hash, span) == Status::Ok);
        CHECK(span.n == 1 && span.p == file.data() + file.size() - 1);
        CHECK(checkedSpan(plan, file.data(), file.size() - 1, hash, span) == Status::Integrity && !span.n);
        CHECK(checkedSpan(plan, file.data(), file.size(), nullptr, span) == Status::Integrity && !span.p);
        file[0] ^= 1;
        CHECK(checkedSpan(plan, file.data(), file.size(), hash, span) == Status::Integrity && !span.p);
        file[0] ^= 1;
        plan.bytes++;
        CHECK(checkedSpan(plan, file.data(), file.size(), hash, span) == Status::Range && !span.p);
        plan.file = UINT32_MAX;
        CHECK(checkedSpan(plan, file.data(), file.size(), hash, span) == Status::Integrity && !span.p);
    }
    unsigned allowed = 0;
    for (unsigned i = 0; i < 564; ++i) {
        int length = std::fgetc(stdin);
        int expect = std::fgetc(stdin);
        CHECK(length > 0 && (expect == 1 || expect == 0));
        std::string name(static_cast<size_t>(length), ' ');
        CHECK(std::fread(name.data(), 1, name.size(), stdin) == name.size());
        if (expect) {
            CHECK(path(accepted(rrq(name)).file) == name);
            ++allowed;
        } else {
            denied(rrq(name));
        }
    }
    CHECK(allowed == 5 && std::fgetc(stdin) == EOF);
}
int main(int argc, char **argv) {
    CHECK(argc == 1 || (argc == 2 && !std::strcmp(argv[1], "--c11")));
    checkPolicy();
    if (argc == 2) checkReal();
    std::printf("{\"checks\":%u,\"real_files\":%u}\n", tests, argc == 2 ? kCount : 0);
}
