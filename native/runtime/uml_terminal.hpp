// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <string>
#include <cstdint>
#include <cstddef>
#include "../../kernel/uml/full/virtio/display_memory.hpp"

namespace harmosail::uml {
void start(const std::string& filesDir, unsigned memoryMiB = 0, unsigned rootMiB = 0, const std::string& image = {}, bool spaceTest = false, unsigned requestedCpus = 0);
unsigned maxRamMiB();
unsigned maxCpus();
bool supportsRamMiB(double size);
struct RamBacking { int64_t capacityBytes; int64_t allocatedBytes; };
RamBacking ramBacking();
struct Statistics { int64_t monotonicUs; int64_t cpuUs; int64_t scanoutUpdates; graphics::DisplayMemory graphicsMemory; graphics::GraphicsHolders virglHolders, venusHolders; };
Statistics statistics();
bool canGrowRoot();
bool canBootStarter();
bool canDisplay();
bool requestDesktop();
bool sendKey(unsigned usage, bool pressed);
bool canMouse();
int gnssPower();
void clearLocation();
void reportLocation(double latitude, double longitude, double accuracy, int64_t utcMillis, bool approximate);
bool canMicrophone();
bool setMicrophone(bool enabled);
bool setCaptureAllowed(bool enabled);
bool setSshForward(bool enabled);
bool sendContextClick(unsigned x, unsigned y);
bool sendMouse(int dx, int dy, unsigned buttons, int wheel, int horizontal);
void sendTouch(unsigned slot, unsigned x, unsigned y, unsigned action);
uint32_t displayDimensions();
uint64_t desktopSurface(uint64_t id, bool attach);
bool setDisplayMode(unsigned w, unsigned h);
int64_t readFrame(int64_t revision, void* dest, size_t length);
int sleepState();
bool resumeForSpace();
bool setBackground(bool hidden);
void setMemoryPressure(bool critical);
void setSessionVisible(bool visible);
bool takeRestartNotice();
void wake();
void stop();
bool running();
const char* endReason();
bool send(const std::string& line);
std::string read();
}
