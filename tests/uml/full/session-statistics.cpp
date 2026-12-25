// SPDX-License-Identifier: GPL-2.0-only
#include "uml_terminal.hpp"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace std::chrono_literals;
namespace uml = harmosail::uml;

static void expectOutput(const std::string& marker) {
    std::string output;
    const auto deadline = std::chrono::steady_clock::now() + 45s;
    do {
        output += uml::read();
        if (output.find(marker) != std::string::npos) return;
        std::this_thread::sleep_for(10ms);
    } while (uml::running() && std::chrono::steady_clock::now() < deadline);
    throw std::runtime_error("Missing " + marker + "\n" + output.substr(output.size() > 500 ? output.size() - 500 : 0));
}

static double cpuShare() {
    const auto first = uml::statistics();
    std::this_thread::sleep_for(1s);
    const auto second = uml::statistics();
    if (first.cpuUs < 0 || second.cpuUs < first.cpuUs || second.monotonicUs <= first.monotonicUs)
        throw std::runtime_error("Unavailable vCPU clock");
    return static_cast<double>(second.cpuUs - first.cpuUs) / (second.monotonicUs - first.monotonicUs);
}

static void installProbe(const char* payload, const std::string& name) {
    // Each encoded line fits in the guest TTY. Synchronize with the shell
    // between writes so neither the command nor its response can be lost.
    std::ifstream encoded(payload);
    if (!encoded) throw std::runtime_error("Cannot read the guest probe");
    const std::string target = "/tmp/" + name;
    std::string line;
    while (std::getline(encoded, line)) {
        if (line.empty() || line.size() > 1800 || line.find_first_not_of(
            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+/=") != std::string::npos)
            throw std::runtime_error("Invalid encoded probe");
        uml::send("echo " + line + " >>" + target + ".b64 && echo chunk-stored\n");
        expectOutput("\nchunk-stored\r\n");
    }
    uml::send("base64 -d " + target + ".b64 | gzip -dc >" + target + " && chmod +x " + target + " && echo probe-ready\n");
    expectOutput("\nprobe-ready\r\n");
}

static void verifyResourceAccounting(const char* payload) {
    installProbe(payload, "budget");
    const auto baseline = uml::statistics().graphicsMemory;
    uml::send("/tmp/budget /tmp/budget-release >/tmp/budget-log 2>&1 & child=$!; "
              "for i in 1 2 3 4 5; do grep -qx resources-held /tmp/budget-log && break; sleep 1; done; cat /tmp/budget-log\n");
    expectOutput("\nresources-held\r\n");
    const auto waitForCharge = [&](uint64_t textureBytes, uint64_t blobBytes) {
        const auto deadline = std::chrono::steady_clock::now() + 10s;
        do {
            const auto sample = uml::statistics().graphicsMemory;
            if (sample.virglBytes == baseline.virglBytes + textureBytes &&
                sample.blobBytes == baseline.blobBytes + blobBytes &&
                sample.legacyBytes == baseline.legacyBytes && sample.refusals == baseline.refusals + 1)
                return sample;
            std::this_thread::sleep_for(10ms);
        } while (std::chrono::steady_clock::now() < deadline);
        throw std::runtime_error("Guest allocations or refusal count did not match device accounting");
    };
    // RGBA8 is four bytes per texel; Venus is charged by its blob size.
    const auto held = waitForCharge(256U * 256U * 4U, 1U << 20);
    const auto owners = uml::statistics().virglHolders;
    uint32_t pid = 0;
    for (uint32_t i = 0; i < owners.count; ++i) {
        const auto& row = owners.rows[i];
        if (std::string(row.name) == "budget" && row.bytes == 256 * 256 * 4) pid = row.pid;
    }
    if (!pid) throw std::runtime_error("Missing Virgl texture owner or unexpected storage size");
    uml::send("test $child -eq " + std::to_string(pid) + " && echo owner-matched\n");
    expectOutput("\nowner-matched\r\n");
    uml::send("touch /tmp/budget-release; wait $child && cat /tmp/budget-log\n");
    expectOutput("\nresources-released\r\n");
    waitForCharge(0, 0);
    const auto released = uml::statistics().virglHolders;
    for (uint32_t i = 0; i < released.count; ++i)
        if (released.rows[i].pid == pid) throw std::runtime_error("Stale Virgl owner after close");
    std::printf("Virgl charged and returned 256 KiB; Venus charged and returned 1 MiB; refusals %llu -> %llu\n",
                static_cast<unsigned long long>(baseline.refusals), static_cast<unsigned long long>(held.refusals));
}

int main(int argc, char** argv) {
    if (argc != 3 && argc != 4) return 2;
    try {
        uml::start(argv[1]);
        expectOutput("Alpine Linux 3.24.2 on aarch64");
        const double idle = cpuShare();
        uml::send("yes >/dev/null & loadpid=$!; echo busy-started\n");
        expectOutput("\nbusy-started\r\n");
        const double busy = cpuShare();
        uml::send("kill $loadpid; echo busy-ended\n");
        expectOutput("\nbusy-ended\r\n");
        const char* mode = std::getenv("HARMOSAIL_DUAL_CPU");
        const bool smp = mode && std::string(mode) == "1";
        if (idle > 0.45 || busy < idle + 0.25 || busy > (smp ? 1.1 + idle : 1.03))
            throw std::runtime_error("Unexpected vCPU shares: idle=" + std::to_string(idle) + " busy=" + std::to_string(busy));

        const auto figures = uml::statistics();
        const auto& gpu = figures.graphicsMemory;
        std::printf("Virtio GPU bytes legacy %llu/%llu, Virgl %llu/%llu, Venus %llu/%llu\n",
                    static_cast<unsigned long long>(gpu.legacyBytes), static_cast<unsigned long long>(gpu.legacyBudget),
                    static_cast<unsigned long long>(gpu.virglBytes), static_cast<unsigned long long>(gpu.virglBudget),
                    static_cast<unsigned long long>(gpu.blobBytes), static_cast<unsigned long long>(gpu.blobBudget));
        if (gpu.legacyBudget != (128U << 20) || gpu.legacyBytes > gpu.legacyBudget ||
            gpu.virglBytes > gpu.virglBudget || gpu.blobBytes > gpu.blobBudget ||
            (!gpu.virglBudget && gpu.legacyBytes < 640 * 480 * 4))
            throw std::runtime_error("Inconsistent graphics memory figures for a booted Linux framebuffer");
        installProbe(argv[2], "fb-scanout");
        const auto before = uml::statistics().scanoutUpdates;
        uml::send("/tmp/fb-scanout && echo screen-released\n");
        expectOutput("\nscreen-written\r\n");
        std::vector<unsigned char> pixels(640 * 480 * 4);
        const auto matchesGuest = [&] {
            for (size_t i = 0; i < pixels.size(); i += 4)
                if (pixels[i] != 'B' || pixels[i+1] != 'B' || pixels[i+2] != 'B') return false;
            return true;
        };
        const auto deadline = std::chrono::steady_clock::now() + 10s;
        int64_t version = before;
        do {
            version = uml::readFrame(version, pixels.data(), pixels.size());
            if (version > before && matchesGuest()) break;
            std::this_thread::sleep_for(30ms);
        } while (std::chrono::steady_clock::now() < deadline);
        const auto after = uml::statistics().scanoutUpdates;
        if (before < 0 || version <= before || after < version || !matchesGuest()) {
            std::fprintf(stderr, "Scanout before %lld, last %lld, device %lld; first and last pixels %02x %02x\n",
                         static_cast<long long>(before), static_cast<long long>(version),
                         static_cast<long long>(after), pixels.front(), pixels[pixels.size() - 4]);
            uml::send("\necho guest-frame; od -An -N4 -tx1 /dev/fb0; cat /sys/devices/system/cpu/online; cat /proc/interrupts; echo end-frame-diag\n");
            std::this_thread::sleep_for(1s);
            std::fprintf(stderr, "%s\n", uml::read().c_str());
            throw std::runtime_error("Missing guest scanout update");
        }
        uml::send("\n");
        expectOutput("\nscreen-released\r\n");
        std::printf("vCPU idle %.1f%%, busy %.1f%%; scanout generation %lld -> %lld, frame bytes verified\n",
                    idle * 100, busy * 100, static_cast<long long>(before), static_cast<long long>(after));
        if (smp) {
            uml::send("yes >/dev/null & p=$!; yes >/dev/null & q=$!; echo pair-running\n");
            expectOutput("\npair-running\r\n");
            const double pair = cpuShare();
            uml::send("kill $p $q; echo pair-stopped\n");
            expectOutput("\npair-stopped\r\n");
            std::printf("Combined vCPU shares: idle %.2f, one load %.2f, two loads %.2f\n", idle, busy, pair);
            if (pair <= busy + 0.25 || pair > 2.03)
                throw std::runtime_error("Two runnable guest processes did not consume distinct CPU clocks");
        }

        if (argc == 4) verifyResourceAccounting(argv[3]);
        uml::stop();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        uml::stop();
        return 1;
    }
}
